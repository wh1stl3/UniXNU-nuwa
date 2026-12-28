// SPDX-License-Identifier: MIT
// Derived from Kerfand-UniXNU-fuxi (package/FuxiAppleID.mm, commit f241c32, MIT License)
// and aligned with enuma/UniXNU-enuma/scripts/locationd/enuma_locationd_shim.m.
// Disables CLAutoCohortUtilities in 22G100 locationd, enforces LocationServicesEnabledIn8.0
// via CFPreferences (including repairing an existing false value), and logs Wi-Fi location
// adapter readiness to /dev/console.

#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <unistd.h>

static id nuwa_loc_compute_cohort_map(id self, SEL _cmd, id graph) {
    (void)self;
    (void)_cmd;
    (void)graph;
    return ((id (*)(Class, SEL))objc_msgSend)(objc_getClass("NSDictionary"), sel_registerName("dictionary"));
}

static void nuwa_loc_enable_auto_cohort(id self, SEL _cmd, id path) {
    (void)self;
    (void)_cmd;
    (void)path;
}

__attribute__((constructor))
static void nuwa_locationd_shim_init(void) {
    dlopen("/System/Library/PrivateFrameworks/LocationSupport.framework/LocationSupport", RTLD_NOW);
    Class cls = objc_getClass("CLAutoCohortUtilities");
    int hooked = 0;
    if (cls) {
        Class meta = object_getClass((id)cls);
        SEL computeSel = sel_registerName("computeAutoCohortMapWithStarterGraph:");
        Method m1 = class_getClassMethod(cls, computeSel);
        if (m1) {
            method_setImplementation(m1, (IMP)nuwa_loc_compute_cohort_map);
            hooked++;
        } else if (meta) {
            if (class_addMethod(meta, computeSel, (IMP)nuwa_loc_compute_cohort_map, "@@:@")) {
                hooked++;
            }
        }
        SEL enableSel = sel_registerName("enableAutoCohortingForProcessAtPath:");
        Method m2 = class_getClassMethod(cls, enableSel);
        if (m2) {
            method_setImplementation(m2, (IMP)nuwa_loc_enable_auto_cohort);
            hooked++;
        }
    }

    int loc_en = -1, wifi_loc = -1, wifi_svc = -1;
    CFStringRef key = CFSTR("LocationServicesEnabledIn8.0");
    CFStringRef app = CFSTR("com.apple.locationd");
    CFStringRef user = CFSTR("mobile");
    CFPropertyListRef cur = CFPreferencesCopyValue(key, app, user, kCFPreferencesCurrentHost);
    if (!cur || (CFGetTypeID(cur) == CFBooleanGetTypeID() && !CFBooleanGetValue((CFBooleanRef)cur))) {
        CFPreferencesSetValue(key, kCFBooleanTrue, app, user, kCFPreferencesCurrentHost);
        CFPreferencesSynchronize(app, user, kCFPreferencesCurrentHost);
        loc_en = 2;
    } else if (CFGetTypeID(cur) == CFBooleanGetTypeID()) {
        loc_en = CFBooleanGetValue((CFBooleanRef)cur) ? 1 : 0;
    }
    if (cur) CFRelease(cur);

    typedef BOOL (*BoolClsMsgFn)(Class, SEL);
    SEL supSel = sel_registerName("isSupported");
    Class wLocCls = objc_getClass("CLWifiLocationProviderAdapter");
    if (wLocCls && class_getClassMethod(wLocCls, supSel)) {
        wifi_loc = ((BoolClsMsgFn)objc_msgSend)(wLocCls, supSel) ? 1 : 0;
    }
    Class wSvcCls = objc_getClass("CLWifiServiceAdapter");
    if (wSvcCls && class_getClassMethod(wSvcCls, supSel)) {
        wifi_svc = ((BoolClsMsgFn)objc_msgSend)(wSvcCls, supSel) ? 1 : 0;
    }

    char buf[192];
    int n = snprintf(buf, sizeof(buf),
                     "[nuwa-loc] pid=%d uid=%u cls=%d hooked=%d loc_en=%d wifi_loc=%d wifi_svc=%d\n",
                     (int)getpid(), (unsigned)getuid(), cls != Nil, hooked, loc_en, wifi_loc, wifi_svc);
    if (n > 0) {
        size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
        static const char *const kPaths[] = {
            "/private/var/root/Library/Caches/locationd/nuwa_loc_shim.log",
            "/private/var/db/locationd/nuwa_loc_shim.log",
            "/dev/console",
        };
        for (size_t i = 0; i < sizeof(kPaths) / sizeof(kPaths[0]); ++i) {
            int fd = open(kPaths[i], O_WRONLY | O_CREAT | O_APPEND | O_NOCTTY, 0644);
            if (fd >= 0) {
                (void)write(fd, buf, len);
                close(fd);
            }
        }
    }
}
