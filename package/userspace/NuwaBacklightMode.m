// SPDX-License-Identifier: BSD-2-Clause-Patent
// iOS 27 (24A446) CoreBrightness physical backlight bridge for nuwa (SM8550).
// Derived in part from Kerfand-UniXNU-fuxi/scripts/nativemetal/fx-backlight.inc (MIT).
//
// Why this exists:
//   1. The board advertises ADT vmm-present for AMFI compatibility, so CoreBrightness in
//      backboardd passes mode=3 (VMBLControl) to -[BrightnessSystemInternal initBLControl:].
//   2. Because NativeAdrenoMetal is lazily dlopened after backboardd starts, initBLControl:
//      may already have constructed VMBLControl before this constructor runs.
//   3. On iPhone 16 Pro Max (D94AP) iOS 27, CoreBrightness also tracks AOD/DisplayOff and
//      DisplaySyncBrightnessTransactions (CBFrameLink/CADisplayLink).
//
// This dylib swizzles initBLControl: (3 -> 1), disables AOD/DisplaySyncBrightnessTransactions,
// observes BrightnessSystemInternal/BLControl writes & notifications, and forwards slider
// positions (nuwa-slider), display power (nuwa-display-power), and dim factor (nuwa-dim-factor)
// directly to AppleARMBacklight via dlopen(IOKit).
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach-o/loader.h>
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>
#if __has_feature(ptrauth_calls)
#include <ptrauth.h>
#endif
#include <stdlib.h>
#include <string.h>

static int gAodHooks, gAodAsked, gAodWas = -1, gAodEnAsked, gAodEnWas = -1;
static int gBlPropHooks, gBlCopyHooks, gBlSliders, gBlCopyFixes, gBlOffs, gBlOns;
static double gLastBrightness = 0.5;
static double gLastSentLevel = -1.0;
static BOOL gHasBrightness = NO;
static BOOL gDisplayOn = YES;
static unsigned gBlService;
static int (*gSetCFProp)(unsigned, void *, void *);

static void nuwaEnsureBacklightService(void) {
    if (gBlService && gSetCFProp) return;
    static void *iokit = NULL;
    if (!iokit) iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_LOCAL);
    if (!iokit) return;
    if (!gSetCFProp) gSetCFProp = (int (*)(unsigned, void *, void *))dlsym(iokit, "IORegistryEntrySetCFProperty");
    void *(*matching)(const char *) = (void *(*)(const char *))dlsym(iokit, "IOServiceMatching");
    unsigned (*getService)(unsigned, void *) = (unsigned (*)(unsigned, void *))dlsym(iokit, "IOServiceGetMatchingService");
    if (!gSetCFProp || !matching || !getService) return;
    unsigned svc = getService(0, matching("AppleARMBacklight"));
    if (svc) gBlService = svc;
}

static void nuwaSendBacklightU32(NSString *key, uint32_t value) {
    nuwaEnsureBacklightService();
    if (!gBlService || !gSetCFProp) return;
    NSNumber *num = [NSNumber numberWithUnsignedInt:value];
    gSetCFProp(gBlService, (__bridge void *)key, (__bridge void *)num);
}

static void nuwaSendBacklightDiag(NSString *msg) {
    static int sent = 0;
    if (!msg || __atomic_fetch_add(&sent, 1, __ATOMIC_RELAXED) >= 48) return;
    nuwaEnsureBacklightService();
    if (!gBlService || !gSetCFProp) return;
    gSetCFProp(gBlService, (__bridge void *)@"nuwa-bl-diag", (__bridge void *)msg);
}

static BOOL nuwaIsBrightnessKey(id keyObj) {
    if (![keyObj isKindOfClass:[NSString class]]) return NO;
    NSString *key = (NSString *)keyObj;
    return [key isEqualToString:@"DisplayBrightness"] || [key isEqualToString:@"DisplayBrightness2"] ||
           [key isEqualToString:@"DisplayBrightnessTarget"] || [key isEqualToString:@"DisplayBrightnessSliderPosition"] ||
           [key isEqualToString:@"Brightness"] || [key isEqualToString:@"DisplayBrightnessAuto"] ||
           [key isEqualToString:@"DisplayNitsKey"] || [key isEqualToString:@"DisplayBrightnessNits"];
}

static id nuwaPatchBrightnessResult(id keyObj, id result) {
    if (!nuwaIsBrightnessKey(keyObj) || !gHasBrightness || gLastBrightness <= 0.005 || !result) return result;
    const double nits = 2.0 + 498.0 * gLastBrightness * gLastBrightness * gLastBrightness;
    if ([result isKindOfClass:[NSNumber class]]) {
        if ([(NSNumber *)result doubleValue] < 0.001) {
            ++gBlCopyFixes;
            NSString *k = (NSString *)keyObj;
            if ([k containsString:@"Nits"]) return [NSNumber numberWithDouble:nits];
            return [NSNumber numberWithDouble:gLastBrightness];
        }
    } else if ([result isKindOfClass:[NSDictionary class]]) {
        NSDictionary *dict = (NSDictionary *)result;
        NSArray *fracKeys = @[@"Brightness", @"DisplayBrightness", @"DisplayBrightnessSliderPosition", @"BrightnessLevel"];
        NSArray *nitsKeys = @[@"NitsPhysical", @"Nits", @"DisplayBrightnessNits"];
        BOOL changed = NO;
        NSMutableDictionary *patched = nil;
        for (NSString *fk in fracKeys) {
            id v = dict[fk];
            if ([v isKindOfClass:[NSNumber class]] && [(NSNumber *)v doubleValue] < 0.001) {
                if (!patched) patched = [dict mutableCopy];
                patched[fk] = [NSNumber numberWithDouble:gLastBrightness];
                changed = YES;
            }
        }
        for (NSString *nk in nitsKeys) {
            id v = dict[nk];
            if ([v isKindOfClass:[NSNumber class]] && [(NSNumber *)v doubleValue] < 0.001) {
                if (!patched) patched = [dict mutableCopy];
                patched[nk] = [NSNumber numberWithDouble:nits];
                changed = YES;
            }
        }
        if (changed) {
            ++gBlCopyFixes;
            return patched;
        }
    }
    return result;
}

static double nuwaNitsToSliderLevel(double nits) {
    if (nits <= 2.0) return 0.0;
    if (nits >= 500.0) return 1.0;
    return cbrt((nits - 2.0) / 498.0);
}

static double nuwaExtractBrightnessLevel(id keyObj, id val) {
    if (!val) return -1.0;
    NSString *key = [keyObj isKindOfClass:[NSString class]] ? (NSString *)keyObj : nil;
    if ([val isKindOfClass:[NSNumber class]]) {
        double d = [(NSNumber *)val doubleValue];
        if (!isfinite(d) || d < 0.0) return -1.0;
        if (key && [key containsString:@"Nits"]) return nuwaNitsToSliderLevel(d);
        if (d <= 1.0) return d;
        if (d <= 2000.0) return nuwaNitsToSliderLevel(d);
        return -1.0;
    }
    if ([val isKindOfClass:[NSDictionary class]]) {
        NSDictionary *dict = (NSDictionary *)val;
        id b = dict[@"Brightness"] ?: dict[@"DisplayBrightness"] ?: dict[@"DisplayBrightnessSliderPosition"] ?: dict[@"BrightnessLevel"];
        if ([b isKindOfClass:[NSNumber class]]) {
            double d = [(NSNumber *)b doubleValue];
            if (isfinite(d) && d >= 0.0 && d <= 1.0) return d;
        }
        id n = dict[@"NitsPhysical"] ?: dict[@"Nits"] ?: dict[@"DisplayBrightnessNits"] ?: dict[@"SDRBrightness"];
        if ([n isKindOfClass:[NSNumber class]]) {
            double d = [(NSNumber *)n doubleValue];
            if (isfinite(d) && d > 0.0 && d <= 2000.0) return nuwaNitsToSliderLevel(d);
        }
    }
    return -1.0;
}

static double nuwaExtractSliderFraction(id keyObj, id val) {
    if (!val) return -1.0;
    NSString *key = [keyObj isKindOfClass:[NSString class]] ? (NSString *)keyObj : nil;
    if (key && [key containsString:@"Nits"]) return -1.0;
    if ([val isKindOfClass:[NSNumber class]]) {
        double d = [(NSNumber *)val doubleValue];
        if (isfinite(d) && d >= 0.0 && d <= 1.0) return d;
        return -1.0;
    }
    if ([val isKindOfClass:[NSDictionary class]]) {
        NSDictionary *dict = (NSDictionary *)val;
        id b = dict[@"Brightness"] ?: dict[@"DisplayBrightness"] ?: dict[@"DisplayBrightnessSliderPosition"] ?: dict[@"BrightnessLevel"];
        if ([b isKindOfClass:[NSNumber class]]) {
            double d = [(NSNumber *)b doubleValue];
            if (isfinite(d) && d >= 0.0 && d <= 1.0) return d;
        }
    }
    return -1.0;
}

static void nuwaForwardAutoBrightness(id keyObj, id val) {
    if (!gDisplayOn) return;
    NSString *key = [keyObj isKindOfClass:[NSString class]] ? (NSString *)keyObj : nil;
    if (key && [key isEqualToString:@"DisplayBrightnessAuto"]) return;
    const double level = nuwaExtractSliderFraction(keyObj, val);
    if (level < 0.002 || level > 1.0) return;
    if (gLastSentLevel >= 0.0 && fabs(level - gLastSentLevel) < 0.0015) return;
    gLastBrightness = level;
    gHasBrightness = YES;
    gLastSentLevel = level;
    uint32_t scaled = (uint32_t)(level * 65535.0 + 0.5);
    if (scaled > 65535u) scaled = 65535u;
    ++gBlSliders;
    nuwaSendBacklightU32(@"nuwa-slider", scaled);
}

static void nuwaObserveBrightnessProp(id keyObj, id propObj) {
    if (![keyObj isKindOfClass:[NSString class]]) return;
    NSString *key = (NSString *)keyObj;
    if ([key isEqualToString:@"DisplayBrightness"] || [key isEqualToString:@"DisplayBrightness2"] ||
        [key isEqualToString:@"DisplayBrightnessTarget"]) {
        double level = nuwaExtractBrightnessLevel(keyObj, propObj);
        if (level >= 0.0 && level <= 1.0) {
            gLastBrightness = level;
            gHasBrightness = YES;
            gLastSentLevel = level;
            uint32_t scaled = (uint32_t)(level * 65535.0 + 0.5);
            if (scaled > 65535u) scaled = 65535u;
            ++gBlSliders;
            nuwaSendBacklightU32(@"nuwa-slider", scaled);
        }
    } else if ([key isEqualToString:@"DisplayBrightnessFactor"] || [key isEqualToString:@"DisplayBrightnessFactorWithFade"]) {
        double factor = -1.0;
        if ([propObj isKindOfClass:[NSNumber class]]) {
            factor = [(NSNumber *)propObj doubleValue];
        } else if ([propObj isKindOfClass:[NSDictionary class]]) {
            NSDictionary *dict = (NSDictionary *)propObj;
            id f = dict[@"DisplayBrightnessFactor"] ?: dict[@"Factor"];
            if ([f isKindOfClass:[NSNumber class]]) factor = [(NSNumber *)f doubleValue];
        }
        if (factor >= 0.0) {
            const BOOL on = factor > 0.001;
            const BOOL wasOn = gDisplayOn;
            gDisplayOn = on;
            if (on) {
                uint32_t dimScaled = factor >= 0.999 ? 65535u : (uint32_t)(factor * 65535.0 + 0.5);
                if (!wasOn) {
                    ++gBlOns;
                    nuwaSendBacklightU32(@"nuwa-display-power", 1u);
                }
                if (dimScaled < 65535u || wasOn) {
                    nuwaSendBacklightU32(@"nuwa-dim-factor", dimScaled);
                }
            } else {
                ++gBlOffs;
                nuwaSendBacklightU32(@"nuwa-display-power", 0u);
            }
        }
    } else if ([key isEqualToString:@"DisplayMode"] || [key isEqualToString:@"DisplayPower"] || [key isEqualToString:@"DisplayState"]) {
        if ([propObj isKindOfClass:[NSNumber class]]) {
            const long long val = [(NSNumber *)propObj longLongValue];
            const BOOL on = val != 0;
            gDisplayOn = on;
            if (on) ++gBlOns; else ++gBlOffs;
            nuwaSendBacklightU32(@"nuwa-display-power", on ? 1u : 0u);
        }
    }
}

static void nuwaHookBoolGetter(const char *cls, const char *name, int *asked, int *was) {
    Class c = objc_getClass(cls);
    SEL sel = sel_registerName(name);
    Method m = c ? class_getInstanceMethod(c, sel) : NULL;
    if (!m) return;
    __block BOOL (*original)(id, SEL) = (BOOL (*)(id, SEL))method_getImplementation(m);
    method_setImplementation(m, imp_implementationWithBlock(^BOOL(id self) {
        *was = original(self, sel);
        ++*asked;
        return NO;
    }));
    ++gAodHooks;
}

static void nuwaHookNotifyMethods(Class cls, const char *clsName) {
    if (!cls) return;
    unsigned int count = 0;
    Method *list = class_copyMethodList(cls, &count);
    if (!list) return;
    for (unsigned int i = 0; i < count; ++i) {
        Method m = list[i];
        SEL sel = method_getName(m);
        const char *name = sel_getName(sel);
        if (!name) continue;
        const BOOL isNotif = !strncmp(name, "notifyClientsForProperty", 24) ||
                             !strncmp(name, "sendNotification", 16) ||
                             !strncmp(name, "notifyPropertyChanged", 21);
        if (!isNotif) continue;
        const unsigned int nargs = method_getNumberOfArguments(m);
        if (nargs != 4 && nargs != 5) continue;
        char rtype[16] = "", a2[16] = "", a3[16] = "", a4[16] = "";
        method_getReturnType(m, rtype, sizeof rtype);
        method_getArgumentType(m, 2, a2, sizeof a2);
        method_getArgumentType(m, 3, a3, sizeof a3);
        if (nargs == 5) method_getArgumentType(m, 4, a4, sizeof a4);
        if (rtype[0] != 'v' || a2[0] != '@' || a3[0] != '@') continue;
        if (nargs == 4) {
            __block void (*orig)(id, SEL, id, id) = (void (*)(id, SEL, id, id))method_getImplementation(m);
            method_setImplementation(m, imp_implementationWithBlock(^void(id self, id arg0, id arg1) {
                if (nuwaIsBrightnessKey(arg0)) {
                    nuwaForwardAutoBrightness(arg0, arg1);
                    orig(self, sel, arg0, nuwaPatchBrightnessResult(arg0, arg1));
                } else if (nuwaIsBrightnessKey(arg1)) {
                    nuwaForwardAutoBrightness(arg1, arg0);
                    orig(self, sel, nuwaPatchBrightnessResult(arg1, arg0), arg1);
                } else {
                    orig(self, sel, arg0, arg1);
                }
            }));
        } else {
            if (a4[0] != '@') continue;
            __block void (*orig)(id, SEL, id, id, id) = (void (*)(id, SEL, id, id, id))method_getImplementation(m);
            method_setImplementation(m, imp_implementationWithBlock(^void(id self, id arg0, id arg1, id arg2) {
                if (nuwaIsBrightnessKey(arg0)) {
                    nuwaForwardAutoBrightness(arg0, arg1);
                    orig(self, sel, arg0, nuwaPatchBrightnessResult(arg0, arg1), arg2);
                } else if (nuwaIsBrightnessKey(arg1)) {
                    nuwaForwardAutoBrightness(arg1, arg0);
                    orig(self, sel, nuwaPatchBrightnessResult(arg1, arg0), arg1, arg2);
                } else {
                    orig(self, sel, arg0, arg1, arg2);
                }
            }));
        }
        ++gBlCopyHooks;
        (void)clsName;
    }
    free(list);
}

static void nuwaHookBrightnessProps(void) {
    static BOOL hooked;
    if (hooked) return;
    Class bsi = objc_getClass("BrightnessSystemInternal");
    Class blc = objc_getClass("BLControl");
    Class cbd = objc_getClass("CBDisplayModuleiOS");
    if (!bsi && !blc) return;
    if (bsi) {
        SEL s3 = sel_registerName("setProperty:forKey:client:");
        Method m3 = class_getInstanceMethod(bsi, s3);
        if (m3 && method_getNumberOfArguments(m3) == 5) {
            __block BOOL (*orig)(id, SEL, id, id, id) = (BOOL (*)(id, SEL, id, id, id))method_getImplementation(m3);
            method_setImplementation(m3, imp_implementationWithBlock(^BOOL(id self, id prop, id key, id client) {
                nuwaObserveBrightnessProp(key, prop);
                return orig(self, s3, prop, key, client);
            }));
            ++gBlPropHooks;
        }
        SEL s2 = sel_registerName("setProperty:forKey:");
        Method m2 = class_getInstanceMethod(bsi, s2);
        if (m2 && method_getNumberOfArguments(m2) == 4) {
            __block BOOL (*orig)(id, SEL, id, id) = (BOOL (*)(id, SEL, id, id))method_getImplementation(m2);
            method_setImplementation(m2, imp_implementationWithBlock(^BOOL(id self, id prop, id key) {
                nuwaObserveBrightnessProp(key, prop);
                return orig(self, s2, prop, key);
            }));
            ++gBlPropHooks;
        }
        SEL c3 = sel_registerName("copyPropertyForKey:client:");
        Method mc3 = class_getInstanceMethod(bsi, c3);
        if (mc3 && method_getNumberOfArguments(mc3) == 4) {
            __block void *(*orig)(id, SEL, id, id) = (void *(*)(id, SEL, id, id))method_getImplementation(mc3);
            method_setImplementation(mc3, imp_implementationWithBlock(^void *(id self, id key, id client) {
                id obj = (__bridge_transfer id)orig(self, c3, key, client);
                id patched = nuwaPatchBrightnessResult(key, obj);
                return (__bridge_retained void *)patched;
            }));
            ++gBlCopyHooks;
        }
        SEL c2 = sel_registerName("copyPropertyForKey:");
        Method mc2 = class_getInstanceMethod(bsi, c2);
        if (mc2 && method_getNumberOfArguments(mc2) == 3) {
            __block void *(*orig)(id, SEL, id) = (void *(*)(id, SEL, id))method_getImplementation(mc2);
            method_setImplementation(mc2, imp_implementationWithBlock(^void *(id self, id key) {
                id obj = (__bridge_transfer id)orig(self, c2, key);
                id patched = nuwaPatchBrightnessResult(key, obj);
                return (__bridge_retained void *)patched;
            }));
            ++gBlCopyHooks;
        }
        nuwaHookNotifyMethods(bsi, "BSI");
    }
    if (blc) {
        if (!gBlPropHooks) {
            SEL sb = sel_registerName("setPropertyWithKey:property:client:");
            Method mb = class_getInstanceMethod(blc, sb);
            if (mb && method_getNumberOfArguments(mb) == 5) {
                __block BOOL (*orig)(id, SEL, id, id, id) = (BOOL (*)(id, SEL, id, id, id))method_getImplementation(mb);
                method_setImplementation(mb, imp_implementationWithBlock(^BOOL(id self, id key, id prop, id client) {
                    nuwaObserveBrightnessProp(key, prop);
                    return orig(self, sb, key, prop, client);
                }));
                ++gBlPropHooks;
            }
        }
        SEL cb = sel_registerName("copyPropertyWithKey:client:");
        Method mcb = class_getInstanceMethod(blc, cb);
        if (mcb && method_getNumberOfArguments(mcb) == 4) {
            __block void *(*orig)(id, SEL, id, id) = (void *(*)(id, SEL, id, id))method_getImplementation(mcb);
            method_setImplementation(mcb, imp_implementationWithBlock(^void *(id self, id key, id client) {
                id obj = (__bridge_transfer id)orig(self, cb, key, client);
                id patched = nuwaPatchBrightnessResult(key, obj);
                return (__bridge_retained void *)patched;
            }));
            ++gBlCopyHooks;
        }
        nuwaHookNotifyMethods(blc, "BLC");
    }
    if (cbd) {
        nuwaHookNotifyMethods(cbd, "CBD");
        SEL ssp = sel_registerName("setProperty:forKey:");
        Method msp = class_getInstanceMethod(cbd, ssp);
        if (msp && method_getNumberOfArguments(msp) == 4) {
            __block BOOL (*orig)(id, SEL, id, id) = (BOOL (*)(id, SEL, id, id))method_getImplementation(msp);
            method_setImplementation(msp, imp_implementationWithBlock(^BOOL(id self, id prop, id key) {
                if ([key isKindOfClass:[NSString class]] && [(NSString *)key isEqualToString:@"DisplaySyncBrightnessTransactions"]) {
                    return orig(self, ssp, @NO, key);
                }
                return orig(self, ssp, prop, key);
            }));
            ++gBlCopyHooks;
        }
        SEL sinit = sel_registerName("initWithBacklight:andContext:");
        Method minit = class_getInstanceMethod(cbd, sinit);
        if (minit && method_getNumberOfArguments(minit) == 4) {
            char a2[16] = "", a3[16] = "";
            method_getArgumentType(minit, 2, a2, sizeof a2);
            method_getArgumentType(minit, 3, a3, sizeof a3);
            if ((a2[0] == 'I' || a2[0] == 'i') && a3[0] == '@') {
                __block id (*orig)(id, SEL, unsigned int, id) = (id (*)(id, SEL, unsigned int, id))method_getImplementation(minit);
                method_setImplementation(minit, imp_implementationWithBlock(^id(id self, unsigned int bl, id ctx) {
                    id ret = orig(self, sinit, bl, ctx);
                    if (ret) {
                        (void)((BOOL (*)(id, SEL, id, id))objc_msgSend)(ret, ssp, @NO, @"DisplaySyncBrightnessTransactions");
                    }
                    return ret;
                }));
                ++gBlCopyHooks;
            }
        }
        SEL sstart = sel_registerName("start");
        Method mstart = class_getInstanceMethod(cbd, sstart);
        if (mstart && method_getNumberOfArguments(mstart) == 2) {
            __block void (*orig)(id, SEL) = (void (*)(id, SEL))method_getImplementation(mstart);
            method_setImplementation(mstart, imp_implementationWithBlock(^void(id self) {
                (void)((BOOL (*)(id, SEL, id, id))objc_msgSend)(self, ssp, @NO, @"DisplaySyncBrightnessTransactions");
                orig(self, sstart);
            }));
            ++gBlCopyHooks;
        }
    }
    Class cbdisp = objc_getClass("CBDisplayModule");
    if (cbdisp) nuwaHookNotifyMethods(cbdisp, "CBDisp");
    Class cbm = objc_getClass("CBModule");
    if (cbm) nuwaHookNotifyMethods(cbm, "CBM");
    if (gBlPropHooks) {
        hooked = YES;
        nuwaSendBacklightDiag([NSString stringWithFormat:@"hooked prop=%d copy=%d", gBlPropHooks, gBlCopyHooks]);
    }
}

static void nuwaHookAod(void) {
    nuwaHookBrightnessProps();
    static BOOL done;
    if (done || !objc_getClass("CBAODState")) return;
    done = YES;
    nuwaHookBoolGetter("CBAODState", "isAODSupported", &gAodAsked, &gAodWas);
    nuwaHookBoolGetter("CBAODModule", "aodEnabled", &gAodEnAsked, &gAodEnWas);
}

// Ported from Kerfand-UniXNU-fuxi/scripts/nativemetal/fx-bgra.inc:
// Force 8-bit BGRA scanout framebuffer in backboardd (30.98 MB RGhA -> 15.49 MB BGRA)
// so SM8550 DPU 9.0 QSEED3Lite finishes each frame well inside the 8.24 ms 120Hz TE window.
static BOOL nuwaHasFourCC(const uint32_t *insns, size_t lo, size_t hi, uint32_t fourcc) {
    const uint32_t lo16 = fourcc & 0xffffu, hi16 = (fourcc >> 16) & 0xffffu;
    const uint32_t movzLo = 0x52800000u | (lo16 << 5), movkHi = 0x72a00000u | (hi16 << 5);
    const uint32_t movzHi = 0x52a00000u | (hi16 << 5), movkLo = 0x72800000u | (lo16 << 5);
    for (size_t i = lo; i + 1 < hi; ++i) {
        const uint32_t a = insns[i], b = insns[i + 1];
        const uint32_t rd = a & 31u;
        if ((a & 0xffffffe0u) == movzLo && (b & 0xffffffe0u) == movkHi && (b & 31u) == rd) return YES;
        if ((a & 0xffffffe0u) == movzHi && (b & 0xffffffe0u) == movkLo && (b & 31u) == rd) return YES;
        if (i + 2 < hi) {
            const uint32_t c = insns[i + 2];
            if ((a & 0xffffffe0u) == movzLo && (c & 0xffffffe0u) == movkHi && (c & 31u) == rd) return YES;
            if ((a & 0xffffffe0u) == movzHi && (c & 0xffffffe0u) == movkLo && (c & 31u) == rd) return YES;
        }
    }
    return NO;
}

static unsigned nuwaScanFbBranch(const uint32_t *insns, size_t count, BOOL strict,
                                 uintptr_t textStart, uintptr_t *outSite, uint32_t *outWord) {
    uintptr_t foundSite = 0;
    uint32_t foundWord = 0;
    unsigned foundCount = 0;
    for (size_t i = 8; i + 8 < count; ++i) {
        const uint32_t w = insns[i];
        if (strict) {
            if (w != 0x37000608u) continue;
        } else {
            if ((w & 0xfff80000u) != 0x37000000u) continue;
            const uint32_t imm14 = (w >> 5) & 0x3fffu;
            if (imm14 == 0 || imm14 >= 0x100u) continue;
        }
        const uint32_t rt = w & 31u;
        BOOL hasLdrb = NO;
        for (size_t back = 1; back <= 6 && !hasLdrb; ++back) {
            const uint32_t p = insns[i - back];
            if ((p & 0xffc0001fu) == (0x39400000u | rt)) {
                const uint32_t rn = (p >> 5) & 31u;
                for (size_t b2 = back + 1; b2 <= back + 8 && b2 <= i; ++b2) {
                    const uint32_t q = insns[i - b2];
                    if ((q & 0x9f00001fu) == (0x90000000u | rn)) { hasLdrb = YES; break; }
                }
            }
        }
        if (!hasLdrb) continue;
        const size_t lo = i > 256 ? i - 256 : 0;
        const size_t hi = (i + 256 < count) ? i + 256 : count;
        if (!nuwaHasFourCC(insns, lo, hi, 0x52476841u)) continue; // 'RGhA'
        if (!nuwaHasFourCC(insns, lo, hi, 0x42475241u) && !nuwaHasFourCC(insns, lo, hi, 0x26424741u)) continue;
        foundSite = textStart + i * 4;
        foundWord = w;
        ++foundCount;
    }
    *outSite = foundSite;
    *outWord = foundWord;
    return foundCount;
}

static unsigned nuwaPatchFbBranch(void *caStartSym) {
    if (!caStartSym) return 0x6E40u;
#if __has_feature(ptrauth_calls)
    void *rawSym = ptrauth_strip(caStartSym, ptrauth_key_function_pointer);
#else
    void *rawSym = caStartSym;
#endif
    Dl_info dli;
    memset(&dli, 0, sizeof(dli));
    if (!dladdr(rawSym, &dli) || !dli.dli_fbase) return 0x6E40u;
    const struct mach_header_64 *mh = (const struct mach_header_64 *)dli.dli_fbase;
    if (mh->magic != MH_MAGIC_64) return 0x6E40u;
    const uint8_t *cmdPtr = (const uint8_t *)(mh + 1);
    intptr_t slide = 0;
    uintptr_t textStart = 0;
    size_t textSize = 0;
    for (uint32_t c = 0; c < mh->ncmds; ++c) {
        const struct load_command *lc = (const struct load_command *)cmdPtr;
        if (lc->cmd == LC_SEGMENT_64) {
            const struct segment_command_64 *seg = (const struct segment_command_64 *)lc;
            if (!strncmp(seg->segname, "__TEXT", 16)) {
                slide = (intptr_t)mh - (intptr_t)seg->vmaddr;
                const struct section_64 *secs = (const struct section_64 *)(seg + 1);
                for (uint32_t s = 0; s < seg->nsects; ++s) {
                    if (!strncmp(secs[s].sectname, "__text", 16)) {
                        textStart = (uintptr_t)((intptr_t)secs[s].addr + slide);
                        textSize = (size_t)secs[s].size;
                        break;
                    }
                }
                break;
            }
        }
        cmdPtr += lc->cmdsize;
    }
    const uintptr_t symAddr = (uintptr_t)rawSym;
    if (!textStart || textSize < 4096 || symAddr < textStart || symAddr >= textStart + textSize) return 0x6E40u;
    const uint32_t *insns = (const uint32_t *)textStart;
    const size_t count = textSize / 4;
    uintptr_t foundSite = 0;
    uint32_t foundWord = 0;
    unsigned foundCount = nuwaScanFbBranch(insns, count, YES, textStart, &foundSite, &foundWord);
    if (foundCount != 1) foundCount = nuwaScanFbBranch(insns, count, NO, textStart, &foundSite, &foundWord);
    if (foundCount != 1) return 0x6E41u;
    if (foundWord == 0xd503201fu) return 0x6E42u;
    const vm_address_t page = foundSite & ~(uintptr_t)(vm_page_size - 1);
    if (vm_protect(mach_task_self(), page, vm_page_size, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS) return 0x6E51u;
    const uint32_t nop = 0xd503201fu;
    const BOOL wrote = vm_write(mach_task_self(), foundSite, (vm_offset_t)&nop, sizeof(nop)) == KERN_SUCCESS;
    const BOOL restored = vm_protect(mach_task_self(), page, vm_page_size, FALSE, VM_PROT_READ | VM_PROT_EXECUTE) == KERN_SUCCESS;
    sys_icache_invalidate((void *)foundSite, sizeof(nop));
    if (!wrote) return 0x6E52u;
    if (!restored) return 0x6E53u;
    return 0x6E42u;
}

static void nuwaFbBgraInit(void) {
    setenv("CA_DISABLE_FRAMEBUFFER_COMPRESSION", "1", 1);
    setenv("CA_DISPLAY_EDR_HEADROOM", "1", 1);
    setenv("CA_FP16_MIN_HEADROOM", "1e30", 1);
    setenv("CA_ALLOW_EDR_MIRRORING", "0", 1);
    const unsigned rc = nuwaPatchFbBranch(dlsym(RTLD_DEFAULT, "CARenderServerStart"));
    nuwaSendBacklightDiag([NSString stringWithFormat:@"fb-bgra rc=0x%x", rc]);
    NSLog(@"[nuwa-backlight] fb-bgra rc=0x%x", rc);
}

static BOOL (*gOrigInitBLControl)(id, SEL, long long);
static BOOL nuwaInitBLControl(id self, SEL cmd, long long mode) {
    return gOrigInitBLControl(self, cmd, mode == 3 ? 1 : mode);
}

static void nuwaSetMetalCacheDir(void) {
    const char *prog = getprogname();
    if (!prog || getenv("NATIVE_METAL_CACHE_DIR")) return;
    if (!strcmp(prog, "backboardd") || !strcmp(prog, "SpringBoard")) {
        setenv("NATIVE_METAL_CACHE_DIR",
               "/private/var/mobile/Library/Caches/org.unixnu.metal/NativeAdrenoMetalV2-air-cache", 0);
        return;
    }
    NSString *home = NSHomeDirectory();
    if (home && [home containsString:@"/Containers/Data/"]) {
        NSString *dir = [home stringByAppendingPathComponent:
                         @"Library/Caches/org.unixnu.metal/NativeAdrenoMetalV2-air-cache"];
        setenv("NATIVE_METAL_CACHE_DIR", dir.fileSystemRepresentation, 0);
    }
}

// Ported from Kerfand-UniXNU-fuxi/package/FuxiAppleID.mm:
// Lift explicit active animation frame-rate caps (20..119 Hz) in SpringBoard to 120 Hz.
// Never touch preferred == 0 (default/auto) or <= 15 Hz (idle clock / static animations).
typedef struct {
    float minimum;
    float maximum;
    float preferred;
} NuwaFrameRateRange;

static inline NuwaFrameRateRange nuwaLift120(NuwaFrameRateRange r) {
    if (r.preferred >= 20.0f && r.preferred < 120.0f) {
        r.minimum = 120.0f;
        r.maximum = 120.0f;
        r.preferred = 120.0f;
    }
    return r;
}

static void (*gOrigDLSetRange)(id, SEL, NuwaFrameRateRange);
static void nuwaDLSetRange(id self, SEL _cmd, NuwaFrameRateRange r) {
    if (gOrigDLSetRange) gOrigDLSetRange(self, _cmd, nuwaLift120(r));
}
static void (*gOrigAnimSetRange)(id, SEL, NuwaFrameRateRange);
static void nuwaAnimSetRange(id self, SEL _cmd, NuwaFrameRateRange r) {
    if (gOrigAnimSetRange) gOrigAnimSetRange(self, _cmd, nuwaLift120(r));
}
static void (*gOrigUILinkSetRange)(id, SEL, NuwaFrameRateRange);
static void nuwaUILinkSetRange(id self, SEL _cmd, NuwaFrameRateRange r) {
    if (gOrigUILinkSetRange) gOrigUILinkSetRange(self, _cmd, nuwaLift120(r));
}
static void (*gOrigDLSetFps)(id, SEL, NSInteger);
static void nuwaDLSetFps(id self, SEL _cmd, NSInteger fps) {
    if (fps >= 20 && fps < 120) fps = 120;
    if (gOrigDLSetFps) gOrigDLSetFps(self, _cmd, fps);
}

static void nuwaInstallSpringBoard120HzHooks(void) {
    SEL selRange = sel_registerName("setPreferredFrameRateRange:");
    SEL selFps = sel_registerName("setPreferredFramesPerSecond:");
    Class cDL = objc_getClass("CADisplayLink");
    if (cDL) {
        Method m1 = class_getInstanceMethod(cDL, selRange);
        if (m1) gOrigDLSetRange = (void (*)(id, SEL, NuwaFrameRateRange))method_setImplementation(m1, (IMP)nuwaDLSetRange);
        Method m2 = class_getInstanceMethod(cDL, selFps);
        if (m2) gOrigDLSetFps = (void (*)(id, SEL, NSInteger))method_setImplementation(m2, (IMP)nuwaDLSetFps);
    }
    Class cAnim = objc_getClass("CAAnimation");
    if (cAnim) {
        Method m = class_getInstanceMethod(cAnim, selRange);
        if (m) gOrigAnimSetRange = (void (*)(id, SEL, NuwaFrameRateRange))method_setImplementation(m, (IMP)nuwaAnimSetRange);
    }
    Class cLink = objc_getClass("UIUpdateLink") ?: objc_getClass("_UIUpdateLink");
    if (cLink) {
        Method m = class_getInstanceMethod(cLink, selRange);
        if (m) gOrigUILinkSetRange = (void (*)(id, SEL, NuwaFrameRateRange))method_setImplementation(m, (IMP)nuwaUILinkSetRange);
    }
}

__attribute__((constructor))
static void nuwaBacklightModeInit(void) {
    @autoreleasepool {
        nuwaSetMetalCacheDir();
    }
    const char *prog = getprogname();
    if (!prog) return;
    if (strcmp(prog, "SpringBoard") == 0 || strcmp(prog, "Preferences") == 0) {
        @autoreleasepool {
            nuwaInstallSpringBoard120HzHooks();
        }
        return;
    }
    if (strcmp(prog, "backboardd") != 0) return;
    @autoreleasepool {
        nuwaFbBgraInit();
        dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_NOW);
        nuwaHookAod();
        for (int i = 1; i <= 20; ++i) {
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)i * 250 * NSEC_PER_MSEC),
                           dispatch_get_main_queue(), ^{ nuwaHookAod(); });
        }
        Class cls = objc_getClass("BrightnessSystemInternal");
        SEL sel = sel_registerName("initBLControl:");
        Method method = cls ? class_getInstanceMethod(cls, sel) : NULL;
        char argType[16] = "";
        if (method) method_getArgumentType(method, 2, argType, sizeof(argType));
        if (!method || method_getNumberOfArguments(method) != 3 || !argType[0] || !strchr("qQlL", argType[0])) {
            nuwaSendBacklightDiag(@"initBLControl: ABI mismatch; prop hooks active");
            NSLog(@"[nuwa-backlight] initBLControl: ABI mismatch; prop hooks active");
            return;
        }
        gOrigInitBLControl = (BOOL (*)(id, SEL, long long))method_setImplementation(method, (IMP)nuwaInitBLControl);
        nuwaSendBacklightDiag(@"physical brightness control + property bridge active");
        NSLog(@"[nuwa-backlight] physical brightness control + property bridge active");
    }
}
