// SPDX-License-Identifier: BSD-2-Clause-Patent
// iOS AudioServerPlugIn (NuwaAudio.driver) for nuwa (Xiaomi 13 Pro, SM8550, iOS 16.7.16).
// Bridges mediaserverd/audiomxd to kernel IOService "NuwaAudio" (NuwaAudioService.cpp / NuwaAdsp.cpp)
// over shared memory rings (NuwaAudioAbi.h) and impersonates the built-in iPhone "Codec" speaker device
// so VirtualAudio creates the built-in speaker route, Control Center volume slider works, and real audio
// streams to the Dual CS35L41 AudioReach speaker graph.
#include <stddef.h>
#include <stdint.h>
#ifdef NUWA_NO_SDK
/* Self-contained Darwin arm64 ABI declarations (exact XNU / libSystem.B.dylib layout) */
typedef uint32_t mach_port_t;
typedef uint32_t task_port_t;
typedef int32_t  kern_return_t;
typedef uint64_t mach_vm_address_t;
typedef uint64_t mach_vm_size_t;
#define KERN_SUCCESS 0
#define KERN_FAILURE 5
#define RTLD_LAZY    0x1
#define RTLD_DEFAULT ((void *)-2)
typedef struct { uint32_t numer; uint32_t denom; } mach_timebase_info_data_t;
typedef struct { long __sig; char __opaque[56]; } pthread_mutex_t;
#define PTHREAD_MUTEX_INITIALIZER { 0x32AAABA7L, { 0 } }
typedef void *pthread_t;
struct timespec { long tv_sec; long tv_nsec; };
extern mach_port_t mach_task_self_;
#define mach_task_self() mach_task_self_
extern uint64_t mach_absolute_time(void);
extern kern_return_t mach_timebase_info(mach_timebase_info_data_t *info);
extern int pthread_mutex_lock(pthread_mutex_t *m);
extern int pthread_mutex_unlock(pthread_mutex_t *m);
extern int pthread_create(pthread_t *th, const void *attr, void *(*fn)(void *), void *arg);
extern int pthread_detach(pthread_t th);
extern int nanosleep(const struct timespec *rqtp, struct timespec *rmtp);
extern void *dlopen(const char *path, int mode);
extern void *dlsym(void *handle, const char *symbol);
extern void *memset(void *b, int c, size_t len);
extern void *memcpy(void *dst, const void *src, size_t n);
extern int   memcmp(const void *s1, const void *s2, size_t n);
extern int   strcmp(const char *s1, const char *s2);
extern char *strstr(const char *haystack, const char *needle);
extern int   getpagesize(void);
extern int   mprotect(void *addr, size_t len, int prot);
extern kern_return_t vm_protect(task_port_t target, mach_vm_address_t addr, mach_vm_size_t size, int set_max, int new_prot);
typedef struct { const char *dli_fname; void *dli_fbase; const char *dli_sname; void *dli_saddr; } Dl_info;
extern int dladdr(const void *addr, Dl_info *info);
struct mach_header;
extern void _dyld_register_func_for_add_image(void (*func)(const struct mach_header *mh, intptr_t vmaddr_slide));
extern float powf(float x, float y);
extern float sqrtf(float x);
static inline float fabsf(float x) { return __builtin_fabsf(x); }
static inline float fminf(float a, float b) { return a < b ? a : b; }
#else
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dlfcn.h>
#include <pthread.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#endif
#include "NuwaAudioAbi.h"

typedef int32_t  OSStatus;
typedef uint32_t UInt32;
typedef int32_t  SInt32;
typedef uint64_t UInt64;
typedef double   Float64;
typedef float    Float32;
typedef uint8_t  Boolean;
typedef uint32_t AudioObjectID;
typedef uint32_t AudioClassID;
typedef uint32_t AudioObjectPropertySelector;
typedef uint32_t AudioObjectPropertyScope;
typedef uint32_t AudioObjectPropertyElement;
typedef const void *CFTypeRef;
typedef const void *CFStringRef;
typedef const void *CFUUIDRef;
typedef const void *CFAllocatorRef;
typedef const void *CFDictionaryRef;
typedef void *LPVOID;
typedef uint32_t ULONG;
typedef int32_t  HRESULT;

typedef struct {
	uint8_t byte0, byte1, byte2, byte3, byte4, byte5, byte6, byte7;
	uint8_t byte8, byte9, byte10, byte11, byte12, byte13, byte14, byte15;
} CFUUIDBytes;

typedef struct {
	AudioObjectPropertySelector mSelector;
	AudioObjectPropertyScope    mScope;
	AudioObjectPropertyElement  mElement;
} AudioObjectPropertyAddress;

typedef struct {
	Float64 mSampleRate;
	UInt32  mFormatID;
	UInt32  mFormatFlags;
	UInt32  mBytesPerPacket;
	UInt32  mFramesPerPacket;
	UInt32  mBytesPerFrame;
	UInt32  mChannelsPerFrame;
	UInt32  mBitsPerChannel;
	UInt32  mReserved;
} AudioStreamBasicDescription;

typedef struct {
	AudioStreamBasicDescription mFormat;
	struct { Float64 mMinimum; Float64 mMaximum; } mSampleRateRange;
} AudioStreamRangedDescription;

typedef struct {
	Float64 mMinimum;
	Float64 mMaximum;
} AudioValueRange;

typedef struct {
	UInt32  mChannelLabel;
	UInt32  mChannelFlags;
	Float32 mCoordinates[3];
} AudioChannelDescription;

typedef struct {
	UInt32                  mChannelLayoutTag;
	UInt32                  mChannelBitmap;
	UInt32                  mNumberChannelDescriptions;
	AudioChannelDescription mChannelDescriptions[8];
} AudioChannelLayout8;

typedef struct {
	UInt32      mClientID;
	int32_t     mProcessID;
	Boolean     mIsNativeEndian;
	CFStringRef mBundleID;
} AudioServerPlugInClientInfo;

typedef struct {
	Float64 mSampleTime;
	UInt64  mHostTime;
	Float64 mRateScalar;
	UInt64  mWordClockTime;
	struct { UInt64 a; UInt64 b; UInt64 c; } mSMPTETime;
	UInt32  mFlags;
	UInt32  mReserved;
} AudioTimeStamp;

typedef struct {
	UInt64         mIOCycleCounter;
	UInt32         mNominalIOBufferFrameSize;
	AudioTimeStamp mCurrentTime;
	AudioTimeStamp mInputTime;
	AudioTimeStamp mOutputTime;
	Float64        mMasterHostTicksPerFrame;
	Float64        mDeviceHostTicksPerFrame;
} AudioServerPlugInIOCycleInfo;

extern CFStringRef CFStringCreateWithCString(CFAllocatorRef alloc, const char *cStr, UInt32 encoding);
extern Boolean CFEqual(CFTypeRef cf1, CFTypeRef cf2);
extern void CFRelease(CFTypeRef cf);

#define kCFStringEncodingUTF8 0x08000100u
#define kAudioHardwareNoError 0
#define kAudioHardwareUnknownPropertyError 'who?'
#define kAudioHardwareBadPropertySizeError '!siz'
#define kAudioHardwareBadObjectError       '!obj'
#define kAudioHardwareUnsupportedOperationError 'unop'
#define kAudioHardwareNotRunningError      'stop'
#define kAudioDeviceUnsupportedFormatError '!dat'

// Object IDs (4-device d22ap iPhone X built-in topology required by 20H392 VirtualAudio.plugin:
// Speaker + mandatory Hawking companion + Actuator + Codec with 'imic' data source)
enum {
	kObjPlugIn     = 1,
	kDevBase       = 16,
	kDevStride     = 8,
	kSubDev        = 0,
	kSubStreamOut  = 1,
	kSubStreamIn   = 2,
	kSubVolumeOut  = 3,
	kSubMuteOut    = 4,
	kSubDataSrcIn  = 5,
	kNumDevices    = 4,
	kDevIdxSpeaker = 0,
	kDevIdxHawking = 1,
	kDevIdxActuator = 2,
	kDevIdxCodec   = 3,
};

#define kScopeGlobal 'glob'
#define kScopeOutput 'outp'
#define kScopeInput  'inpt'

#define kClassObject           'aobj'
#define kClassPlugIn           'aplg'
#define kClassDevice           'adev'
#define kClassStream           'astr'
#define kClassControl          'actl'
#define kClassLevelControl     'levl'
#define kClassVolumeControl    'vlme'
#define kClassBoolControl      'togl'
#define kClassMuteControl      'mute'
#define kClassSelectorControl  'slct'
#define kClassDataSrcControl   'dsrc'

typedef struct NuwaDevDesc {
	const char *uid;
	UInt32 outCh;
	UInt32 inCh;
	UInt32 hasVol;
	UInt32 hasMute;
	UInt32 hasDsrc;
} NuwaDevDesc;

static const NuwaDevDesc kDevs[kNumDevices] = {
	{ "Speaker",  2u, 2u, 1u, 1u, 0u },
	{ "Hawking",  0u, 1u, 0u, 0u, 0u },
	{ "Actuator", 1u, 0u, 0u, 0u, 0u },
	{ "Codec",    0u, 1u, 0u, 0u, 1u },
};

static inline AudioObjectID devObjId(UInt32 idx, UInt32 sub) {
	return (AudioObjectID)(kDevBase + idx * kDevStride + sub);
}

static inline int decodeObj(AudioObjectID oid, UInt32 *outIdx, UInt32 *outSub) {
	if (oid < kDevBase) return 0;
	UInt32 rel = oid - kDevBase;
	UInt32 idx = rel / kDevStride;
	UInt32 sub = rel % kDevStride;
	if (idx >= kNumDevices) return 0;
	const NuwaDevDesc *d = &kDevs[idx];
	if (sub == kSubStreamOut && d->outCh == 0u) return 0;
	if (sub == kSubStreamIn  && d->inCh == 0u)  return 0;
	if (sub == kSubVolumeOut && !d->hasVol)     return 0;
	if (sub == kSubMuteOut   && !d->hasMute)    return 0;
	if (sub == kSubDataSrcIn && !d->hasDsrc)    return 0;
	if (sub > kSubDataSrcIn) return 0;
	if (outIdx) *outIdx = idx;
	if (outSub) *outSub = sub;
	return 1;
}

#define kOutCh              2u
#define NUWA_SAMPLE_RATE    ((Float64)NUWA_AUDIO_RATE)
#define NUWA_VOL_MIN_DB     (-58.0f)

// Dynamic IOKit bindings (no compile-time IOKit SDK tbd required)
typedef mach_port_t io_service_t;
typedef mach_port_t io_connect_t;
typedef CFDictionaryRef (*fn_IOServiceMatching)(const char *name);
typedef io_service_t (*fn_IOServiceGetMatchingService)(mach_port_t mainPort, CFDictionaryRef matching);
typedef kern_return_t (*fn_IOServiceOpen)(io_service_t service, task_port_t owningTask, uint32_t type, io_connect_t *connect);
typedef kern_return_t (*fn_IOServiceClose)(io_connect_t connect);
typedef kern_return_t (*fn_IOObjectRelease)(io_service_t object);
typedef kern_return_t (*fn_IOConnectMapMemory64)(io_connect_t connect, uint32_t memoryType, task_port_t intoTask,
                                                 mach_vm_address_t *atAddress, mach_vm_size_t *ofSize, uint32_t options);
typedef kern_return_t (*fn_IOConnectCallScalarMethod)(mach_port_t connection, uint32_t selector,
                                                      const uint64_t *input, uint32_t inputCnt,
                                                      uint64_t *output, uint32_t *outputCnt);

static fn_IOServiceMatching           pIOServiceMatching;
static fn_IOServiceGetMatchingService pIOServiceGetMatchingService;
static fn_IOServiceOpen               pIOServiceOpen;
static fn_IOServiceClose              pIOServiceClose;
static fn_IOObjectRelease             pIOObjectRelease;
static fn_IOConnectMapMemory64        pIOConnectMapMemory64;
static fn_IOConnectCallScalarMethod   pIOConnectCallScalarMethod;

static pthread_mutex_t gStateLock = PTHREAD_MUTEX_INITIALIZER;
static Float32  gVolumeScalar = 0.50f;
static UInt32   gMuted = 0u;
static UInt32   gStreamActive[kNumDevices][2] = { { 1u, 1u }, { 1u, 1u }, { 1u, 1u }, { 1u, 1u } };
static UInt32   gDevIoClients[kNumDevices] = { 0u, 0u, 0u, 0u };
static UInt64   gDevAnchorHost[kNumDevices] = { 0u, 0u, 0u, 0u };
static UInt64   gDevZeroOrigin[kNumDevices] = { 0u, 0u, 0u, 0u };
static UInt64   gDevZeroSeed[kNumDevices] = { 1u, 1u, 1u, 1u };
static UInt32   gActStreaming = 0u;
static UInt32   gActSilentFrames = 0u;
static UInt32   gDevExsm[kNumDevices] = { 0u, 0u, 0u, 0u };
static UInt32   gDevSiso[kNumDevices] = { 0u, 0u, 0u, 0u };
static UInt32   gDevDrte[kNumDevices] = { 0u, 0u, 0u, 0u };
static UInt32   gCodecDataSrc = 'imic';
static Float64  gHostTicksPerFrame = 0.0;
static io_connect_t      gConnect = 0;
static NuwaAudioControl *gControl = NULL;
static int16_t          *gOutRing = NULL;
static int16_t          *gInRing  = NULL;
static UInt64            gLastConnTry = 0u;
static UInt32            gLoadCount = 0u;
static UInt32            gPendingVolSets = 0u;

typedef struct AudioServerPlugInHostInterface {
	OSStatus (*PropertiesChanged)(const struct AudioServerPlugInHostInterface *inHost,
	                              AudioObjectID inObjectID,
	                              UInt32 inNumberAddresses,
	                              const AudioObjectPropertyAddress inAddresses[]);
	OSStatus (*CopyFromStorage)(const struct AudioServerPlugInHostInterface *inHost, CFStringRef inKey, CFTypeRef *outData);
	OSStatus (*WriteToStorage)(const struct AudioServerPlugInHostInterface *inHost, CFStringRef inKey, CFTypeRef inData);
	OSStatus (*DeleteFromStorage)(const struct AudioServerPlugInHostInterface *inHost, CFStringRef inKey);
	OSStatus (*RequestDeviceConfigurationChange)(const struct AudioServerPlugInHostInterface *inHost,
	                                             AudioObjectID inDeviceObjectID, UInt64 inChangeAction, void *inChangeInfo);
} AudioServerPlugInHostInterface;

static const AudioServerPlugInHostInterface *gHost = NULL;

typedef struct AudioServerPlugInDriverInterface {
	void *_reserved;
	HRESULT  (*QueryInterface)(void *inDriver, CFUUIDBytes inUUID, LPVOID *outInterface);
	ULONG    (*AddRef)(void *inDriver);
	ULONG    (*Release)(void *inDriver);
	OSStatus (*Initialize)(void *inDriver, void *inHost);
	OSStatus (*CreateDevice)(void *inDriver, CFTypeRef inDescription, const AudioServerPlugInClientInfo *inClientInfo, AudioObjectID *outDeviceObjectID);
	OSStatus (*DestroyDevice)(void *inDriver, AudioObjectID inDeviceObjectID);
	OSStatus (*AddDeviceClient)(void *inDriver, AudioObjectID inDeviceObjectID, const AudioServerPlugInClientInfo *inClientInfo);
	OSStatus (*RemoveDeviceClient)(void *inDriver, AudioObjectID inDeviceObjectID, const AudioServerPlugInClientInfo *inClientInfo);
	OSStatus (*PerformDeviceConfigurationChange)(void *inDriver, AudioObjectID inDeviceObjectID, UInt64 inChangeAction, void *inChangeInfo);
	OSStatus (*AbortDeviceConfigurationChange)(void *inDriver, AudioObjectID inDeviceObjectID, UInt64 inChangeAction, void *inChangeInfo);
	Boolean  (*HasProperty)(void *inDriver, AudioObjectID inObjectID, int32_t inClientProcessID, const AudioObjectPropertyAddress *inAddress);
	OSStatus (*IsPropertySettable)(void *inDriver, AudioObjectID inObjectID, int32_t inClientProcessID, const AudioObjectPropertyAddress *inAddress, Boolean *outIsSettable);
	OSStatus (*GetPropertyDataSize)(void *inDriver, AudioObjectID inObjectID, int32_t inClientProcessID, const AudioObjectPropertyAddress *inAddress, UInt32 inQualifierDataSize, const void *inQualifierData, UInt32 *outDataSize);
	OSStatus (*GetPropertyData)(void *inDriver, AudioObjectID inObjectID, int32_t inClientProcessID, const AudioObjectPropertyAddress *inAddress, UInt32 inQualifierDataSize, const void *inQualifierData, UInt32 inDataSize, UInt32 *outDataSize, void *outData);
	OSStatus (*SetPropertyData)(void *inDriver, AudioObjectID inObjectID, int32_t inClientProcessID, const AudioObjectPropertyAddress *inAddress, UInt32 inQualifierDataSize, const void *inQualifierData, UInt32 inDataSize, const void *inData);
	OSStatus (*StartIO)(void *inDriver, AudioObjectID inDeviceObjectID, UInt32 inClientID);
	OSStatus (*StopIO)(void *inDriver, AudioObjectID inDeviceObjectID, UInt32 inClientID);
	OSStatus (*GetZeroTimeStamp)(void *inDriver, AudioObjectID inDeviceObjectID, UInt32 inClientID, Float64 *outSampleTime, UInt64 *outHostTime, UInt64 *outSeed);
	OSStatus (*WillDoIOOperation)(void *inDriver, AudioObjectID inDeviceObjectID, UInt32 inClientID, UInt32 inOperationID, Boolean *outWillDo, Boolean *outWillDoInPlace);
	OSStatus (*BeginIOOperation)(void *inDriver, AudioObjectID inDeviceObjectID, UInt32 inClientID, UInt32 inOperationID, UInt32 inIOBufferFrameSize, const AudioServerPlugInIOCycleInfo *inIOCycleInfo);
	OSStatus (*DoIOOperation)(void *inDriver, AudioObjectID inDeviceObjectID, AudioObjectID inStreamObjectID, UInt32 inClientID, UInt32 inOperationID, UInt32 inIOBufferFrameSize, const AudioServerPlugInIOCycleInfo *inIOCycleInfo, void *ioMainBuffer, void *ioSecondaryBuffer);
	OSStatus (*EndIOOperation)(void *inDriver, AudioObjectID inDeviceObjectID, UInt32 inClientID, UInt32 inOperationID, UInt32 inIOBufferFrameSize, const AudioServerPlugInIOCycleInfo *inIOCycleInfo);
} AudioServerPlugInDriverInterface;

static AudioServerPlugInDriverInterface gDriverVtbl;
static AudioServerPlugInDriverInterface *gDriverPtr = &gDriverVtbl;

static inline NuwaAudioDiag *getDiag(void) {
	return gControl ? (NuwaAudioDiag *)((uint8_t *)gControl + NUWA_AUDIO_DIAG_OFFSET) : NULL;
}

static Float32 nuwaScalarToDb(Float32 scalar) {
	if (scalar < 0.0f) scalar = 0.0f;
	if (scalar > 1.0f) scalar = 1.0f;
	Float32 r = 1.0f - scalar;
	return NUWA_VOL_MIN_DB * r * r;
}

static Float32 nuwaDbToScalar(Float32 db) {
	if (db <= NUWA_VOL_MIN_DB) return 0.0f;
	if (db >= 0.0f) return 1.0f;
	return 1.0f - sqrtf(db / NUWA_VOL_MIN_DB);
}

static Float32 nuwaGain(void) {
	if (gMuted || gVolumeScalar <= 0.0f) return 0.0f;
	return powf(10.0f, nuwaScalarToDb(gVolumeScalar) / 20.0f);
}

static void nuwaInitTimebaseLocked(void) {
	mach_timebase_info_data_t tb = { 1u, 1u };
	(void)mach_timebase_info(&tb);
	if (tb.numer == 0u || tb.denom == 0u) { tb.numer = 1u; tb.denom = 1u; }
	Float64 ticksPerSec = 1000000000.0 * ((Float64)tb.denom / (Float64)tb.numer);
	gHostTicksPerFrame = ticksPerSec / NUWA_SAMPLE_RATE;
}

static void loadIOKitSymbols(void) {
	if (pIOServiceMatching) return;
	void *h = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY);
	if (!h) return;
	pIOServiceMatching           = (fn_IOServiceMatching)dlsym(h, "IOServiceMatching");
	pIOServiceGetMatchingService = (fn_IOServiceGetMatchingService)dlsym(h, "IOServiceGetMatchingService");
	pIOServiceOpen               = (fn_IOServiceOpen)dlsym(h, "IOServiceOpen");
	pIOServiceClose              = (fn_IOServiceClose)dlsym(h, "IOServiceClose");
	pIOObjectRelease             = (fn_IOObjectRelease)dlsym(h, "IOObjectRelease");
	pIOConnectMapMemory64        = (fn_IOConnectMapMemory64)dlsym(h, "IOConnectMapMemory64");
	pIOConnectCallScalarMethod   = (fn_IOConnectCallScalarMethod)dlsym(h, "IOConnectCallScalarMethod");
}

static uint64_t scanHostClockConst(const uint32_t *code, unsigned maxInsns, unsigned depth) {
	if (!code) return 0;
	for (unsigned i = 0; i + 1u < maxInsns; ++i) {
		const uint32_t insn = code[i];
		if (insn == 0xD65F03C0u) break; // ret
		if ((insn & 0x9F000000u) == 0x90000000u) {
			const uint32_t rd = insn & 31u;
			int64_t page = (int64_t)(((insn >> 5) & 0x7FFFFu) << 2 | ((insn >> 29) & 3u));
			if (page & (1 << 20)) page -= (1 << 21);
			const uint64_t pageBase = (((uintptr_t)&code[i]) & ~(uintptr_t)0xFFF) + (uint64_t)(page << 12);
			for (unsigned j = i + 1u; j < i + 6u && j < maxInsns; ++j) {
				const uint32_t nxt = code[j];
				if ((nxt & 0xFFC00000u) == 0xFD400000u && ((nxt >> 5) & 31u) == rd) {
					return pageBase + ((nxt >> 10) & 0xFFFu) * 8u;
				}
				if ((nxt & 0xFFC00000u) == 0x91000000u && ((nxt >> 5) & 31u) == rd && j + 1u < maxInsns) {
					const uint32_t imm12 = (nxt >> 10) & 0xFFFu;
					const uint32_t addRd = nxt & 31u;
					const uint32_t ldr = code[j + 1u];
					if ((ldr & 0xFFC00000u) == 0xFD400000u && ((ldr >> 5) & 31u) == addRd) {
						return pageBase + imm12 + ((ldr >> 10) & 0xFFFu) * 8u;
					}
				}
			}
		}
		if (depth < 3u && ((insn & 0xFC000000u) == 0x94000000u || (insn & 0xFC000000u) == 0x14000000u)) {
			int32_t imm26 = (int32_t)(insn & 0x03FFFFFFu);
			if (imm26 & 0x02000000) imm26 |= (int32_t)0xFC000000u;
			const uint32_t *callee = code + i + imm26;
			uint64_t sub = scanHostClockConst(callee, 64u, depth + 1u);
			if (sub) return sub;
		}
	}
	return 0;
}

static void patchHostClockLocked(void) {
	NuwaAudioDiag *dg = getDiag();
	if (!dg || !gConnect || !pIOConnectCallScalarMethod) return;
	void *ca = dlopen("/System/Library/Frameworks/CoreAudio.framework/CoreAudio", RTLD_LAZY);
	void *sym = ca ? dlsym(ca, "AudioGetHostClockFrequency") : dlsym(RTLD_DEFAULT, "AudioGetHostClockFrequency");
	if (!sym) sym = dlsym(RTLD_DEFAULT, "AudioGetHostClockFrequency");
	uintptr_t addr = (uintptr_t)sym & (((uintptr_t)1 << 47) - 1);
	if (!addr) { dg->host_clock_result = -1; return; }
	const uint32_t *code = (const uint32_t *)addr;
	uint64_t target = scanHostClockConst(code, 64u, 0u);
	if (!target) { dg->host_clock_result = -2; dg->host_clock = code[0]; return; }
	kern_return_t kr = pIOConnectCallScalarMethod(gConnect, NuwaAudioSetHostClock, &target, 1u, NULL, NULL);
	dg->host_clock_result = (int32_t)kr;
	Float64 (*fn)(void) = (Float64 (*)(void))addr;
	dg->host_clock = (uint32_t)fn();
}

static int connectServiceLocked(int force) {
	if (gControl) return 0;
	const uint64_t now = mach_absolute_time();
	if (!force && gLastConnTry && (now - gLastConnTry) < 38400000ULL) return -1; // ~2s throttle
	gLastConnTry = now;
	loadIOKitSymbols();
	if (!pIOServiceMatching || !pIOServiceGetMatchingService || !pIOServiceOpen ||
	    !pIOConnectMapMemory64 || !pIOConnectCallScalarMethod) {
		return -1;
	}
	io_service_t svc = pIOServiceGetMatchingService(0, pIOServiceMatching(NUWA_AUDIO_CLASS));
	if (!svc) return -1;
	kern_return_t kr = pIOServiceOpen(svc, mach_task_self(), 0, &gConnect);
	if (pIOObjectRelease) pIOObjectRelease(svc);
	if (kr != KERN_SUCCESS || !gConnect) { gConnect = 0; return -1; }

	mach_vm_address_t aCtl = 0, aOut = 0, aIn = 0;
	mach_vm_size_t sCtl = 0, sOut = 0, sIn = 0;
	if (pIOConnectMapMemory64(gConnect, NuwaAudioMemoryControl, mach_task_self(), &aCtl, &sCtl, 1u) != KERN_SUCCESS ||
	    pIOConnectMapMemory64(gConnect, NuwaAudioMemoryOutput,  mach_task_self(), &aOut, &sOut, 1u) != KERN_SUCCESS ||
	    pIOConnectMapMemory64(gConnect, NuwaAudioMemoryInput,   mach_task_self(), &aIn,  &sIn,  1u) != KERN_SUCCESS) {
		if (pIOServiceClose) pIOServiceClose(gConnect);
		gConnect = 0;
		return -1;
	}
	NuwaAudioControl *c = (NuwaAudioControl *)(uintptr_t)aCtl;
	if (c->magic != NUWA_AUDIO_MAGIC || c->version != NUWA_AUDIO_VERSION) {
		if (pIOServiceClose) pIOServiceClose(gConnect);
		gConnect = 0;
		return -1;
	}
	gControl = c;
	gOutRing = (int16_t *)(uintptr_t)aOut;
	gInRing  = (int16_t *)(uintptr_t)aIn;
	if (c->ticks_per_frame_q32) {
		gHostTicksPerFrame = (Float64)c->ticks_per_frame_q32 / 4294967296.0;
	}
	NuwaAudioDiag *dg = getDiag();
	if (dg) {
		dg->loads += (gLoadCount ? gLoadCount : 1u);
		dg->volume_milli = (UInt32)(gVolumeScalar * 1000.0f);
		dg->volume_sets += gPendingVolSets;
		dg->muted = gMuted;
		gPendingVolSets = 0u;
	}
	patchHostClockLocked();
	return 0;
}

static void *connectRetryThread(void *arg) {
	(void)arg;
	for (unsigned i = 0; i < 40u; ++i) {
		pthread_mutex_lock(&gStateLock);
		int ok = (connectServiceLocked(1) == 0);
		pthread_mutex_unlock(&gStateLock);
		if (ok) break;
		struct timespec ts = { 2, 0 };
		nanosleep(&ts, NULL);
	}
	return NULL;
}

static kern_return_t callServiceLocked(uint32_t selector) {
	if (!gConnect || !pIOConnectCallScalarMethod) return KERN_FAILURE;
	return pIOConnectCallScalarMethod(gConnect, selector, NULL, 0, NULL, NULL);
}

static AudioStreamBasicDescription makeAsbd(UInt32 ch) {
	AudioStreamBasicDescription f;
	memset(&f, 0, sizeof(f));
	f.mSampleRate = NUWA_SAMPLE_RATE;
	f.mFormatID = 'lpcm';
	f.mFormatFlags = 0x09u; // Float | Packed
	f.mBytesPerPacket = 4u * ch;
	f.mFramesPerPacket = 1u;
	f.mBytesPerFrame = 4u * ch;
	f.mChannelsPerFrame = ch;
	f.mBitsPerChannel = 32u;
	return f;
}

static int isControlSub(UInt32 sub) {
	return sub == kSubVolumeOut || sub == kSubMuteOut || sub == kSubDataSrcIn;
}

static HRESULT drvQueryInterface(void *inDriver, CFUUIDBytes inUUID, LPVOID *outInterface) {
	(void)inDriver;
	if (!outInterface) return (HRESULT)0x80000005u;
	*outInterface = NULL;
	static const CFUUIDBytes kIUnknownUUID = {
		0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46
	};
	static const CFUUIDBytes kDriverV1UUID = {
		0xEE,0xA5,0x77,0x3D,0xCC,0x43,0x49,0xF1,0x8E,0x00,0x8F,0x96,0xE7,0xD2,0x3B,0x17
	};
	if (memcmp(&inUUID, &kIUnknownUUID, sizeof(CFUUIDBytes)) == 0 ||
	    memcmp(&inUUID, &kDriverV1UUID, sizeof(CFUUIDBytes)) == 0) {
		*outInterface = &gDriverPtr;
		return 0;
	}
	return (HRESULT)0x80000004u;
}
static ULONG drvAddRef(void *d) { (void)d; return 1; }
static ULONG drvRelease(void *d) { (void)d; return 1; }

static OSStatus drvInitialize(void *inDriver, void *inHost) {
	(void)inDriver;
	pthread_mutex_lock(&gStateLock);
	gHost = (const AudioServerPlugInHostInterface *)inHost;
	gLoadCount++;
	nuwaInitTimebaseLocked();
	int rc = connectServiceLocked(1);
	pthread_mutex_unlock(&gStateLock);
	if (rc != 0) {
		pthread_t th;
		if (pthread_create(&th, NULL, connectRetryThread, NULL) == 0) {
			pthread_detach(th);
		}
	}
	return kAudioHardwareNoError;
}

static OSStatus drvCreateDevice(void *d, CFTypeRef desc, const AudioServerPlugInClientInfo *c, AudioObjectID *o) { (void)d;(void)desc;(void)c;(void)o; return kAudioHardwareUnsupportedOperationError; }
static OSStatus drvDestroyDevice(void *d, AudioObjectID id) { (void)d;(void)id; return kAudioHardwareUnsupportedOperationError; }
static OSStatus drvAddClient(void *d, AudioObjectID id, const AudioServerPlugInClientInfo *c) { (void)d;(void)id;(void)c; return kAudioHardwareNoError; }
static OSStatus drvRemoveClient(void *d, AudioObjectID id, const AudioServerPlugInClientInfo *c) { (void)d;(void)id;(void)c; return kAudioHardwareNoError; }
static OSStatus drvPerformCfg(void *d, AudioObjectID id, UInt64 a, void *i) { (void)d;(void)id;(void)a;(void)i; return kAudioHardwareNoError; }
static OSStatus drvAbortCfg(void *d, AudioObjectID id, UInt64 a, void *i) { (void)d;(void)id;(void)a;(void)i; return kAudioHardwareNoError; }

static OSStatus getPropDataInternal(AudioObjectID oid, const AudioObjectPropertyAddress *addr,
                                    UInt32 qsz, const void *q, UInt32 inSz, UInt32 *outSz, void *out) {
	const UInt32 s = addr->mSelector;
	UInt32 idx = 0u, sub = 0u;
	const int isDevObj = (oid != kObjPlugIn) && decodeObj(oid, &idx, &sub);
	if (oid != kObjPlugIn && !isDevObj) return kAudioHardwareBadObjectError;

	if (s == 'cust' || ((s == 'box#' || s == 'clk#') && oid == kObjPlugIn) ||
	    (s == 'taps' && (oid == kObjPlugIn || sub == kSubDev || sub == kSubStreamOut || sub == kSubStreamIn))) {
		*outSz = 0u;
		return kAudioHardwareNoError;
	}
	if (s == 'bcls') {
		if (inSz < sizeof(AudioClassID)) return kAudioHardwareBadPropertySizeError;
		AudioClassID bc = kClassObject;
		if (isDevObj) {
			if (sub == kSubVolumeOut) bc = kClassLevelControl;
			else if (sub == kSubMuteOut) bc = kClassBoolControl;
			else if (sub == kSubDataSrcIn) bc = kClassSelectorControl;
		}
		*(AudioClassID *)out = bc;
		*outSz = sizeof(AudioClassID);
		return kAudioHardwareNoError;
	}
	if (s == 'clas') {
		if (inSz < sizeof(AudioClassID)) return kAudioHardwareBadPropertySizeError;
		AudioClassID cl = kClassPlugIn;
		if (isDevObj) {
			if (sub == kSubDev) cl = kClassDevice;
			else if (sub == kSubStreamOut || sub == kSubStreamIn) cl = kClassStream;
			else if (sub == kSubVolumeOut) cl = kClassVolumeControl;
			else if (sub == kSubMuteOut) cl = kClassMuteControl;
			else if (sub == kSubDataSrcIn) cl = kClassDataSrcControl;
		}
		*(AudioClassID *)out = cl;
		*outSz = sizeof(AudioClassID);
		return kAudioHardwareNoError;
	}
	if (s == 'stdv') {
		if (inSz < sizeof(AudioObjectID)) return kAudioHardwareBadPropertySizeError;
		*(AudioObjectID *)out = (oid == kObjPlugIn) ? 0u :
		                        (sub == kSubDev) ? kObjPlugIn : devObjId(idx, kSubDev);
		*outSz = sizeof(AudioObjectID);
		return kAudioHardwareNoError;
	}

	if (oid == kObjPlugIn) {
		if (s == 'lmak') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, "UniXNU", kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		if (s == 'dev#' || s == 'ownd') {
			UInt32 o = 0u;
			for (UInt32 i = 0u; i < kNumDevices; ++i) {
				if ((o + 1u) * sizeof(AudioObjectID) > inSz) break;
				((AudioObjectID *)out)[o++] = devObjId(i, kSubDev);
			}
			*outSz = o * (UInt32)sizeof(AudioObjectID);
			return kAudioHardwareNoError;
		}
		if (s == 'uidd') {
			if (inSz < sizeof(AudioObjectID)) return kAudioHardwareBadPropertySizeError;
			AudioObjectID dev = 0u;
			if (qsz >= sizeof(CFStringRef) && q) {
				CFStringRef qs = *(const CFStringRef *)q;
				if (qs) {
					for (UInt32 i = 0u; i < kNumDevices; ++i) {
						CFStringRef exp = CFStringCreateWithCString(NULL, kDevs[i].uid, kCFStringEncodingUTF8);
						if (exp) {
							if (CFEqual(qs, exp)) dev = devObjId(i, kSubDev);
							CFRelease(exp);
							if (dev) break;
						}
					}
				}
			}
			*(AudioObjectID *)out = dev;
			*outSz = sizeof(AudioObjectID);
			return kAudioHardwareNoError;
		}
		if (s == 'rsrc') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, "", kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		return kAudioHardwareUnknownPropertyError;
	}

	const NuwaDevDesc *dev = &kDevs[idx];
	if (sub == kSubDev) {
		if (s == 'lnam' || s == 'lmod' || s == 'uid ' || s == 'muid') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, dev->uid, kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		if (s == 'lmak') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, "Apple Inc.", kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		if (s == 'akin') {
			if (inSz < sizeof(AudioObjectID)) return kAudioHardwareBadPropertySizeError;
			*(AudioObjectID *)out = oid;
			*outSz = sizeof(AudioObjectID);
			return kAudioHardwareNoError;
		}
		if (s == 'tran') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 'bltn';
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'clka') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 'rawc';
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'dflt' || s == 'sflt') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			UInt32 v = 0u;
			if (addr->mScope == kScopeInput) v = (idx == kDevIdxCodec) ? 1u : 0u;
			else v = (idx == kDevIdxSpeaker) ? 1u : 0u;
			*(UInt32 *)out = v;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'livn' || s == 'cstb' || s == 'jack') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 1u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'hidn' || s == 'clkd' || s == 'accs' || s == 'auto') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 0u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'exsm' || s == 'siso' || s == 'drte') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = (s == 'exsm') ? gDevExsm[idx] : (s == 'siso') ? gDevSiso[idx] : gDevDrte[idx];
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'ltnc') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 0u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'saft') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			UInt32 saft = 0u;
			if (idx == kDevIdxSpeaker && addr->mScope != kScopeInput) {
				saft = gControl ? (gControl->lead_frames + 2u * NUWA_AUDIO_PERIOD_FRAMES) : 64u;
			}
			*(UInt32 *)out = saft;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'ring') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = NUWA_AUDIO_RING_FRAMES;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'goin') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = (gDevIoClients[idx] > 0u) ? 1u : 0u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'nsrt') {
			if (inSz < sizeof(Float64)) return kAudioHardwareBadPropertySizeError;
			*(Float64 *)out = NUWA_SAMPLE_RATE;
			*outSz = sizeof(Float64);
			return kAudioHardwareNoError;
		}
		if (s == 'nsr#') {
			if (inSz < sizeof(AudioValueRange)) return kAudioHardwareBadPropertySizeError;
			AudioValueRange r = { NUWA_SAMPLE_RATE, NUWA_SAMPLE_RATE };
			*(AudioValueRange *)out = r;
			*outSz = sizeof(r);
			return kAudioHardwareNoError;
		}
		if (s == 'dch2') {
			const UInt32 chCnt = (addr->mScope == kScopeInput) ? dev->inCh : dev->outCh;
			if (chCnt == 0u) return kAudioHardwareUnknownPropertyError;
			if (inSz < 2u * sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			UInt32 *ch = (UInt32 *)out;
			ch[0] = 1u;
			ch[1] = (chCnt >= 2u) ? 2u : 1u;
			*outSz = 2u * sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'srnd') {
			const UInt32 chCnt = (addr->mScope == kScopeInput) ? dev->inCh : dev->outCh;
			if (chCnt == 0u) return kAudioHardwareUnknownPropertyError;
			const UInt32 bytes = (UInt32)offsetof(AudioChannelLayout8, mChannelDescriptions);
			if (inSz < bytes) return kAudioHardwareBadPropertySizeError;
			AudioChannelLayout8 *cl = (AudioChannelLayout8 *)out;
			memset(cl, 0, bytes);
			cl->mChannelLayoutTag = (chCnt >= 2u) ? ((101u << 16) | 2u) : ((100u << 16) | 1u);
			cl->mNumberChannelDescriptions = 0u;
			*outSz = bytes;
			return kAudioHardwareNoError;
		}
		if (s == 'ownd' || s == 'stm#' || s == 'ctrl') {
			AudioObjectID list[6];
			UInt32 subs[6];
			UInt32 n = 0u;
			if (addr->mScope != kScopeInput && dev->outCh > 0u)  { list[n] = devObjId(idx, kSubStreamOut); subs[n++] = kSubStreamOut; }
			if (addr->mScope != kScopeOutput && dev->inCh > 0u)  { list[n] = devObjId(idx, kSubStreamIn);  subs[n++] = kSubStreamIn; }
			if (addr->mScope != kScopeInput && dev->hasVol)      { list[n] = devObjId(idx, kSubVolumeOut); subs[n++] = kSubVolumeOut; }
			if (addr->mScope != kScopeInput && dev->hasMute)     { list[n] = devObjId(idx, kSubMuteOut);   subs[n++] = kSubMuteOut; }
			if (addr->mScope != kScopeOutput && dev->hasDsrc)    { list[n] = devObjId(idx, kSubDataSrcIn); subs[n++] = kSubDataSrcIn; }
			UInt32 o = 0u;
			for (UInt32 i = 0u; i < n; ++i) {
				if (s == 'stm#' && isControlSub(subs[i])) continue;
				if (s == 'ctrl' && !isControlSub(subs[i])) continue;
				if ((o + 1u) * sizeof(AudioObjectID) > inSz) break;
				((AudioObjectID *)out)[o++] = list[i];
			}
			*outSz = o * (UInt32)sizeof(AudioObjectID);
			return kAudioHardwareNoError;
		}
		return kAudioHardwareUnknownPropertyError;
	}

	if (sub == kSubStreamOut || sub == kSubStreamIn) {
		const UInt32 ch = (sub == kSubStreamOut) ? dev->outCh : dev->inCh;
		if (s == 'ownd') { *outSz = 0u; return kAudioHardwareNoError; }
		if (s == 'lnam') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, dev->uid, kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		if (s == 'sact') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = gStreamActive[idx][(sub == kSubStreamIn) ? 1u : 0u] ? 1u : 0u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'sdir') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = (sub == kSubStreamIn) ? 1u : 0u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'term') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = (sub == kSubStreamOut) ? 'spkr' : 'micr';
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'schn') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 1u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'ltnc') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 0u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'sfmt' || s == 'pft ') {
			if (inSz < sizeof(AudioStreamBasicDescription)) return kAudioHardwareBadPropertySizeError;
			*(AudioStreamBasicDescription *)out = makeAsbd(ch);
			*outSz = sizeof(AudioStreamBasicDescription);
			return kAudioHardwareNoError;
		}
		if (s == 'sfma' || s == 'pfta') {
			if (inSz < sizeof(AudioStreamRangedDescription)) return kAudioHardwareBadPropertySizeError;
			AudioStreamRangedDescription rd;
			rd.mFormat = makeAsbd(ch);
			rd.mSampleRateRange.mMinimum = NUWA_SAMPLE_RATE;
			rd.mSampleRateRange.mMaximum = NUWA_SAMPLE_RATE;
			*(AudioStreamRangedDescription *)out = rd;
			*outSz = sizeof(rd);
			return kAudioHardwareNoError;
		}
		return kAudioHardwareUnknownPropertyError;
	}

	if (sub == kSubMuteOut) {
		if (s == 'ownd') { *outSz = 0u; return kAudioHardwareNoError; }
		if (s == 'cscp') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(UInt32 *)out = kScopeOutput; *outSz = 4u; return 0; }
		if (s == 'celm') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(UInt32 *)out = 0u; *outSz = 4u; return 0; }
		if (s == 'bcvl') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(UInt32 *)out = gMuted ? 1u : 0u; *outSz = 4u; return 0; }
		return kAudioHardwareUnknownPropertyError;
	}

	if (sub == kSubVolumeOut) {
		if (s == 'ownd') { *outSz = 0u; return kAudioHardwareNoError; }
		if (s == 'cscp') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(UInt32 *)out = kScopeOutput; *outSz = 4u; return 0; }
		if (s == 'celm') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(UInt32 *)out = 0u; *outSz = 4u; return 0; }
		if (s == 'lcsv') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(Float32 *)out = gVolumeScalar; *outSz = 4u; return 0; }
		if (s == 'lcdv') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(Float32 *)out = nuwaScalarToDb(gVolumeScalar); *outSz = 4u; return 0; }
		if (s == 'lcdr') {
			if (inSz < sizeof(AudioValueRange)) return kAudioHardwareBadPropertySizeError;
			AudioValueRange r = { (Float64)NUWA_VOL_MIN_DB, 0.0 };
			*(AudioValueRange *)out = r; *outSz = sizeof(r); return 0;
		}
		if (s == 'lcsd') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(Float32 *)out = nuwaScalarToDb(*(Float32 *)out); *outSz = 4u; return 0; }
		if (s == 'lcds') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(Float32 *)out = nuwaDbToScalar(*(Float32 *)out); *outSz = 4u; return 0; }
		return kAudioHardwareUnknownPropertyError;
	}

	if (sub == kSubDataSrcIn) {
		if (s == 'ownd') { *outSz = 0u; return kAudioHardwareNoError; }
		if (s == 'cscp') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(UInt32 *)out = kScopeInput; *outSz = 4u; return 0; }
		if (s == 'celm') { if (inSz < 4u) return kAudioHardwareBadPropertySizeError; *(UInt32 *)out = 0u; *outSz = 4u; return 0; }
		if (s == 'scci' || s == 'scai') {
			if (inSz < 4u) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = gCodecDataSrc;
			*outSz = 4u;
			return kAudioHardwareNoError;
		}
		if (s == 'scin') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, "Bottom", kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		return kAudioHardwareUnknownPropertyError;
	}

	return kAudioHardwareBadObjectError;
}

static OSStatus drvGetData(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr,
                           UInt32 qsz, const void *q, UInt32 inSz, UInt32 *outSz, void *out) {
	(void)d; (void)pid;
	if (!addr || !outSz || (!out && inSz > 0u)) return kAudioHardwareBadPropertySizeError;
	pthread_mutex_lock(&gStateLock);
	if (!gControl) (void)connectServiceLocked(0);
	OSStatus r = getPropDataInternal(oid, addr, qsz, q, inSz, outSz, out);
	if (r == kAudioHardwareUnknownPropertyError) {
		NuwaAudioDiag *dg = getDiag();
		if (dg) {
			const UInt32 sel = addr->mSelector;
			const UInt32 wh  = ((UInt32)oid << 24) | (addr->mScope >> 24);
			UInt32 n = dg->count;
			int dup = 0;
			for (UInt32 i = 0; i < n && i < NUWA_AUDIO_DIAG_SLOTS; ++i) {
				if (dg->selector[i] == sel && dg->where[i] == wh) { dup = 1; break; }
			}
			if (!dup && n < NUWA_AUDIO_DIAG_SLOTS) {
				dg->selector[n] = sel;
				dg->where[n] = wh;
				dg->count = n + 1u;
			}
		}
	}
	pthread_mutex_unlock(&gStateLock);
	return r;
}

static OSStatus drvGetSize(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr,
                           UInt32 qsz, const void *q, UInt32 *outSz) {
	(void)d; (void)pid;
	if (!addr || !outSz) return kAudioHardwareBadPropertySizeError;
	uint8_t scratch[512];
	UInt32 written = 0u;
	pthread_mutex_lock(&gStateLock);
	OSStatus r = getPropDataInternal(oid, addr, qsz, q, sizeof(scratch), &written, scratch);
	pthread_mutex_unlock(&gStateLock);
	if (r == kAudioHardwareNoError) {
		const UInt32 s = addr->mSelector;
		if (written == sizeof(CFStringRef) &&
		    (s == 'lmak' || s == 'lnam' || s == 'lmod' || s == 'uid ' || s == 'muid' ||
		     s == 'rsrc' || s == 'scin')) {
			CFStringRef str = *(CFStringRef *)scratch;
			if (str) CFRelease(str);
		}
		*outSz = written;
	}
	return r;
}

static Boolean drvHasProperty(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr) {
	UInt32 sz = 0u;
	return drvGetSize(d, oid, pid, addr, 0u, NULL, &sz) == kAudioHardwareNoError ? 1 : 0;
}

static OSStatus drvIsSettable(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr, Boolean *outSet) {
	if (!addr || !outSet) return kAudioHardwareBadPropertySizeError;
	UInt32 idx = 0u, sub = 0u;
	const int ok = decodeObj(oid, &idx, &sub);
	const UInt32 s = addr->mSelector;
	*outSet = (ok &&
	           ((sub == kSubVolumeOut && (s == 'lcsv' || s == 'lcdv')) ||
	            (sub == kSubMuteOut && s == 'bcvl') ||
	            (sub == kSubDataSrcIn && s == 'scci') ||
	            ((sub == kSubStreamOut || sub == kSubStreamIn) && (s == 'sfmt' || s == 'pft ' || s == 'sact')) ||
	            (sub == kSubDev && (s == 'nsrt' || s == 'exsm' || s == 'siso' || s == 'drte')))) ? 1 : 0;
	return drvHasProperty(d, oid, pid, addr) ? kAudioHardwareNoError : kAudioHardwareUnknownPropertyError;
}

static OSStatus drvSetData(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr,
                           UInt32 qsz, const void *q, UInt32 inSz, const void *inData) {
	(void)d; (void)pid; (void)qsz; (void)q;
	if (!addr || !inData) return kAudioHardwareBadPropertySizeError;
	UInt32 idx = 0u, sub = 0u;
	if (!decodeObj(oid, &idx, &sub)) return kAudioHardwareBadObjectError;

	const AudioServerPlugInHostInterface *host = NULL;
	AudioObjectPropertyAddress changed[2];
	UInt32 numChanged = 0u;
	AudioObjectID notifyObj = oid;

	pthread_mutex_lock(&gStateLock);
	if (!gControl) (void)connectServiceLocked(0);
	host = gHost;
	if (sub == kSubVolumeOut && (addr->mSelector == 'lcsv' || addr->mSelector == 'lcdv')) {
		if (inSz < sizeof(Float32)) { pthread_mutex_unlock(&gStateLock); return kAudioHardwareBadPropertySizeError; }
		Float32 v = *(const Float32 *)inData;
		if (addr->mSelector == 'lcdv') v = nuwaDbToScalar(v);
		if (v < 0.0f) v = 0.0f;
		if (v > 1.0f) v = 1.0f;
		gVolumeScalar = v;
		NuwaAudioDiag *dg = getDiag();
		if (dg) { dg->volume_milli = (UInt32)(v * 1000.0f); dg->volume_sets += 1u; }
		else { gPendingVolSets += 1u; }
		changed[0] = (AudioObjectPropertyAddress){ 'lcsv', kScopeGlobal, 0u };
		changed[1] = (AudioObjectPropertyAddress){ 'lcdv', kScopeGlobal, 0u };
		numChanged = 2u;
	} else if (sub == kSubMuteOut && addr->mSelector == 'bcvl') {
		if (inSz < sizeof(UInt32)) { pthread_mutex_unlock(&gStateLock); return kAudioHardwareBadPropertySizeError; }
		gMuted = (*(const UInt32 *)inData) ? 1u : 0u;
		NuwaAudioDiag *dg = getDiag();
		if (dg) dg->muted = gMuted;
		changed[0] = *addr;
		numChanged = 1u;
	} else if (sub == kSubDataSrcIn && addr->mSelector == 'scci') {
		if (inSz < sizeof(UInt32)) { pthread_mutex_unlock(&gStateLock); return kAudioHardwareBadPropertySizeError; }
		gCodecDataSrc = *(const UInt32 *)inData;
		changed[0] = *addr;
		numChanged = 1u;
	} else if (sub == kSubDev && (addr->mSelector == 'exsm' || addr->mSelector == 'siso' || addr->mSelector == 'drte')) {
		if (inSz < sizeof(UInt32)) { pthread_mutex_unlock(&gStateLock); return kAudioHardwareBadPropertySizeError; }
		UInt32 v = *(const UInt32 *)inData;
		if (addr->mSelector == 'exsm') gDevExsm[idx] = v;
		else if (addr->mSelector == 'siso') gDevSiso[idx] = v;
		else gDevDrte[idx] = v;
		changed[0] = *addr;
		numChanged = 1u;
	} else if ((sub == kSubStreamOut || sub == kSubStreamIn) && (addr->mSelector == 'sfmt' || addr->mSelector == 'pft ')) {
		if (inSz < sizeof(AudioStreamBasicDescription)) { pthread_mutex_unlock(&gStateLock); return kAudioHardwareBadPropertySizeError; }
		const AudioStreamBasicDescription *f = (const AudioStreamBasicDescription *)inData;
		UInt32 wantCh = (sub == kSubStreamOut) ? kDevs[idx].outCh : kDevs[idx].inCh;
		pthread_mutex_unlock(&gStateLock);
		return (f->mSampleRate == NUWA_SAMPLE_RATE && f->mChannelsPerFrame == wantCh)
		           ? kAudioHardwareNoError : kAudioDeviceUnsupportedFormatError;
	} else if (sub == kSubDev && addr->mSelector == 'nsrt') {
		if (inSz < sizeof(Float64)) { pthread_mutex_unlock(&gStateLock); return kAudioHardwareBadPropertySizeError; }
		Float64 sr = *(const Float64 *)inData;
		pthread_mutex_unlock(&gStateLock);
		return (sr == NUWA_SAMPLE_RATE) ? kAudioHardwareNoError : kAudioDeviceUnsupportedFormatError;
	} else if ((sub == kSubStreamOut || sub == kSubStreamIn) && addr->mSelector == 'sact') {
		if (inSz < sizeof(UInt32)) { pthread_mutex_unlock(&gStateLock); return kAudioHardwareBadPropertySizeError; }
		gStreamActive[idx][(sub == kSubStreamIn) ? 1u : 0u] = (*(const UInt32 *)inData) ? 1u : 0u;
		changed[0] = (AudioObjectPropertyAddress){ 'sact', kScopeGlobal, 0u };
		numChanged = 1u;
	} else {
		pthread_mutex_unlock(&gStateLock);
		return kAudioHardwareUnsupportedOperationError;
	}
	pthread_mutex_unlock(&gStateLock);

	if (host && host->PropertiesChanged && numChanged > 0u) {
		host->PropertiesChanged(host, notifyObj, numChanged, changed);
	}
	return kAudioHardwareNoError;
}

static OSStatus drvStartIO(void *d, AudioObjectID id, UInt32 cid) {
	(void)d; (void)cid;
	UInt32 idx = 0u, sub = 0u;
	if (!decodeObj(id, &idx, &sub) || sub != kSubDev) return kAudioHardwareBadObjectError;
	pthread_mutex_lock(&gStateLock);
	OSStatus r = kAudioHardwareNoError;
	if (gDevIoClients[idx] == 0u) {
		if (gHostTicksPerFrame <= 0.0) nuwaInitTimebaseLocked();
		if (idx == kDevIdxSpeaker) {
			if (connectServiceLocked(1) == 0 && gControl) {
				patchHostClockLocked();
				if (callServiceLocked(NuwaAudioStartOutput) == KERN_SUCCESS) {
					const uint64_t host = mach_absolute_time();
					const uint64_t anchor = gControl->out_anchor_host;
					gDevZeroOrigin[idx] = (host > anchor) ? (uint64_t)((Float64)(host - anchor) / gHostTicksPerFrame) : 0u;
					gDevZeroSeed[idx]++;
					NuwaAudioDiag *dg = getDiag();
					if (dg) dg->start_io_calls += 1u;
				} else {
					r = kAudioHardwareNotRunningError;
				}
			} else {
				gDevZeroOrigin[idx] = 0u;
				gDevZeroSeed[idx]++;
			}
		} else if (idx == kDevIdxCodec) {
			if (connectServiceLocked(1) == 0 && gControl) {
				patchHostClockLocked();
				if (callServiceLocked(NuwaAudioStartInput) == KERN_SUCCESS) {
					const uint64_t host = mach_absolute_time();
					const uint64_t anchor = gControl->in_anchor_host;
					gDevZeroOrigin[idx] = (host > anchor) ? (uint64_t)((Float64)(host - anchor) / gHostTicksPerFrame) : 0u;
					gDevZeroSeed[idx]++;
				} else {
					r = kAudioHardwareNotRunningError;
				}
			} else {
				gDevAnchorHost[idx] = mach_absolute_time();
				gDevZeroOrigin[idx] = 0u;
				gDevZeroSeed[idx]++;
			}
		} else {
			if (idx == kDevIdxActuator) {
				(void)connectServiceLocked(1);
				gActStreaming = 0u;
				gActSilentFrames = 0u;
			}
			gDevAnchorHost[idx] = mach_absolute_time();
			gDevZeroOrigin[idx] = 0u;
			gDevZeroSeed[idx]++;
		}
	}
	if (r == kAudioHardwareNoError) gDevIoClients[idx]++;
	pthread_mutex_unlock(&gStateLock);
	return r;
}

static OSStatus drvStopIO(void *d, AudioObjectID id, UInt32 cid) {
	(void)d; (void)cid;
	UInt32 idx = 0u, sub = 0u;
	if (!decodeObj(id, &idx, &sub) || sub != kSubDev) return kAudioHardwareBadObjectError;
	pthread_mutex_lock(&gStateLock);
	if (gDevIoClients[idx] > 0u && --gDevIoClients[idx] == 0u) {
		if (gControl) {
			if (idx == kDevIdxSpeaker) {
				(void)callServiceLocked(NuwaAudioStopOutput);
				NuwaAudioDiag *dg = getDiag();
				if (dg) dg->stop_io_calls += 1u;
			} else if (idx == kDevIdxCodec) {
				(void)callServiceLocked(NuwaAudioStopInput);
			} else if (idx == kDevIdxActuator && gActStreaming) {
				gActStreaming = 0u;
				gActSilentFrames = 0u;
				if (gConnect && pIOConnectCallScalarMethod) {
					const uint64_t args[2] = { 0u, 0u };
					(void)pIOConnectCallScalarMethod(gConnect, NuwaAudioSetHaptic, args, 2u, NULL, NULL);
				}
			}
		}
	}
	pthread_mutex_unlock(&gStateLock);
	return kAudioHardwareNoError;
}

static OSStatus drvGetZts(void *d, AudioObjectID id, UInt32 cid, Float64 *st, UInt64 *ht, UInt64 *seed) {
	(void)d; (void)cid;
	UInt32 idx = 0u, sub = 0u;
	if (!decodeObj(id, &idx, &sub) || sub != kSubDev) return kAudioHardwareBadObjectError;
	const uint64_t now = mach_absolute_time();
	pthread_mutex_lock(&gStateLock);
	const Float64 tpf = (gHostTicksPerFrame > 0.0) ? gHostTicksPerFrame : 400.0;
	uint64_t anchor = gDevAnchorHost[idx];
	if (idx == kDevIdxSpeaker && gControl) anchor = gControl->out_anchor_host;
	else if (idx == kDevIdxCodec && gControl) anchor = gControl->in_anchor_host;
	const uint64_t origin = anchor + (uint64_t)((Float64)gDevZeroOrigin[idx] * tpf);
	const Float64 period = tpf * (Float64)NUWA_AUDIO_RING_FRAMES;
	const uint64_t wraps = (now > origin) ? (uint64_t)((Float64)(now - origin) / period) : 0u;
	if (st)   *st   = (Float64)(gDevZeroOrigin[idx] + wraps * (uint64_t)NUWA_AUDIO_RING_FRAMES);
	if (ht)   *ht   = origin + (uint64_t)((Float64)wraps * period);
	if (seed) *seed = gDevZeroSeed[idx];
	pthread_mutex_unlock(&gStateLock);
	return kAudioHardwareNoError;
}

static OSStatus drvWillDo(void *d, AudioObjectID id, UInt32 cid, UInt32 op, Boolean *will, Boolean *inPlace) {
	(void)d; (void)id; (void)cid;
	if (will) *will = (op == 'rite' || op == 'read') ? 1 : 0;
	if (inPlace) *inPlace = 1;
	return kAudioHardwareNoError;
}
static OSStatus drvBeginIO(void *d, AudioObjectID id, UInt32 cid, UInt32 op, UInt32 nf, const AudioServerPlugInIOCycleInfo *ci) {
	(void)d; (void)id; (void)cid; (void)op; (void)nf; (void)ci; return kAudioHardwareNoError;
}

static inline int16_t toS16(Float32 v) {
	v *= 32767.0f;
	return (int16_t)(v > 32767.0f ? 32767 : (v < -32768.0f ? -32768 : v));
}

static OSStatus drvDoIO(void *d, AudioObjectID id, AudioObjectID sid, UInt32 cid, UInt32 op, UInt32 nf,
                        const AudioServerPlugInIOCycleInfo *ci, void *m, void *s) {
	(void)d; (void)id; (void)cid; (void)s;
	if (!m || !ci) return kAudioHardwareNoError;
	UInt32 idx = 0u, sub = 0u;
	if (!decodeObj(sid, &idx, &sub)) return kAudioHardwareNoError;

	if (op == 'rite' && sub == kSubStreamOut) {
		if (idx == kDevIdxActuator) {
			/* Ported from pubglite55/UniXNU-nuwa hal/ShengAudioPlugIn.c:930-964 (BSD-2-Clause-Patent). */
			NuwaAudioDiag *dg = getDiag();
			if (dg) dg->act_writes += 1u;
			const Float32 *src = (const Float32 *)m;
			Float32 peak = 0.0f;
			for (UInt32 i = 0; i < nf; ++i) {
				const Float32 v = fabsf(src[i]);
				if (v > peak && v <= 1e6f) peak = v;
			}
			if (peak > 0.015f) {
				if (dg) dg->act_signals += 1u;
				gActSilentFrames = 0u;
				gActStreaming = 1u;
				const Float32 norm = sqrtf(fminf(peak, 1.0f));
				uint64_t amp = 36u + (uint64_t)(norm * 91.0f + 0.5f);
				if (amp > 0x7fu) amp = 0x7fu;
				uint64_t dur_ms = ((uint64_t)nf * 1000ULL + NUWA_AUDIO_RATE - 1ULL) / NUWA_AUDIO_RATE + 4ULL;
				if (dur_ms < 8u) dur_ms = 8u;
				if (gConnect && pIOConnectCallScalarMethod) {
					const uint64_t args[2] = { amp, dur_ms };
					(void)pIOConnectCallScalarMethod(gConnect, NuwaAudioSetHaptic, args, 2u, NULL, NULL);
				}
			} else if (gActStreaming) {
				gActSilentFrames += nf;
				if (gActSilentFrames >= 192u) {
					gActStreaming = 0u;
					gActSilentFrames = 0u;
					if (gConnect && pIOConnectCallScalarMethod) {
						const uint64_t args[2] = { 0u, 0u };
						(void)pIOConnectCallScalarMethod(gConnect, NuwaAudioSetHaptic, args, 2u, NULL, NULL);
					}
				}
			}
			return kAudioHardwareNoError;
		}
		if (idx != kDevIdxSpeaker || !gControl || !gOutRing) return kAudioHardwareNoError;
		NuwaAudioDiag *dg = getDiag();
		const Float32 *src = (const Float32 *)m;
		uint64_t t = (uint64_t)ci->mOutputTime.mSampleTime;
		const Float32 g = nuwaGain();
		Float32 peak = 0.0f;
		for (UInt32 i = 0; i < nf; ++i, ++t) {
			const Float32 *f = src + (size_t)kOutCh * i;
			Float32 l = f[0], r = f[1];
			Float32 al = fabsf(l), ar = fabsf(r);
			if (al > peak) peak = al;
			if (ar > peak) peak = ar;
			int16_t *dst = gOutRing + 2u * (t & (NUWA_AUDIO_RING_FRAMES - 1u));
			dst[0] = toS16(dst[0] / 32767.0f + l * g);
			dst[1] = toS16(dst[1] / 32767.0f + r * g);
		}
		if (t > gControl->out_written) gControl->out_written = t;
		gControl->out_written_host = mach_absolute_time();
		if (dg) {
			dg->writes += 1u;
			dg->frames_total += nf;
			const UInt32 p = (UInt32)(fminf(peak, 1.0f) * 32767.0f);
			if (p > dg->mix_peak) dg->mix_peak = p;
		}
	} else if (op == 'read' && sub == kSubStreamIn) {
		Float32 *dst = (Float32 *)m;
		const UInt32 ch = kDevs[idx].inCh;
		if (idx == kDevIdxCodec && gControl && gInRing) {
			NuwaAudioDiag *dg = getDiag();
			if (dg) dg->in_reads += 1u;
			uint64_t t = (uint64_t)ci->mInputTime.mSampleTime;
			const uint64_t written = gControl->in_written;
			if (dg && t + nf > written) dg->in_misses += 1u;
			for (UInt32 i = 0; i < nf; ++i, ++t) {
				dst[i] = (t < written) ? (gInRing[t & (NUWA_AUDIO_RING_FRAMES - 1u)] / 32768.0f) : 0.0f;
			}
		} else {
			memset(dst, 0, (size_t)nf * ch * sizeof(Float32));
		}
	}
	return kAudioHardwareNoError;
}

static OSStatus drvEndIO(void *d, AudioObjectID id, UInt32 cid, UInt32 op, UInt32 nf, const AudioServerPlugInIOCycleInfo *ci) {
	(void)d; (void)id; (void)cid; (void)op; (void)nf; (void)ci; return kAudioHardwareNoError;
}

__attribute__((visibility("default")))
void *NuwaAudioPlugInCreate(CFAllocatorRef alloc, CFUUIDRef requestedTypeUUID) {
	(void)alloc; (void)requestedTypeUUID;
	gDriverVtbl._reserved = NULL;
	gDriverVtbl.QueryInterface = drvQueryInterface;
	gDriverVtbl.AddRef = drvAddRef;
	gDriverVtbl.Release = drvRelease;
	gDriverVtbl.Initialize = drvInitialize;
	gDriverVtbl.CreateDevice = drvCreateDevice;
	gDriverVtbl.DestroyDevice = drvDestroyDevice;
	gDriverVtbl.AddDeviceClient = drvAddClient;
	gDriverVtbl.RemoveDeviceClient = drvRemoveClient;
	gDriverVtbl.PerformDeviceConfigurationChange = drvPerformCfg;
	gDriverVtbl.AbortDeviceConfigurationChange = drvAbortCfg;
	gDriverVtbl.HasProperty = drvHasProperty;
	gDriverVtbl.IsPropertySettable = drvIsSettable;
	gDriverVtbl.GetPropertyDataSize = drvGetSize;
	gDriverVtbl.GetPropertyData = drvGetData;
	gDriverVtbl.SetPropertyData = drvSetData;
	gDriverVtbl.StartIO = drvStartIO;
	gDriverVtbl.StopIO = drvStopIO;
	gDriverVtbl.GetZeroTimeStamp = drvGetZts;
	gDriverVtbl.WillDoIOOperation = drvWillDo;
	gDriverVtbl.BeginIOOperation = drvBeginIO;
	gDriverVtbl.DoIOOperation = drvDoIO;
	gDriverVtbl.EndIOOperation = drvEndIO;
	return &gDriverPtr;
}

// ---- VirtualAudio.plugin non-PAC arm64 dyld rebind (port of ShengAudioPlugIn.c:538-595,748-756) ----
// Disables VirtualAudio's "siri_ducking_for_speaker" gate (which rejects speaker routes without FDR
// Thiele-Small calibration) and logs any failing AudioObject* call or C++ throw offset into NuwaAudioDiag.
struct nuwa_mh64 { uint32_t magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved; };
struct nuwa_lc   { uint32_t cmd, cmdsize; };
struct nuwa_seg64 {
	uint32_t cmd, cmdsize; char segname[16];
	uint64_t vmaddr, vmsize, fileoff, filesize;
	uint32_t maxprot, initprot, nsects, flags;
};
struct nuwa_sect64 {
	char sectname[16], segname[16];
	uint64_t addr, size;
	uint32_t offset, align, reloff, nreloc, flags, reserved1, reserved2, reserved3;
};
struct nuwa_symtab  { uint32_t cmd, cmdsize, symoff, nsyms, stroff, strsize; };
struct nuwa_dysym   { uint32_t cmd, cmdsize, r[12], indirectsymoff, nindirectsyms, r2[4]; };
struct nuwa_nlist64 { uint32_t n_strx; uint8_t n_type, n_sect; uint16_t n_desc; uint64_t n_value; };

static int (*gRealFeature)(const char *, const char *);
static OSStatus (*gRealGet)(AudioObjectID, const AudioObjectPropertyAddress *, UInt32, const void *, UInt32 *, void *);
static OSStatus (*gRealGetSize)(AudioObjectID, const AudioObjectPropertyAddress *, UInt32, const void *, UInt32 *);
static Boolean (*gRealHas)(AudioObjectID, const AudioObjectPropertyAddress *);
static void *(*gRealFopen)(const char *, const char *);
static uint32_t (*gRealIorPath)(mach_port_t, const char *);
static uintptr_t gVaBase;

static void recordVaPath(char tag, const char *path) {
	NuwaAudioDiag *dg = getDiag();
	if (!dg || !path || !path[0]) return;
	size_t plen = 0;
	while (path[plen]) plen++;
	const char *tail = (plen > 38u) ? (path + plen - 38u) : path;
	size_t tlen = plen > 38u ? 38u : plen;
	UInt32 cur = dg->va_path_len;
	if (cur >= sizeof(dg->va_path) - 4u) return;
	if (cur > 0u) dg->va_path[cur++] = ';';
	if (cur + 2u + tlen >= sizeof(dg->va_path)) return;
	dg->va_path[cur++] = tag;
	dg->va_path[cur++] = ':';
	memcpy(dg->va_path + cur, tail, tlen);
	cur += (UInt32)tlen;
	dg->va_path[cur] = '\0';
	dg->va_path_len = cur;
}

static void recordVaDiag(UInt32 sel, UInt32 wh) {
	NuwaAudioDiag *dg = getDiag();
	if (!dg) return;
	UInt32 n = dg->count;
	for (UInt32 i = 0; i < n && i < NUWA_AUDIO_DIAG_SLOTS; ++i) {
		if (dg->selector[i] == sel && dg->where[i] == wh) return;
	}
	if (n < NUWA_AUDIO_DIAG_SLOTS) {
		dg->selector[n] = sel;
		dg->where[n] = wh;
		dg->count = n + 1u;
	}
}

static int hookFeature(const char *domain, const char *feature) {
	if (domain && feature && strcmp(domain, "VirtualAudio") == 0 &&
	    strcmp(feature, "siri_ducking_for_speaker") == 0) {
		return 0;
	}
	return gRealFeature ? gRealFeature(domain, feature) : 0;
}

static OSStatus hookGet(AudioObjectID o, const AudioObjectPropertyAddress *a, UInt32 qs, const void *q, UInt32 *sz, void *data) {
	OSStatus r = gRealGet ? gRealGet(o, a, qs, q, sz, data) : kAudioHardwareUnknownPropertyError;
	if (a && a->mSelector == 'vcsp' && r == 0 && data && sz && *sz >= sizeof(UInt32)) {
		recordVaPath('V', (*(const UInt32 *)data) ? "1" : "0");
	}
	if (r && o && a &&
	    a->mSelector != 'saft' && a->mSelector != 'dac3' && a->mSelector != 'mtb+' && a->mSelector != 'mtc+') {
		recordVaDiag(a->mSelector, (0x80u << 24) | ((o & 0xFFu) << 16) | (a->mScope >> 24));
	}
	return r;
}

static OSStatus hookGetSize(AudioObjectID o, const AudioObjectPropertyAddress *a, UInt32 qs, const void *q, UInt32 *sz) {
	OSStatus r = gRealGetSize ? gRealGetSize(o, a, qs, q, sz) : kAudioHardwareUnknownPropertyError;
	if (r && o && a &&
	    a->mSelector != 'saft' && a->mSelector != 'dac3' && a->mSelector != 'mtb+' && a->mSelector != 'mtc+') {
		recordVaDiag(a->mSelector, (0x60u << 24) | ((o & 0xFFu) << 16) | (a->mScope >> 24));
	}
	return r;
}

static Boolean hookHas(AudioObjectID o, const AudioObjectPropertyAddress *a) {
	return gRealHas ? gRealHas(o, a) : 0;
}

static void *hookFopen(const char *path, const char *mode) {
	void *f = gRealFopen ? gRealFopen(path, mode) : NULL;
	if (!f && path) recordVaPath('F', path);
	return f;
}

static uint32_t hookIorPath(mach_port_t port, const char *path) {
	uint32_t e = gRealIorPath ? gRealIorPath(port, path) : 0u;
	if (!e && path) recordVaPath('R', path);
	return e;
}

static void rebindVa(const struct nuwa_mh64 *h, intptr_t slide) {
	const struct nuwa_lc *lc = (const struct nuwa_lc *)(h + 1);
	const struct nuwa_seg64 *linkedit = NULL;
	const struct nuwa_symtab *symtab = NULL;
	const struct nuwa_dysym *dysym = NULL;
	for (uint32_t i = 0; i < h->ncmds; ++i, lc = (const struct nuwa_lc *)((const uint8_t *)lc + lc->cmdsize)) {
		if (lc->cmd == 0x19u && strcmp(((const struct nuwa_seg64 *)lc)->segname, "__LINKEDIT") == 0) linkedit = (const struct nuwa_seg64 *)lc;
		else if (lc->cmd == 0x2u) symtab = (const struct nuwa_symtab *)lc;
		else if (lc->cmd == 0xBu) dysym = (const struct nuwa_dysym *)lc;
	}
	if (!linkedit || !symtab || !dysym) return;
	const uintptr_t base = (uintptr_t)slide + (uintptr_t)linkedit->vmaddr - (uintptr_t)linkedit->fileoff;
	const struct nuwa_nlist64 *syms = (const struct nuwa_nlist64 *)(base + symtab->symoff);
	const char *strs = (const char *)(base + symtab->stroff);
	const uint32_t *indirect = (const uint32_t *)(base + dysym->indirectsymoff);
	static const char *const names[6] = {
		"__os_feature_enabled_impl", "_AudioObjectGetPropertyData", "_AudioObjectGetPropertyDataSize",
		"_AudioObjectHasProperty", "_fopen", "_IORegistryEntryFromPath"
	};
	void *const hooks[6] = {
		(void *)hookFeature, (void *)hookGet, (void *)hookGetSize,
		(void *)hookHas, (void *)hookFopen, (void *)hookIorPath
	};
	void **const reals[6] = {
		(void **)&gRealFeature, (void **)&gRealGet, (void **)&gRealGetSize,
		(void **)&gRealHas, (void **)&gRealFopen, (void **)&gRealIorPath
	};
	const size_t pgsz = (size_t)getpagesize();
	lc = (const struct nuwa_lc *)(h + 1);
	for (uint32_t i = 0; i < h->ncmds; ++i, lc = (const struct nuwa_lc *)((const uint8_t *)lc + lc->cmdsize)) {
		if (lc->cmd != 0x19u) continue;
		const struct nuwa_seg64 *seg = (const struct nuwa_seg64 *)lc;
		const struct nuwa_sect64 *sect = (const struct nuwa_sect64 *)(seg + 1);
		for (uint32_t s = 0; s < seg->nsects; ++s, ++sect) {
			const uint32_t stype = sect->flags & 0xFFu;
			if (stype != 0x6u && stype != 0x7u) continue; // S_NON_LAZY / S_LAZY_SYMBOL_POINTERS
			void **slots = (void **)((uintptr_t)slide + (uintptr_t)sect->addr);
			for (uint64_t k = 0; k < sect->size / sizeof(void *); ++k) {
				const uint32_t idx = indirect[sect->reserved1 + k];
				if (idx & 0xC0000000u) continue;
				const char *name = strs + syms[idx].n_strx;
				for (unsigned n = 0; n < 6u; ++n) {
					if (strcmp(name, names[n]) != 0 || slots[k] == hooks[n]) continue;
					const uintptr_t page = (uintptr_t)&slots[k] & ~(pgsz - 1u);
					if (mprotect((void *)page, pgsz, 3) != 0 &&
					    vm_protect(mach_task_self(), page, pgsz, 0, 0x13) != KERN_SUCCESS) {
						continue;
					}
					if (!*reals[n]) *reals[n] = slots[k];
					slots[k] = hooks[n];
				}
			}
		}
	}
}

static void nuwaImageAdded(const struct mach_header *h, intptr_t slide) {
	const struct nuwa_mh64 *mh = (const struct nuwa_mh64 *)h;
	Dl_info info;
	if (!mh || mh->magic != 0xFEEDFACFu || !dladdr(h, &info) || !info.dli_fname ||
	    !strstr(info.dli_fname, "VirtualAudio.plugin/")) {
		return;
	}
	gVaBase = (uintptr_t)h;
	rebindVa(mh, slide);
}

__attribute__((constructor))
static void nuwaWatchVirtualAudio(void) {
	_dyld_register_func_for_add_image(nuwaImageAdded);
}
