// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal iOS AudioServerPlugIn (NuwaAudio.driver) for nuwa (SM8550).
// Exposes a single stereo 48kHz output device ('thun' transport) with Volume + Mute controls
// so mediaserverd / SpringBoard Volume HUD and Control Center volume slider operate cleanly.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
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
	UInt32      mClientID;
	int32_t     mProcessID;
	Boolean     mIsNativeEndian;
	CFStringRef mBundleID;
} AudioServerPlugInClientInfo;

typedef struct {
	UInt32 mFlags;
	UInt32 mNumberFrames;
	Float64 mSampleTime;
	UInt64 mHostTime;
	UInt64 mRateScalar;
} AudioServerPlugInIOCycleInfo;

extern CFStringRef CFStringCreateWithCString(CFAllocatorRef alloc, const char *cStr, UInt32 encoding);
extern CFUUIDRef CFUUIDGetConstantUUIDWithBytes(CFAllocatorRef alloc,
    uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3, uint8_t b4, uint8_t b5, uint8_t b6, uint8_t b7,
    uint8_t b8, uint8_t b9, uint8_t b10, uint8_t b11, uint8_t b12, uint8_t b13, uint8_t b14, uint8_t b15);
extern Boolean CFEqual(CFTypeRef cf1, CFTypeRef cf2);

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

static float   gVolumeScalar = 0.75f;
static UInt32  gMuted = 0u;
static UInt32  gIoRunning = 0u;
static UInt64  gZeroTimeHost = 0u;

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

static HRESULT drvQueryInterface(void *inDriver, CFUUIDBytes inUUID, LPVOID *outInterface) {
	(void)inDriver; (void)inUUID;
	if (!outInterface) return -2147483645; // E_POINTER
	*outInterface = &gDriverPtr;
	return 0;
}
static ULONG drvAddRef(void *inDriver) { (void)inDriver; return 1; }
static ULONG drvRelease(void *inDriver) { (void)inDriver; return 1; }
static OSStatus drvInitialize(void *inDriver, void *inHost) { (void)inDriver; (void)inHost; return kAudioHardwareNoError; }
static OSStatus drvCreateDevice(void *d, CFTypeRef desc, const AudioServerPlugInClientInfo *c, AudioObjectID *o) { (void)d;(void)desc;(void)c;(void)o; return kAudioHardwareUnsupportedOperationError; }
static OSStatus drvDestroyDevice(void *d, AudioObjectID id) { (void)d;(void)id; return kAudioHardwareUnsupportedOperationError; }
static OSStatus drvAddClient(void *d, AudioObjectID id, const AudioServerPlugInClientInfo *c) { (void)d;(void)id;(void)c; return kAudioHardwareNoError; }
static OSStatus drvRemoveClient(void *d, AudioObjectID id, const AudioServerPlugInClientInfo *c) { (void)d;(void)id;(void)c; return kAudioHardwareNoError; }
static OSStatus drvPerformCfg(void *d, AudioObjectID id, UInt64 a, void *i) { (void)d;(void)id;(void)a;(void)i; return kAudioHardwareNoError; }
static OSStatus drvAbortCfg(void *d, AudioObjectID id, UInt64 a, void *i) { (void)d;(void)id;(void)a;(void)i; return kAudioHardwareNoError; }

static AudioStreamBasicDescription makeAsbd(void) {
	AudioStreamBasicDescription f;
	memset(&f, 0, sizeof(f));
	f.mSampleRate = 48000.0;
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
	if (s == 'bcls' || s == 'clas' || s == 'stdv' || s == 'ownd' || s == 'lnam' || s == 'lmak') return 1;
	if (oid == kObjPlugIn) {
		return (s == 'dev#' || s == 'rbid') ? 1 : 0;
	}
	if (oid == kObjDevice) {
		return (s == 'uid ' || s == 'muid' || s == 'tran' || s == 'livn' || s == 'hidn' ||
		        s == 'stm#' || s == 'ctrl' || s == 'nsrt' || s == 'nsr#' || s == 'fsiz' ||
		        s == 'fsz#' || s == 'ltnc' || s == 'saft' || s == 'zts ' || s == 'goin' ||
		        s == 'dflt' || s == 'dfls' || s == 'slay') ? 1 : 0;
	}
	if (oid == kObjStreamOut) {
		return (s == 'sdir' || s == 'term' || s == 'schn' || s == 'ltnc' || s == 'sfmt' ||
		        s == 'sfma' || s == 'pft ' || s == 'pfta' || s == 'sact') ? 1 : 0;
	}
	if (oid == kObjVolumeOut) {
		return (s == 'cscp' || s == 'celm' || s == 'lcsf' || s == 'lcdb' || s == 'lcrg' ||
		        'lc2d' == s || 'ld2s' == s) ? 1 : 0;
	}
	if (oid == kObjMuteOut) {
		return (s == 'cscp' || s == 'celm' || s == 'bcvl') ? 1 : 0;
	}
	return 0;
}

static OSStatus drvIsSettable(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr, Boolean *out) {
	(void)d; (void)pid;
	if (!addr || !out) return kAudioHardwareBadPropertySizeError;
	*out = 0;
	if (oid == kObjVolumeOut && (addr->mSelector == 'lcsf' || addr->mSelector == 'lcdb')) *out = 1;
	if (oid == kObjMuteOut && addr->mSelector == 'bcvl') *out = 1;
	return kAudioHardwareNoError;
}

static OSStatus drvGetSize(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr,
                           UInt32 qsz, const void *q, UInt32 *outSz) {
	(void)d; (void)pid; (void)qsz; (void)q;
	if (!addr || !outSz) return kAudioHardwareBadPropertySizeError;
	const UInt32 s = addr->mSelector;
	if (s == 'lnam' || s == 'lmak' || s == 'uid ' || s == 'muid' || s == 'rbid') { *outSz = sizeof(CFStringRef); return 0; }
	if (s == 'nsrt') { *outSz = sizeof(Float64); return 0; }
	if (s == 'nsr#' || s == 'fsz#' || s == 'lcrg') { *outSz = sizeof(AudioValueRange); return 0; }
	if (s == 'sfmt' || s == 'pft ') { *outSz = sizeof(AudioStreamBasicDescription); return 0; }
	if (s == 'sfma' || s == 'pfta') { *outSz = sizeof(AudioStreamRangedDescription); return 0; }
	if (oid == kObjPlugIn && (s == 'dev#' || s == 'ownd')) { *outSz = sizeof(AudioObjectID); return 0; }
	if (oid == kObjDevice && s == 'ownd') {
		*outSz = (addr->mScope == kScopeInput) ? 0u : (3u * sizeof(AudioObjectID));
		return 0;
	}
	if (oid == kObjDevice && s == 'stm#') {
		*outSz = (addr->mScope == kScopeInput) ? 0u : sizeof(AudioObjectID);
		return 0;
	}
	if (oid == kObjDevice && s == 'ctrl') {
		*outSz = (addr->mScope == kScopeInput) ? 0u : (2u * sizeof(AudioObjectID));
		return 0;
	}
	*outSz = sizeof(UInt32);
	return 0;
}

static OSStatus drvGetData(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr,
                           UInt32 qsz, const void *q, UInt32 inSz, UInt32 *outSz, void *out) {
	(void)d; (void)pid; (void)qsz; (void)q;
	if (!addr || !outSz || !out) return kAudioHardwareBadPropertySizeError;
	const UInt32 s = addr->mSelector;
	if (s == 'bcls') {
		UInt32 v = (oid == kObjPlugIn) ? kClassObject : (oid == kObjDevice) ? kClassObject :
		           (oid == kObjStreamOut) ? kClassObject : (oid == kObjVolumeOut) ? kClassLevelControl : kClassBoolControl;
		*(UInt32 *)out = v; *outSz = sizeof(UInt32); return 0;
	}
	if (s == 'clas') {
		UInt32 v = (oid == kObjPlugIn) ? kClassPlugIn : (oid == kObjDevice) ? kClassDevice :
		           (oid == kObjStreamOut) ? kClassStream : (oid == kObjVolumeOut) ? kClassVolumeControl : kClassMuteControl;
		*(UInt32 *)out = v; *outSz = sizeof(UInt32); return 0;
	}
	if (s == 'stdv') {
		*(AudioObjectID *)out = (oid == kObjPlugIn) ? 0u : (oid == kObjDevice) ? kObjPlugIn : kObjDevice;
		*outSz = sizeof(AudioObjectID); return 0;
	}
	if (s == 'lnam') {
		const char *nm = (oid == kObjDevice) ? "Nuwa Speaker" : "NuwaAudio";
		*(CFStringRef *)out = CFStringCreateWithCString(NULL, nm, kCFStringEncodingUTF8);
		*outSz = sizeof(CFStringRef); return 0;
	}
	if (s == 'lmak') {
		*(CFStringRef *)out = CFStringCreateWithCString(NULL, "UniXNU", kCFStringEncodingUTF8);
		*outSz = sizeof(CFStringRef); return 0;
	}
	if (oid == kObjPlugIn) {
		if (s == 'dev#' || s == 'ownd') { *(AudioObjectID *)out = kObjDevice; *outSz = sizeof(AudioObjectID); return 0; }
		if (s == 'rbid') { *(CFStringRef *)out = CFStringCreateWithCString(NULL, "", kCFStringEncodingUTF8); *outSz = sizeof(CFStringRef); return 0; }
	}
	if (oid == kObjDevice) {
		if (s == 'uid ') { *(CFStringRef *)out = CFStringCreateWithCString(NULL, "NuwaAudioDevice_UID", kCFStringEncodingUTF8); *outSz = sizeof(CFStringRef); return 0; }
		if (s == 'muid') { *(CFStringRef *)out = CFStringCreateWithCString(NULL, "NuwaAudioDevice_ModelUID", kCFStringEncodingUTF8); *outSz = sizeof(CFStringRef); return 0; }
		if (s == 'tran') { *(UInt32 *)out = 'thun'; *outSz = sizeof(UInt32); return 0; }
		if (s == 'livn' || s == 'dflt' || s == 'dfls') { *(UInt32 *)out = 1u; *outSz = sizeof(UInt32); return 0; }
		if (s == 'hidn' || s == 'ltnc' || s == 'saft') { *(UInt32 *)out = 0u; *outSz = sizeof(UInt32); return 0; }
		if (s == 'goin') { *(UInt32 *)out = gIoRunning; *outSz = sizeof(UInt32); return 0; }
		if (s == 'zts ') { *(UInt32 *)out = 1024u; *outSz = sizeof(UInt32); return 0; }
		if (s == 'fsiz') { *(UInt32 *)out = 512u; *outSz = sizeof(UInt32); return 0; }
		if (s == 'nsrt') { *(Float64 *)out = 48000.0; *outSz = sizeof(Float64); return 0; }
		if (s == 'nsr#') { AudioValueRange r = { 48000.0, 48000.0 }; *(AudioValueRange *)out = r; *outSz = sizeof(r); return 0; }
		if (s == 'fsz#') { AudioValueRange r = { 64.0, 4096.0 }; *(AudioValueRange *)out = r; *outSz = sizeof(r); return 0; }
		if (s == 'stm#') {
			if (addr->mScope == kScopeInput) { *outSz = 0; return 0; }
			*(AudioObjectID *)out = kObjStreamOut; *outSz = sizeof(AudioObjectID); return 0;
		}
		if (s == 'ctrl') {
			if (addr->mScope == kScopeInput) { *outSz = 0; return 0; }
			AudioObjectID *ids = (AudioObjectID *)out;
			if (inSz >= 2u * sizeof(AudioObjectID)) { ids[0] = kObjVolumeOut; ids[1] = kObjMuteOut; *outSz = 2u * sizeof(AudioObjectID); }
			return 0;
		}
		if (s == 'ownd') {
			if (addr->mScope == kScopeInput) { *outSz = 0; return 0; }
			AudioObjectID *ids = (AudioObjectID *)out;
			if (inSz >= 3u * sizeof(AudioObjectID)) { ids[0] = kObjStreamOut; ids[1] = kObjVolumeOut; ids[2] = kObjMuteOut; *outSz = 3u * sizeof(AudioObjectID); }
			return 0;
		}
	}
	if (oid == kObjStreamOut) {
		if (s == 'sdir' || s == 'ltnc') { *(UInt32 *)out = 0u; *outSz = sizeof(UInt32); return 0; }
		if (s == 'schn' || s == 'sact') { *(UInt32 *)out = 1u; *outSz = sizeof(UInt32); return 0; }
		if (s == 'term') { *(UInt32 *)out = 'spkr'; *outSz = sizeof(UInt32); return 0; }
		if (s == 'sfmt' || s == 'pft ') { *(AudioStreamBasicDescription *)out = makeAsbd(); *outSz = sizeof(AudioStreamBasicDescription); return 0; }
		if (s == 'sfma' || s == 'pfta') {
			AudioStreamRangedDescription rd;
			rd.mFormat = makeAsbd();
			rd.mSampleRateRange.mMinimum = 48000.0;
			rd.mSampleRateRange.mMaximum = 48000.0;
			*(AudioStreamRangedDescription *)out = rd;
			*outSz = sizeof(rd); return 0;
		}
	}
	if (oid == kObjVolumeOut) {
		if (s == 'cscp') { *(UInt32 *)out = kScopeOutput; *outSz = sizeof(UInt32); return 0; }
		if (s == 'celm') { *(UInt32 *)out = 0u; *outSz = sizeof(UInt32); return 0; }
		if (s == 'lcsf') { *(Float32 *)out = gVolumeScalar; *outSz = sizeof(Float32); return 0; }
		if (s == 'lcdb') { *(Float32 *)out = (gVolumeScalar * 96.0f) - 96.0f; *outSz = sizeof(Float32); return 0; }
		if (s == 'lcrg') { AudioValueRange r = { -96.0, 0.0 }; *(AudioValueRange *)out = r; *outSz = sizeof(r); return 0; }
		if (s == 'lc2d') { Float32 sc = *(Float32 *)out; *(Float32 *)out = (sc * 96.0f) - 96.0f; *outSz = sizeof(Float32); return 0; }
		if (s == 'ld2s') { Float32 db = *(Float32 *)out; *(Float32 *)out = (db + 96.0f) / 96.0f; *outSz = sizeof(Float32); return 0; }
	}
	if (oid == kObjMuteOut) {
		if (s == 'cscp') { *(UInt32 *)out = kScopeOutput; *outSz = sizeof(UInt32); return 0; }
		if (s == 'celm') { *(UInt32 *)out = 0u; *outSz = sizeof(UInt32); return 0; }
		if (s == 'bcvl') { *(UInt32 *)out = gMuted; *outSz = sizeof(UInt32); return 0; }
	}
	return kAudioHardwareUnknownPropertyError;
}

static OSStatus drvSetData(void *d, AudioObjectID oid, int32_t pid, const AudioObjectPropertyAddress *addr,
                           UInt32 qsz, const void *q, UInt32 inSz, const void *inData) {
	(void)d; (void)pid; (void)qsz; (void)q;
	if (!addr || !inData) return kAudioHardwareBadPropertySizeError;
	if (oid == kObjVolumeOut && inSz >= sizeof(Float32)) {
		if (addr->mSelector == 'lcsf') {
			float v = *(const Float32 *)inData;
			if (v < 0.0f) v = 0.0f;
			if (v > 1.0f) v = 1.0f;
			gVolumeScalar = v;
			return 0;
		}
		if (addr->mSelector == 'lcdb') {
			float db = *(const Float32 *)inData;
			float v = (db + 96.0f) / 96.0f;
			if (v < 0.0f) v = 0.0f;
			if (v > 1.0f) v = 1.0f;
			gVolumeScalar = v;
			return 0;
		}
	}
	if (oid == kObjMuteOut && addr->mSelector == 'bcvl' && inSz >= sizeof(UInt32)) {
		gMuted = (*(const UInt32 *)inData) ? 1u : 0u;
		return 0;
	}
	return kAudioHardwareUnsupportedOperationError;
}

static OSStatus drvStartIO(void *d, AudioObjectID id, UInt32 cid) {
	(void)d; (void)id; (void)cid;
	gIoRunning = 1u;
	gZeroTimeHost = mach_absolute_time();
	return 0;
}
static OSStatus drvStopIO(void *d, AudioObjectID id, UInt32 cid) {
	(void)d; (void)id; (void)cid;
	gIoRunning = 0u;
	return 0;
}
static OSStatus drvGetZts(void *d, AudioObjectID id, UInt32 cid, Float64 *st, UInt64 *ht, UInt64 *seed) {
	(void)d; (void)id; (void)cid;
	if (st) *st = 0.0;
	if (ht) *ht = mach_absolute_time();
	if (seed) *seed = 1u;
	return 0;
}
static OSStatus drvWillDo(void *d, AudioObjectID id, UInt32 cid, UInt32 op, Boolean *will, Boolean *inPlace) {
	(void)d; (void)id; (void)cid; (void)op;
	if (will) *will = (op == 'mix ') ? 1 : 0;
	if (inPlace) *inPlace = 1;
	return 0;
}
static OSStatus drvBeginIO(void *d, AudioObjectID id, UInt32 cid, UInt32 op, UInt32 nf, const AudioServerPlugInIOCycleInfo *ci) {
	(void)d; (void)id; (void)cid; (void)op; (void)nf; (void)ci; return 0;
}
static OSStatus drvDoIO(void *d, AudioObjectID id, AudioObjectID sid, UInt32 cid, UInt32 op, UInt32 nf,
                        const AudioServerPlugInIOCycleInfo *ci, void *m, void *s) {
	(void)d; (void)id; (void)sid; (void)cid; (void)op; (void)nf; (void)ci; (void)m; (void)s; return 0;
}
static OSStatus drvEndIO(void *d, AudioObjectID id, UInt32 cid, UInt32 op, UInt32 nf, const AudioServerPlugInIOCycleInfo *ci) {
	(void)d; (void)id; (void)cid; (void)op; (void)nf; (void)ci; return 0;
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
