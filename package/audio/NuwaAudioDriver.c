// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal iOS AudioServerPlugIn (NuwaAudio.driver) for nuwa (SM8550).
// Exposes a single stereo 48kHz output device ('thun' transport) with Volume + Mute controls
// so mediaserverd / SpringBoard Volume HUD and Control Center volume slider operate cleanly.
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <pthread.h>
#include <mach/mach_time.h>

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
	Float64 mMinimum;
	Float64 mMaximum;
} AudioValueRange;

typedef struct {
	AudioStreamBasicDescription mFormat;
	AudioValueRange             mSampleRateRange;
} AudioStreamRangedDescription;

typedef struct {
	UInt32  mChannelLabel;
	UInt32  mChannelFlags;
	Float32 mCoordinates[3];
} AudioChannelDescription;

typedef struct {
	UInt32                  mChannelLayoutTag;
	UInt32                  mChannelBitmap;
	UInt32                  mNumberChannelDescriptions;
	AudioChannelDescription mChannelDescriptions[1];
} AudioChannelLayout;

typedef struct {
	UInt32      mClientID;
	int32_t     mProcessID;
	Boolean     mIsNativeEndian;
	CFStringRef mBundleID;
} AudioServerPlugInClientInfo;

typedef struct {
	UInt32  mFlags;
	UInt32  mNumberFrames;
	Float64 mSampleTime;
	UInt64  mHostTime;
	UInt64  mRateScalar;
} AudioServerPlugInIOCycleInfo;

extern CFStringRef CFStringCreateWithCString(CFAllocatorRef alloc, const char *cStr, UInt32 encoding);
extern CFUUIDRef CFUUIDGetConstantUUIDWithBytes(CFAllocatorRef alloc,
    uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3, uint8_t b4, uint8_t b5, uint8_t b6, uint8_t b7,
    uint8_t b8, uint8_t b9, uint8_t b10, uint8_t b11, uint8_t b12, uint8_t b13, uint8_t b14, uint8_t b15);
extern Boolean CFEqual(CFTypeRef cf1, CFTypeRef cf2);
extern void CFRelease(CFTypeRef cf);

#define kCFStringEncodingUTF8 0x08000100u
#define kAudioHardwareNoError 0
#define kAudioHardwareUnknownPropertyError 'who?'
#define kAudioHardwareBadPropertySizeError '!siz'
#define kAudioHardwareBadObjectError       '!obj'
#define kAudioHardwareUnsupportedOperationError 'unop'

// Object IDs
enum {
	kObjPlugIn = 1,
	kObjDevice = 2,
	kObjStreamOut = 3,
	kObjVolumeOut = 4,
	kObjMuteOut = 5,
};

// FourCCs
#define kScopeGlobal 'glob'
#define kScopeOutput 'outp'
#define kScopeInput  'inpt'

#define kClassObject        'aobj'
#define kClassPlugIn        'aplg'
#define kClassDevice        'adev'
#define kClassStream        'astr'
#define kClassControl       'actl'
#define kClassLevelControl  'levl'
#define kClassVolumeControl 'vlme'
#define kClassBoolControl   'togl'
#define kClassMuteControl   'mute'

#define NUWA_SAMPLE_RATE    48000.0
#define NUWA_RING_FRAMES    1024u
#define NUWA_VOL_MIN_DB     (-64.0f)
#define NUWA_VOL_MAX_DB     (0.0f)

static pthread_mutex_t gStateLock = PTHREAD_MUTEX_INITIALIZER;
static Float32  gVolumeScalar = 0.75f;
static UInt32   gMuted = 0u;
static UInt32   gStreamActive = 1u;
static UInt32   gIoClients = 0u;
static UInt64   gZeroTimeHost = 0u;
static UInt64   gTimestampSeed = 1u;
static Float64  gHostTicksPerFrame = 0.0;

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

static Float32 nuwaScalarToDb(Float32 scalar) {
	if (scalar < 0.0f) scalar = 0.0f;
	if (scalar > 1.0f) scalar = 1.0f;
	return NUWA_VOL_MIN_DB + scalar * (NUWA_VOL_MAX_DB - NUWA_VOL_MIN_DB);
}

static Float32 nuwaDbToScalar(Float32 db) {
	if (db <= NUWA_VOL_MIN_DB) return 0.0f;
	if (db >= NUWA_VOL_MAX_DB) return 1.0f;
	return (db - NUWA_VOL_MIN_DB) / (NUWA_VOL_MAX_DB - NUWA_VOL_MIN_DB);
}

static void nuwaInitTimebaseLocked(void) {
	mach_timebase_info_data_t tb = { 1u, 1u };
	(void)mach_timebase_info(&tb);
	if (tb.numer == 0u || tb.denom == 0u) {
		tb.numer = 1u;
		tb.denom = 1u;
	}
	Float64 ticksPerSec = 1000000000.0 * ((Float64)tb.denom / (Float64)tb.numer);
	gHostTicksPerFrame = ticksPerSec / NUWA_SAMPLE_RATE;
}

static HRESULT drvQueryInterface(void *inDriver, CFUUIDBytes inUUID, LPVOID *outInterface) {
	(void)inDriver;
	if (!outInterface) return (HRESULT)0x80000005u; // Apple CFPlugInCOM E_POINTER
	*outInterface = NULL;
	static const CFUUIDBytes kIUnknownUUID = {
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46
	};
	static const CFUUIDBytes kDriverV1UUID = {
		0xEE, 0xA5, 0x77, 0x3D, 0xCC, 0x43, 0x49, 0xF1,
		0x8E, 0x00, 0x8F, 0x96, 0xE7, 0xD2, 0x3B, 0x17
	};
	if (memcmp(&inUUID, &kIUnknownUUID, sizeof(CFUUIDBytes)) == 0 ||
	    memcmp(&inUUID, &kDriverV1UUID, sizeof(CFUUIDBytes)) == 0) {
		*outInterface = &gDriverPtr;
		return 0; // S_OK
	}
	return (HRESULT)0x80000004u; // Apple CFPlugInCOM E_NOINTERFACE
}
static ULONG drvAddRef(void *inDriver) { (void)inDriver; return 1; }
static ULONG drvRelease(void *inDriver) { (void)inDriver; return 1; }
static OSStatus drvInitialize(void *inDriver, void *inHost) {
	(void)inDriver;
	pthread_mutex_lock(&gStateLock);
	gHost = (const AudioServerPlugInHostInterface *)inHost;
	nuwaInitTimebaseLocked();
	pthread_mutex_unlock(&gStateLock);
	return kAudioHardwareNoError;
}
static OSStatus drvCreateDevice(void *d, CFTypeRef desc, const AudioServerPlugInClientInfo *c, AudioObjectID *o) { (void)d;(void)desc;(void)c;(void)o; return kAudioHardwareUnsupportedOperationError; }
static OSStatus drvDestroyDevice(void *d, AudioObjectID id) { (void)d;(void)id; return kAudioHardwareUnsupportedOperationError; }
static OSStatus drvAddClient(void *d, AudioObjectID id, const AudioServerPlugInClientInfo *c) { (void)d;(void)id;(void)c; return kAudioHardwareNoError; }
static OSStatus drvRemoveClient(void *d, AudioObjectID id, const AudioServerPlugInClientInfo *c) { (void)d;(void)id;(void)c; return kAudioHardwareNoError; }
static OSStatus drvPerformCfg(void *d, AudioObjectID id, UInt64 a, void *i) { (void)d;(void)id;(void)a;(void)i; return kAudioHardwareNoError; }
static OSStatus drvAbortCfg(void *d, AudioObjectID id, UInt64 a, void *i) { (void)d;(void)id;(void)a;(void)i; return kAudioHardwareNoError; }

static AudioStreamBasicDescription makeAsbd(void) {
	AudioStreamBasicDescription f;
	memset(&f, 0, sizeof(f));
	f.mSampleRate = NUWA_SAMPLE_RATE;
	f.mFormatID = 'lpcm';
	f.mFormatFlags = 0x09u; // Float | Packed
	f.mBytesPerPacket = 8;
	f.mFramesPerPacket = 1;
	f.mBytesPerFrame = 8;
	f.mChannelsPerFrame = 2;
	f.mBitsPerChannel = 32;
	return f;
}

static Boolean drvHasProperty(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr) {
	(void)d; (void)pid;
	if (!addr) return 0;
	const UInt32 s = addr->mSelector;
	if (oid == kObjPlugIn) {
		switch (s) {
		case 'bcls':
		case 'clas':
		case 'stdv':
		case 'lmak':
		case 'ownd':
		case 'dev#':
		case 'rsrc':
		case 'box#':
		case 'clk#':
		case 'uidd':
		case 'cust':
			return 1;
		default:
			return 0;
		}
	}
	if (oid == kObjDevice) {
		switch (s) {
		case 'bcls':
		case 'clas':
		case 'stdv':
		case 'lnam':
		case 'lmak':
		case 'ownd':
		case 'ctrl':
		case 'cust':
		case 'uid ':
		case 'muid':
		case 'tran':
		case 'livn':
		case 'hidn':
		case 'stm#':
		case 'nsrt':
		case 'nsr#':
		case 'ring':
		case 'goin':
		case 'akin':
		case 'clkd':
		case 'clka':
		case 'cstb':
		case 'accs':
		case 'auto':
			return 1;
		case 'dflt':
		case 'sflt':
		case 'ltnc':
		case 'saft':
		case 'dch2':
		case 'srnd':
			return (addr->mScope != kScopeInput) ? 1 : 0;
		default:
			return 0;
		}
	}
	if (oid == kObjStreamOut) {
		switch (s) {
		case 'bcls':
		case 'clas':
		case 'stdv':
		case 'sdir':
		case 'term':
		case 'schn':
		case 'ltnc':
		case 'sfmt':
		case 'sfma':
		case 'pft ':
		case 'pfta':
		case 'sact':
			return 1;
		default:
			return 0;
		}
	}
	if (oid == kObjVolumeOut) {
		switch (s) {
		case 'bcls':
		case 'clas':
		case 'stdv':
		case 'cscp':
		case 'celm':
		case 'lcsv':
		case 'lcdv':
		case 'lcdr':
		case 'lcsd':
		case 'lcds':
			return 1;
		default:
			return 0;
		}
	}
	if (oid == kObjMuteOut) {
		switch (s) {
		case 'bcls':
		case 'clas':
		case 'stdv':
		case 'cscp':
		case 'celm':
		case 'bcvl':
			return 1;
		default:
			return 0;
		}
	}
	return 0;
}

static OSStatus drvIsSettable(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr, Boolean *out) {
	if (!addr || !out) return kAudioHardwareBadPropertySizeError;
	if (!drvHasProperty(d, oid, pid, addr)) return kAudioHardwareUnknownPropertyError;
	*out = 0;
	if (oid == kObjVolumeOut && (addr->mSelector == 'lcsv' || addr->mSelector == 'lcdv')) *out = 1;
	if (oid == kObjMuteOut && addr->mSelector == 'bcvl') *out = 1;
	if (oid == kObjStreamOut && addr->mSelector == 'sact') *out = 1;
	return kAudioHardwareNoError;
}

static OSStatus drvGetSize(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr,
                           UInt32 qsz, const void *q, UInt32 *outSz) {
	(void)qsz; (void)q;
	if (!addr || !outSz) return kAudioHardwareBadPropertySizeError;
	if (!drvHasProperty(d, oid, pid, addr)) return kAudioHardwareUnknownPropertyError;
	const UInt32 s = addr->mSelector;
	if (s == 'lnam' || s == 'lmak' || s == 'uid ' || s == 'muid' || s == 'rsrc') {
		*outSz = sizeof(CFStringRef);
		return kAudioHardwareNoError;
	}
	if (s == 'nsrt') {
		*outSz = sizeof(Float64);
		return kAudioHardwareNoError;
	}
	if (s == 'nsr#' || s == 'lcdr') {
		*outSz = sizeof(AudioValueRange);
		return kAudioHardwareNoError;
	}
	if (s == 'sfmt' || s == 'pft ') {
		*outSz = sizeof(AudioStreamBasicDescription);
		return kAudioHardwareNoError;
	}
	if (s == 'sfma' || s == 'pfta') {
		*outSz = sizeof(AudioStreamRangedDescription);
		return kAudioHardwareNoError;
	}
	if (oid == kObjPlugIn && (s == 'box#' || s == 'clk#' || s == 'cust')) {
		*outSz = 0u;
		return kAudioHardwareNoError;
	}
	if (oid == kObjPlugIn && (s == 'dev#' || s == 'ownd' || s == 'uidd')) {
		*outSz = sizeof(AudioObjectID);
		return kAudioHardwareNoError;
	}
	if (oid == kObjDevice && s == 'cust') {
		*outSz = 0u;
		return kAudioHardwareNoError;
	}
	if (oid == kObjDevice && s == 'akin') {
		*outSz = sizeof(AudioObjectID);
		return kAudioHardwareNoError;
	}
	if (oid == kObjDevice && s == 'srnd') {
		*outSz = (UInt32)offsetof(AudioChannelLayout, mChannelDescriptions);
		return kAudioHardwareNoError;
	}
	if (oid == kObjDevice && s == 'ownd') {
		*outSz = (addr->mScope == kScopeInput) ? 0u : (3u * sizeof(AudioObjectID));
		return kAudioHardwareNoError;
	}
	if (oid == kObjDevice && s == 'stm#') {
		*outSz = (addr->mScope == kScopeInput) ? 0u : sizeof(AudioObjectID);
		return kAudioHardwareNoError;
	}
	if (oid == kObjDevice && s == 'dch2') {
		*outSz = 2u * sizeof(UInt32);
		return kAudioHardwareNoError;
	}
	if (oid == kObjDevice && s == 'ctrl') {
		*outSz = (addr->mScope == kScopeInput) ? 0u : (2u * sizeof(AudioObjectID));
		return kAudioHardwareNoError;
	}
	*outSz = sizeof(UInt32);
	return kAudioHardwareNoError;
}

static OSStatus drvGetData(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr,
                           UInt32 qsz, const void *q, UInt32 inSz, UInt32 *outSz, void *out) {
	if (!addr || !outSz || (inSz > 0u && !out)) return kAudioHardwareBadPropertySizeError;
	if (!drvHasProperty(d, oid, pid, addr)) return kAudioHardwareUnknownPropertyError;
	const UInt32 s = addr->mSelector;

	if (s == 'bcls') {
		if (inSz < sizeof(AudioClassID)) return kAudioHardwareBadPropertySizeError;
		UInt32 v = (oid == kObjPlugIn) ? kClassObject : (oid == kObjDevice) ? kClassObject :
		           (oid == kObjStreamOut) ? kClassObject : (oid == kObjVolumeOut) ? kClassLevelControl : kClassBoolControl;
		*(AudioClassID *)out = v;
		*outSz = sizeof(AudioClassID);
		return kAudioHardwareNoError;
	}
	if (s == 'clas') {
		if (inSz < sizeof(AudioClassID)) return kAudioHardwareBadPropertySizeError;
		UInt32 v = (oid == kObjPlugIn) ? kClassPlugIn : (oid == kObjDevice) ? kClassDevice :
		           (oid == kObjStreamOut) ? kClassStream : (oid == kObjVolumeOut) ? kClassVolumeControl : kClassMuteControl;
		*(AudioClassID *)out = v;
		*outSz = sizeof(AudioClassID);
		return kAudioHardwareNoError;
	}
	if (s == 'stdv') {
		if (inSz < sizeof(AudioObjectID)) return kAudioHardwareBadPropertySizeError;
		*(AudioObjectID *)out = (oid == kObjPlugIn) ? 0u : (oid == kObjDevice) ? kObjPlugIn : kObjDevice;
		*outSz = sizeof(AudioObjectID);
		return kAudioHardwareNoError;
	}

	if (oid == kObjPlugIn) {
		if (s == 'box#' || s == 'clk#' || s == 'cust') {
			*outSz = 0u;
			return kAudioHardwareNoError;
		}
		if (s == 'lmak') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, "UniXNU", kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		if (s == 'dev#' || s == 'ownd') {
			UInt32 n = inSz / sizeof(AudioObjectID);
			if (n > 1u) n = 1u;
			if (n > 0u) *(AudioObjectID *)out = kObjDevice;
			*outSz = n * sizeof(AudioObjectID);
			return kAudioHardwareNoError;
		}
		if (s == 'uidd') {
			if (inSz < sizeof(AudioObjectID)) return kAudioHardwareBadPropertySizeError;
			AudioObjectID dev = 0u;
			if (qsz == sizeof(CFStringRef) && q) {
				CFStringRef qs = *(const CFStringRef *)q;
				CFStringRef expected = CFStringCreateWithCString(NULL, "NuwaAudioDevice_UID", kCFStringEncodingUTF8);
				if (qs && expected && CFEqual(qs, expected)) {
					dev = kObjDevice;
				}
				if (expected) CFRelease(expected);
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
	}

	if (oid == kObjDevice) {
		if (s == 'cust') {
			*outSz = 0u;
			return kAudioHardwareNoError;
		}
		if (s == 'lnam') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, "Nuwa Speaker", kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		if (s == 'lmak') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, "UniXNU", kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		if (s == 'akin') {
			if (inSz < sizeof(AudioObjectID)) return kAudioHardwareBadPropertySizeError;
			*(AudioObjectID *)out = kObjDevice;
			*outSz = sizeof(AudioObjectID);
			return kAudioHardwareNoError;
		}
		if (s == 'uid ') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, "NuwaAudioDevice_UID", kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		if (s == 'muid') {
			if (inSz < sizeof(CFStringRef)) return kAudioHardwareBadPropertySizeError;
			*(CFStringRef *)out = CFStringCreateWithCString(NULL, "NuwaAudioDevice_ModelUID", kCFStringEncodingUTF8);
			*outSz = sizeof(CFStringRef);
			return kAudioHardwareNoError;
		}
		if (s == 'tran') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 'thun';
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'clka') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 'rawc';
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'livn' || s == 'cstb' || s == 'accs' || s == 'auto') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 1u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'dflt' || s == 'sflt') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = (addr->mScope == kScopeInput) ? 0u : 1u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'hidn' || s == 'ltnc' || s == 'saft' || s == 'clkd') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 0u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'goin') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			pthread_mutex_lock(&gStateLock);
			*(UInt32 *)out = (gIoClients > 0u) ? 1u : 0u;
			pthread_mutex_unlock(&gStateLock);
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'srnd') {
			const UInt32 sz = (UInt32)offsetof(AudioChannelLayout, mChannelDescriptions);
			if (inSz < sz) return kAudioHardwareBadPropertySizeError;
			AudioChannelLayout *cl = (AudioChannelLayout *)out;
			cl->mChannelLayoutTag = (101u << 16) | 2u;
			cl->mChannelBitmap = 0u;
			cl->mNumberChannelDescriptions = 0u;
			*outSz = sz;
			return kAudioHardwareNoError;
		}
		if (s == 'dch2') {
			if (inSz < 2u * sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			UInt32 *ch = (UInt32 *)out;
			ch[0] = 1u;
			ch[1] = 2u;
			*outSz = 2u * sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'ring') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = NUWA_RING_FRAMES;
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
		if (s == 'stm#') {
			if (addr->mScope == kScopeInput) {
				*outSz = 0u;
				return kAudioHardwareNoError;
			}
			if (inSz < sizeof(AudioObjectID)) return kAudioHardwareBadPropertySizeError;
			*(AudioObjectID *)out = kObjStreamOut;
			*outSz = sizeof(AudioObjectID);
			return kAudioHardwareNoError;
		}
		if (s == 'ctrl') {
			if (addr->mScope == kScopeInput) {
				*outSz = 0u;
				return kAudioHardwareNoError;
			}
			const AudioObjectID ctrls[2] = { kObjVolumeOut, kObjMuteOut };
			UInt32 n = inSz / sizeof(AudioObjectID);
			if (n > 2u) n = 2u;
			if (n > 0u) memcpy(out, ctrls, n * sizeof(AudioObjectID));
			*outSz = n * sizeof(AudioObjectID);
			return kAudioHardwareNoError;
		}
		if (s == 'ownd') {
			if (addr->mScope == kScopeInput) {
				*outSz = 0u;
				return kAudioHardwareNoError;
			}
			const AudioObjectID objs[3] = { kObjStreamOut, kObjVolumeOut, kObjMuteOut };
			UInt32 n = inSz / sizeof(AudioObjectID);
			if (n > 3u) n = 3u;
			if (n > 0u) memcpy(out, objs, n * sizeof(AudioObjectID));
			*outSz = n * sizeof(AudioObjectID);
			return kAudioHardwareNoError;
		}
	}

	if (oid == kObjStreamOut) {
		if (s == 'sdir' || s == 'ltnc') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 0u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'schn') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 1u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'sact') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			pthread_mutex_lock(&gStateLock);
			*(UInt32 *)out = gStreamActive ? 1u : 0u;
			pthread_mutex_unlock(&gStateLock);
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'term') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 'spkr';
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'sfmt' || s == 'pft ') {
			if (inSz < sizeof(AudioStreamBasicDescription)) return kAudioHardwareBadPropertySizeError;
			*(AudioStreamBasicDescription *)out = makeAsbd();
			*outSz = sizeof(AudioStreamBasicDescription);
			return kAudioHardwareNoError;
		}
		if (s == 'sfma' || s == 'pfta') {
			if (inSz < sizeof(AudioStreamRangedDescription)) return kAudioHardwareBadPropertySizeError;
			AudioStreamRangedDescription rd;
			rd.mFormat = makeAsbd();
			rd.mSampleRateRange.mMinimum = NUWA_SAMPLE_RATE;
			rd.mSampleRateRange.mMaximum = NUWA_SAMPLE_RATE;
			*(AudioStreamRangedDescription *)out = rd;
			*outSz = sizeof(rd);
			return kAudioHardwareNoError;
		}
	}

	if (oid == kObjVolumeOut) {
		if (s == 'cscp') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = kScopeOutput;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'celm') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 0u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'lcsv') {
			if (inSz < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
			pthread_mutex_lock(&gStateLock);
			*(Float32 *)out = gVolumeScalar;
			pthread_mutex_unlock(&gStateLock);
			*outSz = sizeof(Float32);
			return kAudioHardwareNoError;
		}
		if (s == 'lcdv') {
			if (inSz < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
			pthread_mutex_lock(&gStateLock);
			*(Float32 *)out = nuwaScalarToDb(gVolumeScalar);
			pthread_mutex_unlock(&gStateLock);
			*outSz = sizeof(Float32);
			return kAudioHardwareNoError;
		}
		if (s == 'lcdr') {
			if (inSz < sizeof(AudioValueRange)) return kAudioHardwareBadPropertySizeError;
			AudioValueRange r = { (Float64)NUWA_VOL_MIN_DB, (Float64)NUWA_VOL_MAX_DB };
			*(AudioValueRange *)out = r;
			*outSz = sizeof(r);
			return kAudioHardwareNoError;
		}
		if (s == 'lcsd') {
			if (inSz < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
			*(Float32 *)out = nuwaScalarToDb(*(Float32 *)out);
			*outSz = sizeof(Float32);
			return kAudioHardwareNoError;
		}
		if (s == 'lcds') {
			if (inSz < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
			*(Float32 *)out = nuwaDbToScalar(*(Float32 *)out);
			*outSz = sizeof(Float32);
			return kAudioHardwareNoError;
		}
	}

	if (oid == kObjMuteOut) {
		if (s == 'cscp') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = kScopeOutput;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'celm') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			*(UInt32 *)out = 0u;
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
		if (s == 'bcvl') {
			if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
			pthread_mutex_lock(&gStateLock);
			*(UInt32 *)out = gMuted ? 1u : 0u;
			pthread_mutex_unlock(&gStateLock);
			*outSz = sizeof(UInt32);
			return kAudioHardwareNoError;
		}
	}

	return kAudioHardwareUnknownPropertyError;
}

static OSStatus drvSetData(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr,
                           UInt32 qsz, const void *q, UInt32 inSz, const void *inData) {
	(void)d; (void)pid; (void)qsz; (void)q;
	if (!addr || !inData) return kAudioHardwareBadPropertySizeError;

	const AudioServerPlugInHostInterface *host = NULL;
	AudioObjectPropertyAddress changed[2];
	UInt32 numChanged = 0u;

	if (oid == kObjVolumeOut && (addr->mSelector == 'lcsv' || addr->mSelector == 'lcdv')) {
		if (inSz < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
		Float32 v;
		if (addr->mSelector == 'lcsv') {
			v = *(const Float32 *)inData;
			if (v < 0.0f) v = 0.0f;
			if (v > 1.0f) v = 1.0f;
		} else {
			v = nuwaDbToScalar(*(const Float32 *)inData);
		}
		pthread_mutex_lock(&gStateLock);
		gVolumeScalar = v;
		host = gHost;
		pthread_mutex_unlock(&gStateLock);

		changed[0] = (AudioObjectPropertyAddress){ 'lcsv', kScopeGlobal, 0u };
		changed[1] = (AudioObjectPropertyAddress){ 'lcdv', kScopeGlobal, 0u };
		numChanged = 2u;
	} else if (oid == kObjMuteOut && addr->mSelector == 'bcvl') {
		if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
		UInt32 muted = (*(const UInt32 *)inData) ? 1u : 0u;
		pthread_mutex_lock(&gStateLock);
		gMuted = muted;
		host = gHost;
		pthread_mutex_unlock(&gStateLock);

		changed[0] = (AudioObjectPropertyAddress){ 'bcvl', kScopeGlobal, 0u };
		numChanged = 1u;
	} else if (oid == kObjStreamOut && addr->mSelector == 'sact') {
		if (inSz < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
		UInt32 active = (*(const UInt32 *)inData) ? 1u : 0u;
		pthread_mutex_lock(&gStateLock);
		gStreamActive = active;
		host = gHost;
		pthread_mutex_unlock(&gStateLock);

		changed[0] = (AudioObjectPropertyAddress){ 'sact', kScopeGlobal, 0u };
		numChanged = 1u;
	} else {
		return kAudioHardwareUnsupportedOperationError;
	}

	if (host && host->PropertiesChanged && numChanged > 0u) {
		host->PropertiesChanged(host, oid, numChanged, changed);
	}
	return kAudioHardwareNoError;
}

static OSStatus drvStartIO(void *d, AudioObjectID id, UInt32 cid) {
	(void)d; (void)cid;
	if (id != kObjDevice) return kAudioHardwareBadObjectError;
	pthread_mutex_lock(&gStateLock);
	if (gIoClients == 0u) {
		if (gHostTicksPerFrame <= 0.0) {
			nuwaInitTimebaseLocked();
		}
		gZeroTimeHost = mach_absolute_time();
		gTimestampSeed++;
	}
	gIoClients++;
	pthread_mutex_unlock(&gStateLock);
	return kAudioHardwareNoError;
}

static OSStatus drvStopIO(void *d, AudioObjectID id, UInt32 cid) {
	(void)d; (void)cid;
	if (id != kObjDevice) return kAudioHardwareBadObjectError;
	pthread_mutex_lock(&gStateLock);
	if (gIoClients > 0u) {
		gIoClients--;
	}
	pthread_mutex_unlock(&gStateLock);
	return kAudioHardwareNoError;
}

static OSStatus drvGetZts(void *d, AudioObjectID id, UInt32 cid, Float64 *st, UInt64 *ht, UInt64 *seed) {
	(void)d; (void)cid;
	if (id != kObjDevice) return kAudioHardwareBadObjectError;
	UInt64 now = mach_absolute_time();
	pthread_mutex_lock(&gStateLock);
	UInt64 anchor = gZeroTimeHost;
	UInt64 curSeed = gTimestampSeed;
	Float64 tpf = gHostTicksPerFrame;
	pthread_mutex_unlock(&gStateLock);

	if (tpf <= 0.0) {
		tpf = 400.0; // 19.2 MHz / 48 kHz fallback
	}
	Float64 ticksPerCycle = tpf * (Float64)NUWA_RING_FRAMES;
	UInt64 elapsed = (now >= anchor) ? (now - anchor) : 0ULL;
	UInt64 cycles = (UInt64)((Float64)elapsed / ticksPerCycle);

	if (st) *st = (Float64)(cycles * (UInt64)NUWA_RING_FRAMES);
	if (ht) *ht = anchor + (UInt64)((Float64)cycles * ticksPerCycle);
	if (seed) *seed = curSeed;
	return kAudioHardwareNoError;
}

static OSStatus drvWillDo(void *d, AudioObjectID id, UInt32 cid, UInt32 op, Boolean *will, Boolean *inPlace) {
	(void)d; (void)id; (void)cid;
	if (will) *will = (op == 'mix ') ? 1 : 0;
	if (inPlace) *inPlace = 1;
	return kAudioHardwareNoError;
}
static OSStatus drvBeginIO(void *d, AudioObjectID id, UInt32 cid, UInt32 op, UInt32 nf, const AudioServerPlugInIOCycleInfo *ci) {
	(void)d; (void)id; (void)cid; (void)op; (void)nf; (void)ci; return kAudioHardwareNoError;
}
static OSStatus drvDoIO(void *d, AudioObjectID id, AudioObjectID sid, UInt32 cid, UInt32 op, UInt32 nf,
                        const AudioServerPlugInIOCycleInfo *ci, void *m, void *s) {
	(void)d; (void)id; (void)sid; (void)cid; (void)op; (void)nf; (void)ci; (void)m; (void)s; return kAudioHardwareNoError;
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
