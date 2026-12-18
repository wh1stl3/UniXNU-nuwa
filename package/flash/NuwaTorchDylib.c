/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Control Center & Lock Screen Flashlight bridge (libNuwaTorch.dylib) for nuwa (iOS 16.7.16).
 * Ported from Kerfand/UniXNU-fuxi package/FuxiAppleID.mm:1327-1508 (BSD-2-Clause-Patent).
 * Swizzles AVFlashlight and SBUIFlashlightController inside SpringBoard and drives the
 * PM8550 dual-LED flash hardware via IOService "NuwaAudio" selector NuwaAudioSetTorch (6).
 */
#include <stdint.h>
#include <stddef.h>
#include "../audio/NuwaAudioAbi.h"

typedef uint32_t mach_port_t;
typedef uint32_t task_port_t;
typedef int32_t  kern_return_t;
typedef signed char BOOL;
#define YES ((BOOL)1)
#define NO  ((BOOL)0)
#define RTLD_LAZY 0x1

extern mach_port_t mach_task_self_;
#define mach_task_self() mach_task_self_
extern void *dlopen(const char *path, int mode);
extern void *dlsym(void *handle, const char *symbol);
extern int   strcmp(const char *s1, const char *s2);
extern const char *getprogname(void);
extern void  _dyld_register_func_for_add_image(void (*func)(const void *mh, intptr_t vmaddr_slide));

typedef void *id;
typedef void *Class;
typedef void *SEL;
typedef void *Method;
typedef void *IMP;

typedef Class        (*fn_objc_getClass)(const char *);
typedef Class        (*fn_object_getClass)(id);
typedef Class        (*fn_class_getSuperclass)(Class);
typedef SEL          (*fn_sel_registerName)(const char *);
typedef Method       (*fn_class_getInstanceMethod)(Class, SEL);
typedef IMP          (*fn_method_getImplementation)(Method);
typedef const char  *(*fn_method_getTypeEncoding)(Method);
typedef IMP          (*fn_class_replaceMethod)(Class, SEL, IMP, const char *);

typedef void *(*fn_IOServiceMatching)(const char *);
typedef uint32_t (*fn_IOServiceGetMatchingService)(uint32_t, void *);
typedef kern_return_t (*fn_IOServiceOpen)(uint32_t, task_port_t, uint32_t, uint32_t *);
typedef kern_return_t (*fn_IOConnectCallScalarMethod)(uint32_t, uint32_t, const uint64_t *, uint32_t, uint64_t *, uint32_t *);
typedef kern_return_t (*fn_IOObjectRelease)(uint32_t);

static fn_objc_getClass            pObjcGetClass;
static fn_object_getClass          pObjectGetClass;
static fn_class_getSuperclass      pClassGetSuperclass;
static fn_sel_registerName         pSelRegisterName;
static fn_class_getInstanceMethod  pClassGetInstanceMethod;
static fn_method_getImplementation pMethodGetImplementation;
static fn_method_getTypeEncoding   pMethodGetTypeEncoding;
static fn_class_replaceMethod      pClassReplaceMethod;

static int gHookedAvf = 0;
static int gHookedSb = 0;

static float gTorchLevel = 0.0f;
static uint32_t gTorchConn = 0u;

static void (*gOrigSbSetLevel)(id, SEL, uintptr_t) = NULL;
static void (*gOrigSbOn)(id, SEL, id) = NULL;
static void (*gOrigSbOff)(id, SEL, id) = NULL;
static void (*gOrigSbPrivOn)(id, SEL) = NULL;
static void (*gOrigSbPrivOff)(id, SEL) = NULL;

static void nuwa_torch_write_hw(float level) {
	if (level < 0.0f) level = 0.0f;
	if (level > 1.0f) level = 1.0f;
	uint32_t pct = (uint32_t)(level * 100.0f + 0.5f);
	if (level > 0.0f && pct == 0u) pct = 1u;
	if (pct > 100u) pct = 100u;

	static void *iokit = NULL;
	static fn_IOServiceMatching pMatch = NULL;
	static fn_IOServiceGetMatchingService pGet = NULL;
	static fn_IOServiceOpen pOpen = NULL;
	static fn_IOConnectCallScalarMethod pCall = NULL;
	static fn_IOObjectRelease pRel = NULL;
	if (!iokit) {
		iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY);
		if (iokit) {
			pMatch = (fn_IOServiceMatching)dlsym(iokit, "IOServiceMatching");
			pGet   = (fn_IOServiceGetMatchingService)dlsym(iokit, "IOServiceGetMatchingService");
			pOpen  = (fn_IOServiceOpen)dlsym(iokit, "IOServiceOpen");
			pCall  = (fn_IOConnectCallScalarMethod)dlsym(iokit, "IOConnectCallScalarMethod");
			pRel   = (fn_IOObjectRelease)dlsym(iokit, "IOObjectRelease");
		}
	}
	if (!gTorchConn && pMatch && pGet && pOpen) {
		uint32_t svc = pGet(0u, pMatch(NUWA_AUDIO_CLASS));
		if (svc) {
			(void)pOpen(svc, mach_task_self(), 0u, &gTorchConn);
			if (pRel) (void)pRel(svc);
		}
	}
	if (gTorchConn && pCall) {
		const uint64_t arg = (uint64_t)pct;
		(void)pCall(gTorchConn, NuwaAudioSetTorch, &arg, 1u, NULL, NULL);
	}
}

static void swizzle(Class cls, const char *selName, IMP replacement, IMP *origOut) {
	if (!cls || !pSelRegisterName || !pClassGetInstanceMethod || !pClassGetSuperclass ||
	    !pMethodGetImplementation || !pMethodGetTypeEncoding || !pClassReplaceMethod) return;
	SEL sel = pSelRegisterName(selName);
	Method m = pClassGetInstanceMethod(cls, sel);
	if (!m) return;
	/* Never clobber an inherited method (e.g. -[NSObject init]) on a superclass! */
	Class sup = pClassGetSuperclass(cls);
	if (sup && m == pClassGetInstanceMethod(sup, sel)) return;
	if (origOut) *origOut = pMethodGetImplementation(m);
	(void)pClassReplaceMethod(cls, sel, replacement, pMethodGetTypeEncoding(m));
}

static BOOL avf_yes(id self, SEL _cmd) { (void)self; (void)_cmd; return YES; }
static BOOL avf_no(id self, SEL _cmd)  { (void)self; (void)_cmd; return NO; }
static id   avf_init(id self, SEL _cmd) { (void)_cmd; return self; }
static float avf_level(id self, SEL _cmd) { (void)self; (void)_cmd; return gTorchLevel; }

static BOOL avf_turnPowerOn(id self, SEL _cmd, id *outErr) {
	(void)self; (void)_cmd;
	if (outErr) *outErr = NULL;
	if (gTorchLevel <= 0.0f) {
		gTorchLevel = 0.5f;
		nuwa_torch_write_hw(gTorchLevel);
	}
	return YES;
}

static void avf_turnPowerOff(id self, SEL _cmd) {
	(void)self; (void)_cmd;
	gTorchLevel = 0.0f;
	nuwa_torch_write_hw(0.0f);
}

static BOOL avf_setLevel(id self, SEL _cmd, float level, id *outErr) {
	(void)self; (void)_cmd;
	if (outErr) *outErr = NULL;
	if (level < 0.0f) level = 0.0f;
	if (level > 1.0f) level = 1.0f;
	gTorchLevel = level;
	nuwa_torch_write_hw(level);
	return YES;
}

static void sb_privOn(id self, SEL _cmd) {
	if (gOrigSbPrivOn) gOrigSbPrivOn(self, _cmd);
	if (gTorchLevel <= 0.0f) gTorchLevel = 0.5f;
	nuwa_torch_write_hw(gTorchLevel);
}

static void sb_privOff(id self, SEL _cmd) {
	if (gOrigSbPrivOff) gOrigSbPrivOff(self, _cmd);
	gTorchLevel = 0.0f;
	nuwa_torch_write_hw(0.0f);
}

static void sb_setLevel(id self, SEL _cmd, uintptr_t level) {
	if (gOrigSbSetLevel) gOrigSbSetLevel(self, _cmd, level);
	float f = (level == 0u) ? 0.0f : ((level >= 4u) ? 1.0f : (float)level * 0.25f);
	gTorchLevel = f;
	nuwa_torch_write_hw(f);
}

static void sb_turnOn(id self, SEL _cmd, id reason) {
	if (gOrigSbOn) gOrigSbOn(self, _cmd, reason);
	if (gTorchLevel <= 0.0f) {
		gTorchLevel = 0.5f;
		nuwa_torch_write_hw(0.5f);
	}
}

static void sb_turnOff(id self, SEL _cmd, id reason) {
	if (gOrigSbOff) gOrigSbOff(self, _cmd, reason);
	gTorchLevel = 0.0f;
	nuwa_torch_write_hw(0.0f);
}

static void nuwa_torch_install_hooks(void) {
	if (!pObjcGetClass || !pObjectGetClass) return;
	if (!gHookedAvf) {
		Class avf = pObjcGetClass("AVFlashlight");
		if (avf) {
			gHookedAvf = 1;
			swizzle(pObjectGetClass((id)avf), "hasFlashlight", (IMP)avf_yes, NULL);
			swizzle(avf, "init", (IMP)avf_init, NULL);
			swizzle(avf, "isAvailable", (IMP)avf_yes, NULL);
			swizzle(avf, "isOverheated", (IMP)avf_no, NULL);
			swizzle(avf, "flashlightLevel", (IMP)avf_level, NULL);
			swizzle(avf, "turnPowerOnWithError:", (IMP)avf_turnPowerOn, NULL);
			swizzle(avf, "turnPowerOff", (IMP)avf_turnPowerOff, NULL);
			swizzle(avf, "setFlashlightLevel:withError:", (IMP)avf_setLevel, NULL);
			swizzle(avf, "beamWidthControlSupported", (IMP)avf_no, NULL);
		}
	}
	if (!gHookedSb) {
		Class sb = pObjcGetClass("SBUIFlashlightController");
		if (sb) {
			gHookedSb = 1;
			swizzle(pObjectGetClass((id)sb), "deviceSupportsFlashlight", (IMP)avf_yes, NULL);
			swizzle(sb, "isAvailable", (IMP)avf_yes, NULL);
			swizzle(sb, "isOverheated", (IMP)avf_no, NULL);
			swizzle(sb, "setLevel:", (IMP)sb_setLevel, (IMP *)&gOrigSbSetLevel);
			swizzle(sb, "turnFlashlightOnForReason:", (IMP)sb_turnOn, (IMP *)&gOrigSbOn);
			swizzle(sb, "turnFlashlightOffForReason:", (IMP)sb_turnOff, (IMP *)&gOrigSbOff);
			swizzle(sb, "_turnPowerOn", (IMP)sb_privOn, (IMP *)&gOrigSbPrivOn);
			swizzle(sb, "_turnPowerOff", (IMP)sb_privOff, (IMP *)&gOrigSbPrivOff);
		}
	}
}

static void nuwa_torch_image_added(const void *mh, intptr_t slide) {
	(void)mh; (void)slide;
	if (!gHookedAvf || !gHookedSb) {
		nuwa_torch_install_hooks();
	}
}

__attribute__((constructor))
static void nuwa_torch_init(void) {
	const char *prog = getprogname();
	if (!prog || strcmp(prog, "SpringBoard") != 0) return;

	void *objc = dlopen("/usr/lib/libobjc.A.dylib", RTLD_LAZY);
	if (!objc) return;
	pObjcGetClass            = (fn_objc_getClass)dlsym(objc, "objc_getClass");
	pObjectGetClass          = (fn_object_getClass)dlsym(objc, "object_getClass");
	pClassGetSuperclass      = (fn_class_getSuperclass)dlsym(objc, "class_getSuperclass");
	pSelRegisterName         = (fn_sel_registerName)dlsym(objc, "sel_registerName");
	pClassGetInstanceMethod  = (fn_class_getInstanceMethod)dlsym(objc, "class_getInstanceMethod");
	pMethodGetImplementation = (fn_method_getImplementation)dlsym(objc, "method_getImplementation");
	pMethodGetTypeEncoding   = (fn_method_getTypeEncoding)dlsym(objc, "method_getTypeEncoding");
	pClassReplaceMethod      = (fn_class_replaceMethod)dlsym(objc, "class_replaceMethod");
	if (!pObjcGetClass || !pObjectGetClass) return;

	nuwa_torch_install_hooks();
	if (!gHookedAvf || !gHookedSb) {
		_dyld_register_func_for_add_image(nuwa_torch_image_added);
	}
}
