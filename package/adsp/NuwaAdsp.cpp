// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 (nuwa) ADSP PAS + AOP QMP + SMEM + IPCC + GLINK-SMEM + qcom_battmgr.
// Loads signed adsp_dtb.mdt/.bNN and adsp.mdt/.bNN read-only from UFS LUN 4
// (modem_a FAT16 /image/), boots ADSP via TZ PAS SMC, opens PMIC_RTR_ADSP_APPS,
// and polls real battery SoC / voltage / current / temperature / USB-PD status.

#include "NuwaAdsp.h"
#include "NuwaModemFat.h"
#include "../common/AppsSmmuLock.h"
#include "../power/ShengChargeAuth.h"
#include "NuwaAudioAbi.h"

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>

extern kmod_info_t g_kernel_kmod_info;
extern "C" {
int native_ufs_read_lun_blocks(uint8_t lun, uint64_t lba, uint32_t blocks, void *dst);
void read_random(void *buffer, u_int numbytes);
void nuwa_backlight_get_stats(uint32_t *outReq, uint32_t *outWr, int32_t *outHzRc) __attribute__((weak_import));
bool nuwa_speaker_ready(void) __attribute__((weak_import));
int  nuwa_speaker_set_active(bool enable, uint32_t *outIrq0, uint32_t *outIrq1) __attribute__((weak_import));
void nuwa_speaker_poll_diag(void) __attribute__((weak_import));
void nuwa_audio_service_static_init(void) __asm__("__GLOBAL__sub_I_NuwaAudioService.cpp") __attribute__((weak_import));
void nuwa_audio_service_start(void) __attribute__((weak_import));
extern volatile int32_t nuwa_audio_service_stats[8] __attribute__((weak_import));
extern volatile uint32_t native_legacy_swapstat[16];
extern volatile uint32_t nuwa_psci_early_gate __attribute__((weak_import));
volatile uint32_t nuwa_adsp_ipcc_id = 0;
volatile uint32_t nuwa_adsp_qmp_st = 0;
}

namespace {

// SM8550 nuwa physical addresses (verified against live.dts & uefipil.cfg)
constexpr uint64_t kAdspDtbPhys   = 0x9E980000ULL;
constexpr uint64_t kAdspDtbSize   = 0x00080000ULL;  // 512 KiB
constexpr uint64_t kAdspPhys      = 0x9EA00000ULL;
constexpr uint64_t kAdspSize      = 0x04880000ULL;  // 72.5 MiB (matches sm8550-xiaomi-nuwa.dts adspslpi-region)
constexpr uint32_t kPasIdAdspDtb  = 36u;
constexpr uint32_t kPasIdAdsp     = 1u;

constexpr uint64_t kCmdDbPhys     = 0x81C60000ULL;
constexpr uint64_t kCmdDbSize     = 0x00020000ULL;
constexpr uint64_t kRscDrv2Phys   = 0x17A20000ULL;
constexpr uint64_t kRscDrv2Size   = 0x00010000ULL;

constexpr uint64_t kSmemPhys      = 0x81D00000ULL;
constexpr uint64_t kSmemSize      = 0x00200000ULL;  // 2 MiB
constexpr uint64_t kIpccPhys      = 0x00408000ULL;
constexpr uint64_t kIpccSize      = 0x00001000ULL;
constexpr uint64_t kAopQmpPhys    = 0x0C300000ULL;
constexpr uint64_t kAopQmpSize    = 0x00000400ULL;

constexpr uint32_t kIpccSendDoorbell = 0x0Cu;
constexpr uint32_t kIpccClientAop    = 0u;
constexpr uint32_t kIpccClientAdsp   = 3u;
constexpr uint32_t kIpccSigGlink     = 0u;

// SMEM host / item IDs
constexpr uint16_t kSmemHostApps      = 0u;
constexpr uint16_t kSmemHostAdsp      = 2u;
constexpr uint16_t kSmemItemSmp2pIn   = 429u; // 0x1AD smp2p-adsp slave-kernel (ADSP->APPS)
constexpr uint16_t kSmemItemGlinkDesc = 478u;
constexpr uint16_t kSmemItemGlinkTx   = 479u;
constexpr uint16_t kSmemItemGlinkRx   = 480u;

// GLINK command IDs
constexpr uint16_t kGlinkCmdVersion      = 0u;
constexpr uint16_t kGlinkCmdVersionAck   = 1u;
constexpr uint16_t kGlinkCmdOpen         = 2u;
constexpr uint16_t kGlinkCmdClose        = 3u;
constexpr uint16_t kGlinkCmdOpenAck      = 4u;
constexpr uint16_t kGlinkCmdIntent       = 5u;
constexpr uint16_t kGlinkCmdRxDone       = 6u;
constexpr uint16_t kGlinkCmdRxIntentReq  = 7u;
constexpr uint16_t kGlinkCmdRxIntentAck  = 8u;
constexpr uint16_t kGlinkCmdTxData       = 9u;
constexpr uint16_t kGlinkCmdCloseAck     = 11u;
constexpr uint16_t kGlinkCmdRxDoneReuse  = 14u;

static volatile uint32_t gXmScanReq = 0;
static char gXmScanBuf[960] = {};
static ShengChargeAuth gChargeAuth = {};

// Pure integer freestanding SHA-256 + HMAC-SHA256 for ShengChargeAuth (zero FP/NEON in kernel)
static inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }
static void sha256Block(uint32_t s[8], const uint8_t b[64]) {
	static constexpr uint32_t kK[64] = {
		0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
		0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
		0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
		0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
		0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
		0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
		0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
		0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
	};
	uint32_t w[64];
	for (unsigned i = 0; i < 16u; ++i) {
		w[i] = (uint32_t(b[i*4]) << 24) | (uint32_t(b[i*4+1]) << 16) | (uint32_t(b[i*4+2]) << 8) | b[i*4+3];
	}
	for (unsigned i = 16u; i < 64u; ++i) {
		const uint32_t s0 = rotr32(w[i-15], 7) ^ rotr32(w[i-15], 18) ^ (w[i-15] >> 3);
		const uint32_t s1 = rotr32(w[i-2], 17) ^ rotr32(w[i-2], 19) ^ (w[i-2] >> 10);
		w[i] = w[i-16] + s0 + w[i-7] + s1;
	}
	uint32_t a=s[0], bb=s[1], c=s[2], d=s[3], e=s[4], f=s[5], g=s[6], h=s[7];
	for (unsigned i = 0; i < 64u; ++i) {
		const uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
		const uint32_t ch = (e & f) ^ ((~e) & g);
		const uint32_t t1 = h + S1 + ch + kK[i] + w[i];
		const uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
		const uint32_t maj = (a & bb) ^ (a & c) ^ (bb & c);
		const uint32_t t2 = S0 + maj;
		h = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
	}
	s[0]+=a; s[1]+=bb; s[2]+=c; s[3]+=d; s[4]+=e; s[5]+=f; s[6]+=g; s[7]+=h;
}
static void sha256Compute(const uint8_t *p1, uint32_t n1, const uint8_t *p2, uint32_t n2, uint8_t out[32]) {
	uint32_t s[8] = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
	uint8_t blk[64];
	uint32_t fill = 0u;
	auto feed = [&](const uint8_t *p, uint32_t n) {
		for (uint32_t i = 0; i < n; ++i) {
			blk[fill++] = p[i];
			if (fill == 64u) { sha256Block(s, blk); fill = 0u; }
		}
	};
	feed(p1, n1);
	feed(p2, n2);
	const uint64_t bits = uint64_t(n1 + n2) * 8ULL;
	blk[fill++] = 0x80u;
	if (fill > 56u) {
		while (fill < 64u) blk[fill++] = 0u;
		sha256Block(s, blk);
		fill = 0u;
	}
	while (fill < 56u) blk[fill++] = 0u;
	for (unsigned i = 0; i < 8u; ++i) blk[56u + i] = static_cast<uint8_t>(bits >> ((7u - i) * 8u));
	sha256Block(s, blk);
	for (unsigned i = 0; i < 8u; ++i) {
		out[i*4+0] = static_cast<uint8_t>(s[i] >> 24);
		out[i*4+1] = static_cast<uint8_t>(s[i] >> 16);
		out[i*4+2] = static_cast<uint8_t>(s[i] >> 8);
		out[i*4+3] = static_cast<uint8_t>(s[i]);
	}
}
static void nuwaChargeRandom(void *dst, uint32_t n) { read_random(dst, n); }
static void nuwaChargeHmac(const uint8_t *key, uint32_t keyLen, const uint8_t *msg, uint32_t msgLen, uint8_t out[32]) {
	uint8_t k0[64] = {};
	if (keyLen > 64u) sha256Compute(key, keyLen, nullptr, 0u, k0);
	else memcpy(k0, key, keyLen);
	uint8_t ipad[64], opad[64];
	for (unsigned i = 0; i < 64u; ++i) { ipad[i] = k0[i] ^ 0x36u; opad[i] = k0[i] ^ 0x5cu; }
	uint8_t inner[32];
	sha256Compute(ipad, 64u, msg, msgLen, inner);
	sha256Compute(opad, 64u, inner, 32u, out);
}

// pmic_glink / qcom_battmgr (QCOM_BATTMGR_SM8350 / SM8550)
constexpr uint32_t kPmicOwnerBattmgr     = 32778u;
constexpr uint32_t kPmicTypeReqResp      = 1u;
constexpr uint32_t kOpBattPropGet        = 0x30u;
constexpr uint32_t kOpBattPropSet        = 0x31u;
constexpr uint32_t kOpUsbPropGet         = 0x32u;
constexpr uint32_t kOpUsbPropSet         = 0x33u;
constexpr uint32_t kOpBoardPropGet       = 0x50u;
constexpr uint32_t kOpBoardPropSet       = 0x51u;
constexpr uint32_t kXmPropMtbfCurrent    = 0x5Du; /* 93: SM8550 XM_PROP_MTBF_CURRENT (mA, LineageOS/android_kernel_xiaomi_sm8550 qti_battery_charger.c:252) */

// Battery property IDs
constexpr uint32_t kBattPropStatus       = 0u;
constexpr uint32_t kBattPropCapacity     = 4u;
constexpr uint32_t kBattPropVoltNow      = 7u;
constexpr uint32_t kBattPropCurrNow      = 9u;
constexpr uint32_t kBattPropTemp         = 12u;

// USB property IDs
constexpr uint32_t kUsbPropOnline        = 0u;
constexpr uint32_t kUsbPropVoltNow       = 1u;
constexpr uint32_t kUsbPropCurrNow       = 3u;
constexpr uint32_t kUsbPropCurrMax       = 4u;
constexpr uint32_t kUsbPropInputCurrLim  = 5u;
constexpr uint32_t kUsbPropType          = 6u;
constexpr uint32_t kUsbPropAdapType      = 7u;

// Global status for COM3 diagnostics
volatile uint32_t gStage = 0;     // 0=init, 1=fat, 2=dtb_pas, 3=adsp_pas, 4=glink, 5=battmgr
volatile int32_t  gDtbRc = -1;
volatile int32_t  gAdspRc = -1;
volatile int32_t  gQmpRc = -1;
volatile int32_t  gGlinkRc = -1;
volatile uint32_t gStarted = 0;
volatile uint32_t gAdspLun4Done = 0;
volatile uint32_t gAdspMode = 0;  // 0=off, 1=dtb+qmp, 2=full adsp+glink+battmgr
volatile uint32_t gGlinkRingSnap[4] = {0u, 0u, 0u, 0u};  // txTail, txHead, rxTail, rxHead
volatile uint32_t gGlinkRemoteCid = 0;
volatile uint32_t gGlinkRemoteIid = 0;
volatile uint32_t gGlinkOpenCnt = 0;
volatile uint32_t gSmp2pState = 0;
volatile uint32_t gArcVotesOk = 0;
volatile uint32_t gGprRemoteCid = 0;
volatile uint32_t gGprRemoteIid = 0;
volatile uint32_t gSpfState = 0;
volatile uint32_t gSpfRspOp = 0;
volatile uint32_t gPrmAckMask = 0;
volatile uint32_t gSwrHwVer = 0;
volatile uint32_t gSwrMcpSt = 0;
volatile uint32_t gWcdSlvSt = 0;
volatile uint32_t gWcdDevId1 = 0;
volatile uint32_t gWcdDevId2 = 0;
volatile uint32_t gToneStage = 0;
volatile uint32_t gToneMapH = 0;
volatile uint32_t gToneSent = 0;
volatile uint32_t gToneDone = 0;
volatile uint32_t gToneErr = 0;
volatile uint32_t gMicCapStage = 0;
volatile uint32_t gMicCapDone = 0;
volatile uint32_t gMicCapBytes = 0;
volatile uint32_t gMicCapPeak = 0;
volatile uint32_t gMicCapNz = 0;
volatile uint32_t gChgBoostApplied = 0;
volatile uint32_t gUsbIclMa = 0;
volatile uint32_t gUsbTypeRaw = 0;
volatile uint32_t gUsbSetMask = 0;
volatile uint32_t gBoardRealType = 0;
volatile uint32_t gBoardInSusp = 0;
volatile uint32_t gUsbSdpLimitMa = 900u;
volatile uint32_t gXmMtbfTargetMa = 1500u;
volatile uint32_t gXmMtbfVal = 0;
volatile uint32_t gXmMtbfSetOk = 0;
IOMemoryMap *gDspBufMap = nullptr;
uint8_t *gDspBufVa = nullptr;
uint32_t gDspMapH = 0;
IOBufferMemoryDescriptor *gAudioCtlMem = nullptr;
IOBufferMemoryDescriptor *gAudioOutMem = nullptr;
IOBufferMemoryDescriptor *gAudioInMem = nullptr;
NuwaAudioControl *gAudioCtl = nullptr;
int16_t *gAudioOutRing = nullptr;
int16_t *gAudioInRing = nullptr;
volatile uint32_t gAudioServing = 0;
volatile uint32_t gAudioWant = 0;
volatile uint32_t gAudioServedPeriods = 0;
volatile uint32_t gAudioServedInPeriods = 0;
volatile uint32_t gMicSrvErr = 0;
char gGlinkLastChan[24] = "";
NuwaBattmgrTelemetry gTelem = {};

// ---- Minimal ARM64 Qualcomm SCM SMC (matches NuwaGpuProbe.cpp) ----
struct ScmRes {
	int64_t a0;
	uint64_t a1;
};

static inline ScmRes qcomScmSmc(uint32_t fid, uint32_t arginfo,
                                uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
	uint64_t first = fid;
	uint64_t a6 = 0;
	for (unsigned resume = 0, busy = 0; resume < 10000u;) {
		register uint64_t x0 __asm__("x0") = first;
		register uint64_t x1 __asm__("x1") = arginfo;
		register uint64_t x2 __asm__("x2") = a0;
		register uint64_t x3 __asm__("x3") = a1;
		register uint64_t x4 __asm__("x4") = a2;
		register uint64_t x5 __asm__("x5") = a3;
		register uint64_t x6 __asm__("x6") = a6;
		register uint64_t x7 __asm__("x7") = 0;
		__asm__ volatile("smc #0"
		                 : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
		                 :
		                 : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
		if (x0 == 1ULL) {
			first = 1ULL;
			a6 = x6;
			++resume;
			continue;
		}
		if (static_cast<int64_t>(x0) == -12 && busy++ < 20u) {
			first = fid;
			a6 = 0;
			IOSleep(30);
			continue;
		}
		return {static_cast<int64_t>(x0), x1};
	}
	return {-1000, 0};
}

static inline int64_t scmErr(ScmRes r) {
	return r.a0 ? r.a0 : static_cast<int64_t>(r.a1);
}

static void cacheCleanRange(const void *va, size_t len) {
	uintptr_t p = reinterpret_cast<uintptr_t>(va) & ~63ULL;
	uintptr_t end = (reinterpret_cast<uintptr_t>(va) + len + 63ULL) & ~63ULL;
	for (; p < end; p += 64u) {
		__asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

static bool ufsLun4Read(void *, uint64_t lba, uint32_t blocks, void *dst) {
	return native_ufs_read_lun_blocks(4u, lba, blocks, dst) != 0;
}

// ---- ELF32 PIL Loader for .mdt + .bNN ----
struct Elf32Ehdr {
	uint8_t  e_ident[16];
	uint16_t e_type, e_machine;
	uint32_t e_version, e_entry, e_phoff, e_shoff, e_flags;
	uint16_t e_ehsize, e_phentsize, e_phnum;
};

struct Elf32Phdr {
	uint32_t p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align;
};

static int loadAndBootPas(NuwaModemFat::Fs &fs, const char *prefix,
                          uint32_t pasId, uint64_t regionPhys, uint64_t regionSize) {
	char name[32];
	snprintf(name, sizeof(name), "%s.mdt", prefix);
	// Allocate 16 KiB physically-contiguous DMA buffer for .mdt metadata (adsp_dtb=4044B, adsp=8524B)
	IOBufferMemoryDescriptor *mdtDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
	    kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous, 16384u, 0xfffffff000ULL);
	if (!mdtDesc) return -10;
	uint8_t *mdtBuf = static_cast<uint8_t *>(mdtDesc->getBytesNoCopy());
	if (!mdtBuf) { mdtDesc->release(); return -11; }
	const uint32_t mdtSz = fs.readFile(name, mdtBuf, 16384u);
	if (mdtSz < sizeof(Elf32Ehdr)) {
		mdtDesc->release();
		return -13;
	}
	IOByteCount segLen = 0;
	const addr64_t mdtPhys = mdtDesc->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone);
	if (!mdtPhys || segLen < mdtSz) {
		mdtDesc->release();
		return -13;
	}
	cacheCleanRange(mdtBuf, mdtSz);

	// Step 1: PAS_INIT_IMAGE (0x42000201, arginfo=0x82: nargs=2, arg0=VAL, arg1=RW_ADDR)
	int64_t rc = scmErr(qcomScmSmc(0x42000201u, 0x82u, pasId, mdtPhys, 0, 0));
	if (rc != 0) {
		mdtDesc->release();
		return static_cast<int>(rc);
	}

	// Step 2: Parse ELF32 phdrs and find min/max paddr
	const auto *eh = reinterpret_cast<const Elf32Ehdr *>(mdtBuf);
	if (eh->e_ident[0] != 0x7Fu || eh->e_ident[1] != 'E' || eh->e_phnum == 0u || eh->e_phnum > 96u ||
	    eh->e_phentsize != sizeof(Elf32Phdr) || eh->e_phoff > mdtSz ||
	    uint64_t(eh->e_phnum) * sizeof(Elf32Phdr) > mdtSz - eh->e_phoff) {
		mdtDesc->release();
		return -14;
	}
	uint64_t minPa = ~0ULL, maxPa = 0ULL;
	const auto *ph = reinterpret_cast<const Elf32Phdr *>(mdtBuf + eh->e_phoff);
	for (uint16_t i = 0; i < eh->e_phnum; ++i) {
		if (ph[i].p_type != 1u || ph[i].p_memsz == 0u) continue;
		if ((ph[i].p_flags & (7u << 24)) == (2u << 24)) continue;  // hash segment
		if (ph[i].p_paddr < minPa) minPa = ph[i].p_paddr;
		const uint64_t end = uint64_t(ph[i].p_paddr) + ph[i].p_memsz;
		if (end > maxPa) maxPa = end;
	}
	if (minPa >= maxPa || (maxPa - minPa) > regionSize) {
		mdtDesc->release();
		return -15;
	}
	const uint64_t loadSpan = (maxPa - minPa + 0xFFFULL) & ~0xFFFULL;

	// Step 3: PAS_MEM_SETUP (0x42000202, arginfo=0x3: val, val, val)
	rc = scmErr(qcomScmSmc(0x42000202u, 0x03u, pasId, regionPhys, loadSpan, 0));
	if (rc != 0) {
		mdtDesc->release();
		return static_cast<int>(rc);
	}

	// Step 4: Map PIL carveout (write-combine, matching NuwaGpuProbe) and load each PT_LOAD .bNN segment
	IODeviceMemory *pilMem = IODeviceMemory::withRange(regionPhys, regionSize);
	IOMemoryMap *pilMap = pilMem ? pilMem->map(kIOMapAnywhere | kIOMapWriteCombineCache) : nullptr;
	if (pilMem) pilMem->release();
	if (!pilMap) {
		mdtDesc->release();
		return -16;
	}
	uint8_t *pilVa = reinterpret_cast<uint8_t *>(pilMap->getVirtualAddress());
	for (uint16_t i = 0; i < eh->e_phnum; ++i) {
		if (ph[i].p_type != 1u || ph[i].p_memsz == 0u) continue;
		if ((ph[i].p_flags & (7u << 24)) == (2u << 24)) continue;
		const uint64_t rel = uint64_t(ph[i].p_paddr) - minPa;
		if (ph[i].p_filesz > ph[i].p_memsz || rel + ph[i].p_memsz > regionSize) {
			pilMap->release(); mdtDesc->release();
			return -17;
		}
		if (ph[i].p_filesz > 0u) {
			snprintf(name, sizeof(name), "%s.b%02u", prefix, static_cast<unsigned>(i));
			const uint32_t got = fs.readFile(name, pilVa + rel, ph[i].p_filesz);
			if (got != ph[i].p_filesz) {
				pilMap->release(); mdtDesc->release();
				return -100 - static_cast<int>(i);
			}
		}
		if (ph[i].p_memsz > ph[i].p_filesz) {
			memset(pilVa + rel + ph[i].p_filesz, 0, ph[i].p_memsz - ph[i].p_filesz);
		}
	}
	__asm__ volatile("dsb sy" ::: "memory");
	pilMap->release();

	// Step 5: PAS_AUTH_AND_RESET (0x42000205, arginfo=0x1: val)
	rc = scmErr(qcomScmSmc(0x42000205u, 0x01u, pasId, 0, 0, 0));
	mdtDesc->release();
	return static_cast<int>(rc);
}

// ---- AOP QMP load_state for ADSP (with qcom_aoss qmp_open handshake) ----
static int sendAopQmpAdspOn(volatile uint32_t *ipccVa) {
	__atomic_store_n(&nuwa_adsp_ipcc_id,
	                 (ipccVa[0] & 0xFFFFu) | ((ipccVa[0x04u / 4u] & 0xFFFFu) << 16),
	                 __ATOMIC_RELAXED);
	IODeviceMemory *m = IODeviceMemory::withRange(kAopQmpPhys, kAopQmpSize);
	IOMemoryMap *map = m ? m->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (m) m->release();
	if (!map) return -1;
	volatile uint32_t *qmp = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
	const uint32_t magic = qmp[0];
	if (magic != 0x4D41494Cu) {  // "MAIL"
		map->release();
		return -2;
	}
	// Exact Linux drivers/soc/qcom/qcom_aoss.c qmp_open() state machine:
	// ucore (AOP):  0x0C link (AOP wr), 0x10 link_ack (APPS wr), 0x14 ch (AOP wr), 0x18 ch_ack (APPS wr)
	// mcore (APPS): 0x24 link (APPS wr), 0x28 link_ack (AOP wr), 0x2C ch (APPS wr), 0x30 ch_ack (AOP wr)
	//               0x34 mbox_sz, 0x38 mbox_off
	constexpr uint32_t kQmpStateUp = 0x0000FFFFu;
	if (qmp[0x10u / 4u] != kQmpStateUp || qmp[0x24u / 4u] != kQmpStateUp || qmp[0x28u / 4u] != kQmpStateUp) {
		for (unsigned i = 0; i < 2000u && qmp[0x0Cu / 4u] != kQmpStateUp; ++i) IODelay(50);
		qmp[0x10u / 4u] = kQmpStateUp; // UCORE_LINK_STATE_ACK (APPS acks AOP link)
		qmp[0x24u / 4u] = kQmpStateUp; // MCORE_LINK_STATE = UP
		__asm__ volatile("dsb sy" ::: "memory");
		ipccVa[kIpccSendDoorbell / 4u] = (kIpccClientAop << 16) | 0u;
		for (unsigned i = 0; i < 2000u && qmp[0x28u / 4u] != kQmpStateUp; ++i) IODelay(50);
	}
	if (qmp[0x18u / 4u] != kQmpStateUp || qmp[0x2Cu / 4u] != kQmpStateUp || qmp[0x30u / 4u] != kQmpStateUp) {
		qmp[0x2Cu / 4u] = kQmpStateUp; // MCORE_CH_STATE = UP
		__asm__ volatile("dsb sy" ::: "memory");
		ipccVa[kIpccSendDoorbell / 4u] = (kIpccClientAop << 16) | 0u;
		for (unsigned i = 0; i < 2000u && qmp[0x30u / 4u] != kQmpStateUp; ++i) IODelay(50);
		for (unsigned i = 0; i < 2000u && qmp[0x14u / 4u] != kQmpStateUp; ++i) IODelay(50);
		qmp[0x18u / 4u] = kQmpStateUp; // UCORE_CH_STATE_ACK (APPS acks AOP channel)
		__asm__ volatile("dsb sy" ::: "memory");
		ipccVa[kIpccSendDoorbell / 4u] = (kIpccClientAop << 16) | 0u;
	}
	// Telemetry: pack AOP's MCORE_LINK_ACK (low 16) and MCORE_CH_ACK (high 16)
	__atomic_store_n(&nuwa_adsp_qmp_st, (qmp[0x28u / 4u] & 0xFFFFu) | ((qmp[0x30u / 4u] & 0xFFFFu) << 16), __ATOMIC_RELAXED);
	// Core mbox descriptor: +0x34 = mboxSize, +0x38 = mboxOff into MSGRAM
	static const char kMsg[] = "{class: image, res: load_state, name: adsp, val: on}";
	const uint32_t len = (static_cast<uint32_t>(sizeof(kMsg)) + 3u) & ~3u;
	const uint32_t mboxSize = qmp[0x34u / 4u];
	const uint32_t mboxOff  = qmp[0x38u / 4u];
	if ((mboxOff & 3u) != 0u || mboxOff < 0x40u || mboxOff + 4u + len > kAopQmpSize || len > mboxSize) {
		map->release();
		return -4;
	}
	uint8_t padded[96] = {};
	memcpy(padded, kMsg, sizeof(kMsg));
	volatile uint32_t *mbox = qmp + (mboxOff / 4u);
	// Wait for mbox[0] == 0
	for (unsigned i = 0; i < 1000u && mbox[0] != 0u; ++i) IODelay(50);
	for (uint32_t w = 0; w < len / 4u; ++w) {
		uint32_t v = 0;
		memcpy(&v, padded + w * 4u, 4u);
		mbox[1u + w] = v;
	}
	__asm__ volatile("dsb sy" ::: "memory");
	mbox[0] = len;
	__asm__ volatile("dsb sy" ::: "memory");
	// Ring IPCC client=0 (AOP), signal=0
	ipccVa[kIpccSendDoorbell / 4u] = (kIpccClientAop << 16) | 0u;
	__asm__ volatile("dsb sy" ::: "memory");
	for (unsigned i = 0; i < 2000u && mbox[0] != 0u; ++i) IODelay(100);
	const int rc = (mbox[0] == 0u) ? 0 : -3;
	if (rc != 0) {
		mbox[0] = 0u; // clear wedged slot per qcom_aoss.c
		__asm__ volatile("dsb sy" ::: "memory");
	}
	map->release();
	return rc;
}

// ---- SMEM TOC + GLINK-SMEM Ring ----
struct SmemTocEntry {
	uint32_t offset, size, flags;
	uint16_t host0, host1;
	uint32_t sizeCacheline, reserved[7];
};

struct SmemPrivEntry {
	uint16_t canary, item;
	uint32_t size;
	uint16_t paddingData, paddingHdr;
	uint32_t reserved;
};

static uint8_t *smemFindPartition(uint8_t *smemBase, uint16_t hostA, uint16_t hostB,
                                  uint32_t *outSize) {
	const uint8_t *toc = smemBase + (kSmemSize - 4096u);
	if (memcmp(toc, "$TOC", 4) != 0) return nullptr;
	const uint32_t numEnt = NuwaModemFat::rdLe32(toc + 8);
	const auto *ents = reinterpret_cast<const SmemTocEntry *>(toc + 32);
	for (uint32_t i = 0; i < numEnt && i < 64u; ++i) {
		const bool match = (ents[i].host0 == hostA && ents[i].host1 == hostB) ||
		                   (ents[i].host0 == hostB && ents[i].host1 == hostA);
		if (!match || ents[i].size < 32u || ents[i].offset + ents[i].size > kSmemSize) continue;
		uint8_t *part = smemBase + ents[i].offset;
		if (memcmp(part, "$PRT", 4) != 0) continue;
		if (outSize) *outSize = ents[i].size;
		return part;
	}
	return nullptr;
}

static uint8_t *smemFindOrAllocItem(uint8_t *part, uint32_t partSize,
                                    uint16_t wantItem, uint32_t reqSize, uint32_t *outSize) {
	uint32_t offFreeUncached = NuwaModemFat::rdLe32(part + 12);
	if (offFreeUncached > partSize) offFreeUncached = partSize;
	uint32_t cur = 32u;
	while (cur + sizeof(SmemPrivEntry) <= offFreeUncached) {
		const auto *e = reinterpret_cast<const SmemPrivEntry *>(part + cur);
		if (e->canary != 0xA5A5u) break;
		const uint32_t dataOff = cur + static_cast<uint32_t>(sizeof(SmemPrivEntry)) + e->paddingHdr;
		if (dataOff > partSize || e->size > partSize - dataOff || e->paddingData > e->size) break;
		if (e->item == wantItem) {
			if (outSize) *outSize = e->size - e->paddingData;
			return part + dataOff;
		}
		cur = dataOff + e->size;
	}
	if (reqSize == 0u || offFreeUncached < 32u) return nullptr;
	const uint32_t alignedSz = (reqSize + 7u) & ~7u;
	const uint16_t padData = static_cast<uint16_t>(alignedSz - reqSize);
	const uint32_t need = 16u + alignedSz;
	if (need > partSize || offFreeUncached > partSize - need) return nullptr;
	volatile uint8_t *dst = part + offFreeUncached;
	uint8_t hdr[16] = {};
	hdr[0] = 0xA5u; hdr[1] = 0xA5u;
	hdr[2] = uint8_t(wantItem); hdr[3] = uint8_t(wantItem >> 8);
	hdr[4] = uint8_t(alignedSz); hdr[5] = uint8_t(alignedSz >> 8);
	hdr[6] = uint8_t(alignedSz >> 16); hdr[7] = uint8_t(alignedSz >> 24);
	hdr[8] = uint8_t(padData); hdr[9] = uint8_t(padData >> 8);
	for (uint32_t i = 0; i < 16u; ++i) dst[i] = hdr[i];
	for (uint32_t i = 0; i < alignedSz; ++i) dst[16u + i] = 0u;
	__asm__ volatile("dsb sy" ::: "memory");
	const uint32_t newFree = offFreeUncached + need;
	volatile uint8_t *pf = part + 12u;
	pf[0] = uint8_t(newFree); pf[1] = uint8_t(newFree >> 8);
	pf[2] = uint8_t(newFree >> 16); pf[3] = uint8_t(newFree >> 24);
	__asm__ volatile("dsb sy" ::: "memory");
	if (outSize) *outSize = reqSize;
	return part + offFreeUncached + 16u;
}

static bool adspCmdDbFind(const volatile uint8_t *base, const char *name, uint32_t &addr) {
	static const uint8_t magic[4] = {0xdb, 0x30, 0x03, 0x0c};
	for (unsigned i = 0; i < 4u; ++i) if (base[4u + i] != magic[i]) return false;
	const size_t len = strlen(name);
	if (!len || len > 8u) return false;
	const volatile uint8_t *data = base + 144u;
	for (unsigned h = 0; h < 8u; ++h) {
		const volatile uint8_t *hdr = base + 8u + h * 16u;
		const uint16_t rscId = static_cast<uint16_t>(hdr[0] | (hdr[1] << 8));
		if (!rscId) break;
		const uint32_t hdrOff = static_cast<uint32_t>(hdr[2] | (hdr[3] << 8));
		const uint32_t count  = static_cast<uint32_t>(hdr[6] | (hdr[7] << 8));
		if (144u + hdrOff > kCmdDbSize) break;
		if (static_cast<uint64_t>(count) * 24ULL > kCmdDbSize - 144u - hdrOff) break;
		for (unsigned e = 0; e < count; ++e) {
			const volatile uint8_t *ent = data + hdrOff + e * 24u;
			bool match = true;
			for (unsigned k = 0; k < 8u && match; ++k) {
				if (ent[k] != (k < len ? static_cast<uint8_t>(name[k]) : 0u)) match = false;
			}
			if (match) {
				addr = static_cast<uint32_t>(ent[16]) | (static_cast<uint32_t>(ent[17]) << 8) |
				       (static_cast<uint32_t>(ent[18]) << 16) | (static_cast<uint32_t>(ent[19]) << 24);
				return true;
			}
		}
	}
	return false;
}

static bool adspRpmhVoteArc(uintptr_t rsc, uint32_t resAddr, uint32_t level) {
	if (!resAddr || resAddr == 0xFFFFFFFFu || resAddr >= 0x80000u || (resAddr & 3u)) return false;
	auto rd = [&](uintptr_t p, uint32_t off) -> uint32_t {
		uint32_t v = *reinterpret_cast<volatile uint32_t *>(p + off);
		__asm__ volatile("dmb ld" ::: "memory");
		return v;
	};
	auto wr = [&](uintptr_t p, uint32_t off, uint32_t v) {
		__asm__ volatile("dmb st" ::: "memory");
		*reinterpret_cast<volatile uint32_t *>(p + off) = v;
		__asm__ volatile("dsb sy" ::: "memory");
	};
	const uintptr_t tb = rsc + 0x0D00u;
	uintptr_t t = 0;
	unsigned tcs = 3u;
	for (unsigned i = 0; i < 3u; ++i) {
		uintptr_t cand = tb + i * 672u;
		if (rd(cand, 0x28u) & 1u) { tcs = i; t = cand; break; }
	}
	if (tcs >= 3u) return false;
	wr(t, 0x2Cu, 0u);
	wr(t, 0x20u, 0u);
	uint32_t ctrl = rd(t, 0x24u);
	wr(t, 0x24u, ctrl & ~(1u << 24));
	wr(t, 0x24u, ctrl & ~((1u << 24) | (1u << 16)));
	wr(t, 0x34u, 8u | (1u << 16) | (1u << 8));
	wr(t, 0x38u, resAddr);
	wr(t, 0x3Cu, level);
	wr(t, 0x20u, 1u);
	wr(t, 0x2Cu, 1u);
	wr(tb, 0x00u, rd(tb, 0x00u) | (1u << tcs));
	wr(tb, 0x08u, 1u << tcs);
	wr(t, 0x24u, 1u << 16);
	wr(t, 0x24u, (1u << 16) | (1u << 24));
	bool ok = false;
	for (unsigned i = 0; i < 5000u; ++i) {
		if (rd(tb, 0x04u) & (1u << tcs)) { ok = true; break; }
		IODelay(100);
	}
	wr(tb, 0x08u, 1u << tcs);
	return ok;
}

static bool adspRpmhSetVrm(uintptr_t rsc, uint32_t resAddr, uint32_t mv, uint32_t mode, uint32_t en) {
	if (!resAddr || resAddr == 0xFFFFFFFFu || resAddr >= 0x80000u || (resAddr & 3u)) return false;
	auto rd = [&](uintptr_t p, uint32_t off) -> uint32_t {
		uint32_t v = *reinterpret_cast<volatile uint32_t *>(p + off);
		__asm__ volatile("dmb ld" ::: "memory");
		return v;
	};
	auto wr = [&](uintptr_t p, uint32_t off, uint32_t v) {
		__asm__ volatile("dmb st" ::: "memory");
		*reinterpret_cast<volatile uint32_t *>(p + off) = v;
		__asm__ volatile("dsb sy" ::: "memory");
	};
	const uintptr_t tb = rsc + 0x0D00u;
	uintptr_t t = 0;
	unsigned tcs = 3u;
	for (unsigned i = 0; i < 3u; ++i) {
		uintptr_t cand = tb + i * 672u;
		if (rd(cand, 0x28u) & 1u) { tcs = i; t = cand; break; }
	}
	if (tcs >= 3u) return false;
	wr(t, 0x2Cu, 0u);
	wr(t, 0x20u, 0u);
	uint32_t ctrl = rd(t, 0x24u);
	wr(t, 0x24u, ctrl & ~(1u << 24));
	wr(t, 0x24u, ctrl & ~((1u << 24) | (1u << 16)));
	const uint32_t msgId = 8u | (1u << 16) | (1u << 8);
	const uint32_t addrs[3] = { resAddr, resAddr + 8u, resAddr + 4u };
	const uint32_t datas[3] = { mv, mode, en };
	for (unsigned i = 0; i < 3u; ++i) {
		wr(t, 0x34u + i * 24u, msgId);
		wr(t, 0x38u + i * 24u, addrs[i]);
		wr(t, 0x3Cu + i * 24u, datas[i]);
	}
	wr(t, 0x20u, 7u);
	wr(t, 0x2Cu, 7u);
	wr(tb, 0x00u, rd(tb, 0x00u) | (1u << tcs));
	wr(tb, 0x08u, 1u << tcs);
	wr(t, 0x24u, 1u << 16);
	wr(t, 0x24u, (1u << 16) | (1u << 24));
	bool ok = false;
	for (unsigned i = 0; i < 5000u; ++i) {
		if (rd(tb, 0x04u) & (1u << tcs)) { ok = true; break; }
		IODelay(100);
	}
	wr(tb, 0x08u, 1u << tcs);
	return ok;
}

static void adspVotePowerDomains() {
	IODeviceMemory *cm = IODeviceMemory::withRange(kCmdDbPhys, kCmdDbSize);
	IOMemoryMap *cmap = cm ? cm->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (cm) cm->release();
	IODeviceMemory *rm = IODeviceMemory::withRange(kRscDrv2Phys, kRscDrv2Size);
	IOMemoryMap *rmap = rm ? rm->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (rm) rm->release();
	if (cmap && rmap) {
		const auto *cdb = reinterpret_cast<const volatile uint8_t *>(cmap->getVirtualAddress());
		const uintptr_t rsc = static_cast<uintptr_t>(rmap->getVirtualAddress());
		uint32_t addr = 0, ok = 0;
		// Vote SM8550 ADSP PAS power-domains (lcx, lmx) to active nominal corner (6)
		if (adspCmdDbFind(cdb, "lcx.lvl", addr) && adspRpmhVoteArc(rsc, addr, 6u)) ok |= 1u;
		if (adspCmdDbFind(cdb, "lmx.lvl", addr) && adspRpmhVoteArc(rsc, addr, 6u)) ok |= 2u;
		__atomic_store_n(&gArcVotesOk, ok, __ATOMIC_RELEASE);
	}
	if (cmap) cmap->release();
	if (rmap) rmap->release();
}

static uint32_t adspReadSmp2pState(uint8_t *part, uint32_t partSz) {
	uint32_t smpSz = 0;
	const uint8_t *smp = smemFindOrAllocItem(part, partSz, kSmemItemSmp2pIn, 0u, &smpSz);
	if (!smp || smpSz < 0x14u) return 0u;
	if (NuwaModemFat::rdLe32(smp) != 0x504D5324u) return 0u; // "$SMP"
	const uint16_t valid = NuwaModemFat::rdLe16(smp + 0x0Eu);
	const uint32_t n = (valid > 8u) ? 8u : valid;
	for (uint32_t i = 0; i < n; ++i) {
		const uint32_t off = 0x14u + i * 20u;
		if (off + 20u > smpSz) break;
		if (memcmp(smp + off, "slave-kernel", 12u) == 0) {
			return NuwaModemFat::rdLe32(smp + off + 16u);
		}
	}
	return 0u;
}

struct GlinkRing {
	volatile uint32_t *txTail = nullptr;
	volatile uint32_t *txHead = nullptr;
	volatile uint32_t *rxTail = nullptr;
	volatile uint32_t *rxHead = nullptr;
	volatile uint8_t  *txFifo = nullptr;
	volatile uint8_t  *rxFifo = nullptr;
	volatile uint32_t *ipccVa = nullptr;
	uint32_t txSize = 0, rxSize = 0;
	uint32_t remoteCid = 0, remoteIid = 0, remoteIidSize = 0;
	uint32_t gprRemoteCid = 0, gprRemoteIid = 0;
	uint32_t gprIids[32] = {};
	uint32_t gprIidHead = 0, gprIidTail = 0;
	uint32_t gprBigIid = 0, gprBigIidSize = 0;
	bool gprBigIidAvail = false;
	uint32_t lastBasicTok = 0, lastBasicOp = 0, lastBasicSt = 0xFFFFFFFFu;
	uint32_t lastMapHandle = 0;
	uint32_t dataDoneCnt = 0;
	uint32_t readDoneCnt = 0;
	uint32_t lastRdAddrLsw = 0, lastRdBytes = 0, lastRdOffset = 0;
	uint32_t nextLocalIid = 10u;
	bool versionDone = false;
	bool openSent = false;
	bool openDone = false;
	bool gprOpenSent = false;
	bool gprOpenDone = false;

	void gprPushIid(uint32_t iid) {
		if (!iid) return;
		const uint32_t next = (gprIidHead + 1u) & 31u;
		if (next != gprIidTail) {
			gprIids[gprIidHead] = iid;
			gprIidHead = next;
		}
		gprRemoteIid = iid;
		__atomic_store_n(&gGprRemoteIid, iid, __ATOMIC_RELEASE);
	}
	uint32_t gprPopIid() {
		if (gprIidTail == gprIidHead) return 0u;
		const uint32_t iid = gprIids[gprIidTail];
		gprIidTail = (gprIidTail + 1u) & 31u;
		return iid;
	}

	void ringDoorbell() {
		__asm__ volatile("dsb sy" ::: "memory");
		ipccVa[kIpccSendDoorbell / 4u] = (kIpccClientAdsp << 16) | kIpccSigGlink;
		__asm__ volatile("dsb sy" ::: "memory");
	}

	uint32_t rxAvail() const {
		const uint32_t h = *rxHead, t = *rxTail;
		if (h >= rxSize || t >= rxSize) return 0u;
		return (h >= t) ? (h - t) : (rxSize - t + h);
	}

	void rxCopy(void *dst, uint32_t off, uint32_t len) const {
		uint32_t pos = (*rxTail + off) % rxSize;
		uint8_t *out = static_cast<uint8_t *>(dst);
		for (uint32_t i = 0; i < len; ++i) {
			out[i] = rxFifo[pos];
			if (++pos == rxSize) pos = 0;
		}
	}

	void rxAdvance(uint32_t len) {
		const uint32_t aligned = (len + 7u) & ~7u;
		*rxTail = (*rxTail + aligned) % rxSize;
		__asm__ volatile("dsb sy" ::: "memory");
	}

	void txWrite(const void *hdr, uint32_t hdrLen, const void *body, uint32_t bodyLen) {
		const uint32_t total = (hdrLen + bodyLen + 7u) & ~7u;
		uint32_t pos = *txHead;
		const uint8_t *h = static_cast<const uint8_t *>(hdr);
		const uint8_t *b = static_cast<const uint8_t *>(body);
		for (uint32_t i = 0; i < total; ++i) {
			uint8_t v = 0;
			if (i < hdrLen) v = h[i];
			else if (i < hdrLen + bodyLen) v = b[i - hdrLen];
			txFifo[pos] = v;
			if (++pos == txSize) pos = 0;
		}
		__asm__ volatile("dsb sy" ::: "memory");
		*txHead = pos;
		ringDoorbell();
	}

	void sendCmd(uint16_t cmd, uint16_t p1, uint32_t p2, const void *extra = nullptr, uint32_t extraLen = 0) {
		uint8_t h[8];
		h[0] = uint8_t(cmd); h[1] = uint8_t(cmd >> 8);
		h[2] = uint8_t(p1);  h[3] = uint8_t(p1 >> 8);
		h[4] = uint8_t(p2);  h[5] = uint8_t(p2 >> 8);
		h[6] = uint8_t(p2 >> 16); h[7] = uint8_t(p2 >> 24);
		txWrite(h, 8u, extra, extraLen);
	}

	// Process incoming GLINK packets; if a TX_DATA payload arrives, copies it to outPayload.
	bool pollOnce(uint8_t *outPayload, uint32_t maxPayload, uint32_t *outLen) {
		if (outLen) *outLen = 0;
		if (rxAvail() < 8u) return false;
		uint8_t h[8];
		rxCopy(h, 0, 8u);
		const uint16_t cmd = NuwaModemFat::rdLe16(h);
		const uint16_t p1  = NuwaModemFat::rdLe16(h + 2);
		const uint32_t p2  = NuwaModemFat::rdLe32(h + 4);
		if (cmd == kGlinkCmdVersion) {
			rxAdvance(8u);
			sendCmd(kGlinkCmdVersionAck, p1, p2 & 0x0u);
			versionDone = true;
		} else if (cmd == kGlinkCmdVersionAck) {
			rxAdvance(8u);
			versionDone = true;
		} else if (cmd == kGlinkCmdOpen) {
			char cname[64] = {};
			if (p2 > rxSize - 8u) { rxAdvance(8u); return false; }
			const uint32_t nlen = p2 < sizeof(cname) - 1u ? p2 : sizeof(cname) - 1u;
			if (rxAvail() < 8u + ((p2 + 7u) & ~7u)) return false;
			rxCopy(cname, 8u, nlen);
			rxAdvance(8u + p2);
			gGlinkOpenCnt = gGlinkOpenCnt + 1u;
			strlcpy(gGlinkLastChan, cname, sizeof(gGlinkLastChan));
			if (strcmp(cname, "PMIC_RTR_ADSP_APPS") == 0) {
				remoteCid = p1;
				__atomic_store_n(&gGlinkRemoteCid, p1, __ATOMIC_RELEASE);
				sendCmd(kGlinkCmdOpenAck, p1, 0u);
				// Queue 2 RX intents (1024 B each) for ADSP responses on local cid=1
				uint8_t intent[8] = {};
				intent[0] = 0x00; intent[1] = 0x04;  // size = 1024
				intent[4] = 1u;                      // iid = 1
				sendCmd(kGlinkCmdIntent, 1u, 1u, intent, 8u);
				intent[4] = 2u;                      // iid = 2
				sendCmd(kGlinkCmdIntent, 1u, 1u, intent, 8u);
			} else if (strcmp(cname, "adsp_apps") == 0) {
				gprRemoteCid = p1;
				__atomic_store_n(&gGprRemoteCid, p1, __ATOMIC_RELEASE);
				sendCmd(kGlinkCmdOpenAck, p1, 0u);
			}
		} else if (cmd == kGlinkCmdOpenAck) {
			rxAdvance(8u);
			if (p1 == 1u) openDone = true;
			else if (p1 == 2u) {
				gprOpenDone = true;
				// Queue 2 RX intents (1024 B each) AFTER lcid=2 is officially open
				uint8_t intent[8] = {};
				intent[0] = 0x00; intent[1] = 0x04;  // size = 1024
				intent[4] = 1u;                      // iid = 1
				sendCmd(kGlinkCmdIntent, 2u, 1u, intent, 8u);
				intent[4] = 2u;                      // iid = 2
				sendCmd(kGlinkCmdIntent, 2u, 1u, intent, 8u);
			}
		} else if (cmd == kGlinkCmdIntent) {
			const uint32_t cnt = p2;
			if (cnt > (rxSize - 8u) / 8u) { rxAdvance(8u); return false; }
			if (rxAvail() < 8u + cnt * 8u) return false;
			if (cnt > 0u && p1 == remoteCid) {
				uint8_t rec[8];
				rxCopy(rec, 8u, 8u);
				remoteIidSize = NuwaModemFat::rdLe32(rec);
				remoteIid = NuwaModemFat::rdLe32(rec + 4);
				__atomic_store_n(&gGlinkRemoteIid, remoteIid, __ATOMIC_RELEASE);
			} else if (cnt > 0u && gprRemoteCid != 0u && p1 == gprRemoteCid) {
				const uint32_t n = (cnt > 24u) ? 24u : cnt;
				for (uint32_t k = 0; k < n; ++k) {
					uint8_t rec[8];
					rxCopy(rec, 8u + k * 8u, 8u);
					const uint32_t rsz = NuwaModemFat::rdLe32(rec);
					const uint32_t riid = NuwaModemFat::rdLe32(rec + 4);
					if (rsz >= 1024u) {
						gprBigIid = riid;
						gprBigIidSize = rsz;
						gprBigIidAvail = true;
					} else {
						gprPushIid(riid);
					}
				}
			}
			rxAdvance(8u + cnt * 8u);
		} else if (cmd == kGlinkCmdRxIntentReq) {
			rxAdvance(8u);
			// Advertise a fresh local RX intent BEFORE granting RxIntentAck (per qcom_glink_native.c)
			const uint16_t lcid = (gprRemoteCid != 0u && p1 == gprRemoteCid) ? 2u : 1u;
			const uint32_t sz = (p2 > 1024u && p2 <= 4096u) ? p2 : 1024u;
			const uint32_t iid = nextLocalIid++;
			uint8_t intent[8] = {};
			intent[0] = uint8_t(sz); intent[1] = uint8_t(sz >> 8);
			intent[2] = uint8_t(sz >> 16); intent[3] = uint8_t(sz >> 24);
			intent[4] = uint8_t(iid); intent[5] = uint8_t(iid >> 8);
			intent[6] = uint8_t(iid >> 16); intent[7] = uint8_t(iid >> 24);
			sendCmd(kGlinkCmdIntent, lcid, 1u, intent, 8u);
			sendCmd(kGlinkCmdRxIntentAck, p1, 1u);
		} else if (cmd == kGlinkCmdRxDone || cmd == kGlinkCmdRxDoneReuse) {
			rxAdvance(8u);
			if (cmd == kGlinkCmdRxDoneReuse && gprRemoteCid != 0u && p1 == gprRemoteCid) {
				if (gprBigIid != 0u && p2 == gprBigIid) {
					gprBigIidAvail = true;
				} else {
					gprPushIid(p2);
				}
			}
		} else if (cmd == kGlinkCmdTxData) {
			if (rxAvail() < 16u) return false;
			uint8_t dh[8];
			rxCopy(dh, 8u, 8u);
			const uint32_t chunkSize = NuwaModemFat::rdLe32(dh);
			if (chunkSize > rxSize - 16u) { rxAdvance(16u); return false; }
			const uint32_t total = 16u + ((chunkSize + 7u) & ~7u);
			if (rxAvail() < total) return false;
			if (outPayload && chunkSize <= maxPayload) {
				rxCopy(outPayload, 16u, chunkSize);
				if (outLen) *outLen = chunkSize;
			}
			// Always capture asynchronous AudioReach GPR responses arriving on adsp_apps (p1 == gprRemoteCid)
			if (gprRemoteCid != 0u && p1 == gprRemoteCid && chunkSize >= 24u) {
				uint8_t gbuf[64] = {};
				const uint32_t clen = (chunkSize < sizeof(gbuf)) ? chunkSize : static_cast<uint32_t>(sizeof(gbuf));
				rxCopy(gbuf, 16u, clen);
				const uint32_t tok = NuwaModemFat::rdLe32(gbuf + 16u);
				const uint32_t op = NuwaModemFat::rdLe32(gbuf + 20u);
				if (op == 0x02001007u && clen >= 28u) {
					__atomic_store_n(&gSpfRspOp, op, __ATOMIC_RELEASE);
					__atomic_store_n(&gSpfState, NuwaModemFat::rdLe32(gbuf + 24u), __ATOMIC_RELEASE);
				} else if (op == 0x02001002u) { // PRM_CMD_RSP_REQUEST_HW_RSC
					if (tok >= 1u && tok <= 8u) {
						__atomic_fetch_or(&gPrmAckMask, 1u << (tok - 1u), __ATOMIC_RELEASE);
					}
				} else if (op == 0x02001005u && clen >= 32u) { // GPR_IBASIC_RSP_RESULT
					lastBasicTok = tok;
					lastBasicOp  = NuwaModemFat::rdLe32(gbuf + 24u);
					lastBasicSt  = NuwaModemFat::rdLe32(gbuf + 28u);
					if (lastBasicOp == 0x01001021u) {
						__atomic_store_n(&gSpfRspOp, op, __ATOMIC_RELEASE);
						__atomic_store_n(&gSpfState, lastBasicSt | 0x80000000u, __ATOMIC_RELEASE);
					}
				} else if (op == 0x02001001u && clen >= 28u) { // APM_CMD_RSP_SHARED_MEM_MAP_REGIONS
					lastMapHandle = NuwaModemFat::rdLe32(gbuf + 24u);
				} else if (op == 0x05001004u) { // DATA_CMD_RSP_WR_SH_MEM_EP_DATA_BUFFER_DONE_V2
					dataDoneCnt++;
				} else if (op == 0x05001005u && clen >= 48u) { // DATA_CMD_RSP_RD_SH_MEM_EP_DATA_BUFFER_DONE_V2
					lastRdAddrLsw = NuwaModemFat::rdLe32(gbuf + 28u);
					lastRdBytes   = NuwaModemFat::rdLe32(gbuf + 40u);
					lastRdOffset  = NuwaModemFat::rdLe32(gbuf + 44u);
					readDoneCnt++;
				}
			}
			rxAdvance(16u + chunkSize);
			// Re-arm RX intent with reuse on the matching local channel ID (1=PMIC_RTR, 2=adsp_apps)
			const uint16_t rxLcid = (gprRemoteCid != 0u && p1 == gprRemoteCid) ? 2u : 1u;
			sendCmd(kGlinkCmdRxDoneReuse, rxLcid, p2);
			return (outLen && *outLen > 0u);
		} else if (cmd == kGlinkCmdClose) {
			rxAdvance(8u);
			sendCmd(kGlinkCmdCloseAck, p1, 0u);
		} else {
			rxAdvance(8u);
		}
		return false;
	}

	bool queryBattmgrProp(uint32_t opcode, uint32_t propId, uint32_t *outVal) {
		if (!openDone || !remoteIid) return false;
		uint32_t req[6] = {kPmicOwnerBattmgr, kPmicTypeReqResp, opcode, 0u, propId, 0u};
		uint32_t txHdr[4] = {
			(static_cast<uint32_t>(1u) << 16) | kGlinkCmdTxData,
			remoteIid,
			sizeof(req),
			0u
		};
		txWrite(txHdr, sizeof(txHdr), req, sizeof(req));
		uint8_t rxBuf[128];
		for (unsigned t = 0; t < 200u; ++t) {
			uint32_t rxLen = 0;
			if (pollOnce(rxBuf, sizeof(rxBuf), &rxLen) && rxLen >= 24u) {
				const uint32_t rOwner = NuwaModemFat::rdLe32(rxBuf + 0);
				const uint32_t rOp    = NuwaModemFat::rdLe32(rxBuf + 8);
				const uint32_t rProp  = NuwaModemFat::rdLe32(rxBuf + 12);
				const uint32_t rVal   = NuwaModemFat::rdLe32(rxBuf + 16);
				const uint32_t rRes   = NuwaModemFat::rdLe32(rxBuf + 20);
				if (rOwner == kPmicOwnerBattmgr && rOp == opcode && rProp == propId && rRes == 0u) {
					*outVal = rVal;
					return true;
				}
			}
			IODelay(1000);
		}
		return false;
	}

	bool setBattmgrProp(uint32_t opcode, uint32_t propId, uint32_t val) {
		if (!openDone || !remoteIid) return false;
		uint32_t req[6] = {kPmicOwnerBattmgr, kPmicTypeReqResp, opcode, 0u, propId, val};
		uint32_t txHdr[4] = {
			(static_cast<uint32_t>(1u) << 16) | kGlinkCmdTxData,
			remoteIid,
			sizeof(req),
			0u
		};
		txWrite(txHdr, sizeof(txHdr), req, sizeof(req));
		uint8_t rxBuf[128];
		for (unsigned t = 0; t < 150u; ++t) {
			uint32_t rxLen = 0;
			if (pollOnce(rxBuf, sizeof(rxBuf), &rxLen) && rxLen >= 24u) {
				const uint32_t rOwner = NuwaModemFat::rdLe32(rxBuf + 0);
				const uint32_t rOp    = NuwaModemFat::rdLe32(rxBuf + 8);
				const uint32_t rProp  = NuwaModemFat::rdLe32(rxBuf + 12);
				const uint32_t rRes   = NuwaModemFat::rdLe32(rxBuf + 20);
				if (rOwner == kPmicOwnerBattmgr && rOp == opcode && rProp == propId) {
					return (rRes == 0u);
				}
			}
			IODelay(1000);
		}
		return false;
	}

	bool exchangeBattmgrRaw(const uint8_t *req, uint32_t reqLen, uint8_t *rxBuf, uint32_t rxCap, uint32_t *outLen) {
		if (!openDone || !remoteIid || !req || reqLen == 0u || !rxBuf || !outLen) return false;
		uint32_t txHdr[4] = {
			(static_cast<uint32_t>(1u) << 16) | kGlinkCmdTxData,
			remoteIid,
			reqLen,
			0u
		};
		txWrite(txHdr, sizeof(txHdr), req, reqLen);
		for (unsigned t = 0; t < 150u; ++t) {
			uint32_t rxLen = 0;
			if (pollOnce(rxBuf, rxCap, &rxLen) && rxLen >= 16u) {
				if (NuwaModemFat::rdLe32(rxBuf + 0) == kPmicOwnerBattmgr) {
					*outLen = rxLen;
					return true;
				}
			}
			IODelay(1000);
		}
		return false;
	}

	bool querySpfState(uint32_t *outState, uint32_t *outOp) {
		if (!gprOpenDone) return false;
		const uint32_t iid = gprPopIid();
		if (!iid) return false;
		// Standard 24-byte Qualcomm AudioReach GPR header (include/linux/soc/qcom/apr.h):
		// w0: version=0 | hdr_size=6 (6*4=24B) << 4 | pkt_size=24 << 8
		// w1: dest_domain=2 (GPR_DOMAIN_ID_ADSP) | src_domain=3 (GPR_DOMAIN_ID_APPS) << 8
		// w2: src_port=1 (APM client), w3: dest_port=1 (APM_MODULE_INSTANCE_ID), w4: token=1, w5: APM_CMD_GET_SPF_STATE
		uint32_t pkt[6] = {
			(24u << 8) | (6u << 4) | 0u,
			(3u << 8) | 2u,
			1u,
			1u,
			1u,
			0x01001021u
		};
		uint32_t txHdr[4] = {
			(static_cast<uint32_t>(2u) << 16) | kGlinkCmdTxData,
			iid,
			sizeof(pkt),
			0u
		};
		txWrite(txHdr, sizeof(txHdr), pkt, sizeof(pkt));
		uint8_t rxBuf[128];
		for (unsigned t = 0; t < 400u; ++t) {
			uint32_t rxLen = 0;
			if (pollOnce(rxBuf, sizeof(rxBuf), &rxLen) && rxLen >= 24u) {
				const uint32_t rOp = NuwaModemFat::rdLe32(rxBuf + 20);
				if (outOp) *outOp = rOp;
				if (rOp == 0x02001007u && rxLen >= 28u) { // APM_CMD_RSP_GET_SPF_STATE
					if (outState) *outState = NuwaModemFat::rdLe32(rxBuf + 24);
					return true;
				}
				if (rOp == 0x02001005u && rxLen >= 32u) { // GPR_IBASIC_RSP_RESULT
					if (outState) *outState = NuwaModemFat::rdLe32(rxBuf + 28) | 0x80000000u;
					return false;
				}
			}
			IODelay(1000);
		}
		return false;
	}

	bool sendPrmVote(uint32_t token, uint32_t paramId, const uint32_t *payloadWords, uint32_t nWords) {
		if (!gprOpenDone || nWords > 6u) return false;
		const uint32_t iid = gprPopIid();
		if (!iid) return false;
		// GPR header (24B) + apm_cmd_header (16B) + apm_module_param_data (16B) + payload
		const uint32_t paramBytes = nWords * 4u;
		const uint32_t apmPayloadBytes = 16u + paramBytes;
		const uint32_t pktBytes = 24u + 16u + apmPayloadBytes;
		uint32_t pkt[20] = {};
		// struct gpr_hdr
		pkt[0] = (pktBytes << 8) | (6u << 4) | 0u;
		pkt[1] = (3u << 8) | 2u;       // APPS(3) -> ADSP(2)
		pkt[2] = 2u;                   // src_port = PRM client (2)
		pkt[3] = 2u;                   // dest_port = PRM_MODULE_INSTANCE_ID (2)
		pkt[4] = token;
		pkt[5] = 0x0100100Fu;          // PRM_CMD_REQUEST_HW_RSC
		// struct apm_cmd_header (4 words)
		pkt[6] = 0u; pkt[7] = 0u; pkt[8] = 0u; pkt[9] = apmPayloadBytes;
		// struct apm_module_param_data (4 words)
		pkt[10] = 2u;                  // PRM_MODULE_INSTANCE_ID
		pkt[11] = paramId;
		pkt[12] = paramBytes;
		pkt[13] = 0u;
		for (uint32_t i = 0; i < nWords; ++i) pkt[14u + i] = payloadWords[i];
		uint32_t txHdr[4] = {
			(static_cast<uint32_t>(2u) << 16) | kGlinkCmdTxData,
			iid,
			pktBytes,
			0u
		};
		txWrite(txHdr, sizeof(txHdr), pkt, pktBytes);
		uint8_t rxBuf[128];
		for (unsigned t = 0; t < 300u; ++t) {
			uint32_t rxLen = 0;
			(void)pollOnce(rxBuf, sizeof(rxBuf), &rxLen);
			if (__atomic_load_n(&gPrmAckMask, __ATOMIC_ACQUIRE) & (1u << (token - 1u))) {
				return true;
			}
			IODelay(1000);
		}
		return false;
	}

	bool sendGpr(uint32_t srcPort, uint32_t dstPort, uint32_t token, uint32_t opcode,
	             const void *payload, uint32_t payloadBytes) {
		if (!gprOpenDone || payloadBytes > 600u) return false;
		const uint32_t pktBytes = 24u + payloadBytes;
		uint32_t iid = 0u;
		for (unsigned w = 0; w < 100u && iid == 0u; ++w) {
			if (pktBytes > 128u) {
				if (gprBigIidAvail && gprBigIidSize >= pktBytes) {
					iid = gprBigIid;
					gprBigIidAvail = false;
					break;
				}
			} else {
				iid = gprPopIid();
				if (iid != 0u) break;
			}
			(void)pollOnce(nullptr, 0, nullptr);
			IODelay(1000);
		}
		if (!iid) return false;
		uint8_t pkt[640] = {};
		const uint32_t hdr[6] = {
			(pktBytes << 8) | (6u << 4) | 0u,
			(3u << 8) | 2u,
			srcPort,
			dstPort,
			token,
			opcode
		};
		memcpy(pkt, hdr, 24u);
		if (payload && payloadBytes > 0u) memcpy(pkt + 24u, payload, payloadBytes);
		uint32_t txHdr[4] = {
			(static_cast<uint32_t>(2u) << 16) | kGlinkCmdTxData,
			iid,
			pktBytes,
			0u
		};
		txWrite(txHdr, sizeof(txHdr), pkt, pktBytes);
		return true;
	}

	bool waitBasicRsp(uint32_t expectTok, uint32_t *outSt, unsigned timeoutMs = 400u) {
		for (unsigned t = 0; t < timeoutMs; ++t) {
			for (unsigned d = 0; d < 8u && rxAvail() >= 8u; ++d) {
				(void)pollOnce(nullptr, 0, nullptr);
			}
			if (lastBasicTok == expectTok) {
				if (outSt) *outSt = lastBasicSt;
				return true;
			}
			IODelay(1000);
		}
		return false;
	}

	void saveRingSnap() const {
		if (txTail) __atomic_store_n(&gGlinkRingSnap[0], *txTail, __ATOMIC_RELAXED);
		if (txHead) __atomic_store_n(&gGlinkRingSnap[1], *txHead, __ATOMIC_RELAXED);
		if (rxTail) __atomic_store_n(&gGlinkRingSnap[2], *rxTail, __ATOMIC_RELAXED);
		if (rxHead) __atomic_store_n(&gGlinkRingSnap[3], *rxHead, __ATOMIC_RELAXED);
	}
};

// ---- Stage 2 AudioReach Secondary MI2S 750 Hz Test Tone (Dual CS35L41) ----
// Follows verified SM8550 two-graph topology (BSD-2-Clause-Patent):
//   Speaker device graph (SG 0x4005, CONTAINER_GC 0x0B001001, I2S_SINK 0x6051)
//   Playback stream graph (SG 0x4001, WR_SHMEM 0x6001 -> PCM_DEC 0x6002 -> PCM_CNV 0x6003 -> 0x6051)
static uint32_t adspSmmuRd(uintptr_t base, uint32_t off) {
	uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + off);
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}
static void adspSmmuWr(uintptr_t base, uint32_t off, uint32_t v) {
	__asm__ volatile("dmb st" ::: "memory");
	*reinterpret_cast<volatile uint32_t *>(base + off) = v;
	__asm__ volatile("dsb sy" ::: "memory");
}

static void adspSmmuEnableBypass(uintptr_t smmu, uint16_t sid) {
	const uint32_t idr0 = adspSmmuRd(smmu, 0x20u);
	const uint32_t idr1 = adspSmmuRd(smmu, 0x24u);
	const uint32_t numSmg = idr0 & 0xFFu;
	const uint32_t banks  = idr1 & 0xFFu;
	const uint32_t pages  = 1u << (((idr1 >> 28) & 7u) + 1u);
	if (numSmg == 0u || numSmg > 128u || banks < 2u || banks > 128u || (pages + banks) * 4096u > 0xD0000u) return;
	const uint32_t bank = banks - 1u;
	const uint32_t cbOff = (pages + bank) * 4096u;
	// Verify shared bypass context bank (banks - 1) is NOT translating (SCTLR.M == 0)
	if (adspSmmuRd(smmu, cbOff) & 1u) return;
	if (adspSmmuRd(smmu, 0x1000u + 4u * bank) != 0x10000u || (adspSmmuRd(smmu, 0x1800u + 4u * bank) & 1u) == 0u) {
		adspSmmuWr(smmu, cbOff, 0u);
		adspSmmuWr(smmu, 0x1800u + 4u * bank, 1u);
		adspSmmuWr(smmu, 0x1000u + 4u * bank, 0x10000u);
	}
	const bool hasExids = ((idr0 >> 8) & 1u) != 0u;
	uint32_t freeSlot = numSmg;
	for (uint32_t i = 0; i < numSmg; ++i) {
		const uint32_t smr  = adspSmmuRd(smmu, 0x800u + i * 4u);
		const uint32_t s2cr = adspSmmuRd(smmu, 0xC00u + i * 4u);
		const bool valid = hasExids ? ((s2cr & (1u << 10)) != 0u) : ((smr & 0x80000000u) != 0u);
		if (valid) {
			if ((smr & 0x7FFFu) == sid) return; // already mapped
			continue;
		}
		if (freeSlot == numSmg) freeSlot = i;
	}
	if (freeSlot >= numSmg) return;
	const uint32_t smrOff  = 0x800u + freeSlot * 4u;
	const uint32_t s2crOff = 0xC00u + freeSlot * 4u;
	// QCOM SMMU quirk: S2CR TYPE=BYPASS reads back as FAULT; bind with TYPE=TRANSLATE to bypass CB (banks - 1).
	adspSmmuWr(smmu, s2crOff, 0x00020000u);
	adspSmmuWr(smmu, smrOff, (hasExids ? 0u : 0x80000000u) | static_cast<uint32_t>(sid));
	adspSmmuWr(smmu, s2crOff, bank | (hasExids ? (1u << 10) : 0u));
}

struct ArW {
	uint8_t *p;
	uint32_t n, cap;
	bool bad;
	void put8(uint32_t v) { if (n + 1u > cap) { bad = true; return; } p[n++] = static_cast<uint8_t>(v); }
	void put16(uint32_t v) { put8(v); put8(v >> 8); }
	void put32(uint32_t v) { put16(v); put16(v >> 16); }
	void set32(uint32_t at, uint32_t v) {
		if (at + 4u <= n) {
			p[at] = static_cast<uint8_t>(v); p[at + 1u] = static_cast<uint8_t>(v >> 8);
			p[at + 2u] = static_cast<uint8_t>(v >> 16); p[at + 3u] = static_cast<uint8_t>(v >> 24);
		}
	}
	void padTo(uint32_t end) { while (!bad && n < end) put8(0u); }
	uint32_t cmdStart() { uint32_t at = n; put32(0); put32(0); put32(0); put32(0); return at; }
	void cmdEnd(uint32_t at) { set32(at + 12u, n - at - 16u); }
	uint32_t paramStart(uint32_t iid, uint32_t pid) {
		uint32_t at = n; put32(iid); put32(pid); put32(0); put32(0); return at;
	}
	void paramEnd(uint32_t at) {
		const uint32_t aligned = ((n - at) + 7u) & ~7u;
		padTo(at + aligned);
		set32(at + 8u, n - at - 16u);
	}
};

static void runSpeakerToneTest(GlinkRing &glink) {

	constexpr uint32_t kSgPlay   = 0x4001u, kSgSpk = 0x4005u;
	constexpr uint32_t kIidShmem = 0x6001u, kIidDec = 0x6002u, kIidCnv = 0x6003u, kIidI2s = 0x6051u;
	constexpr uint32_t kContGc   = 0x0B001001u;
	constexpr uint32_t kClientPort = 0x2001u;
	constexpr uint32_t kBufPhys  = 0xD0000000u;
	constexpr uint32_t kBufSize  = 65536u;
	constexpr uint32_t kPeriodBytes  = 1920u; // 480 frames * 2 ch * 2 B
	constexpr uint32_t kPeriodStride = 2048u;

	// 0. Program apps-smmu EXIDS-aware pass-through bypass for audio streams 0x1001/0x1081/0x1061
	__atomic_store_n(&gToneStage, 1u, __ATOMIC_RELEASE);
	{
		IODeviceMemory *sm = IODeviceMemory::withRange(0x15000000ULL, 0xD0000ULL);
		IOMemoryMap *smap = sm ? sm->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (sm) sm->release();
		if (smap) {
			{
				AppsSmmuLock smmuLock;
				const uintptr_t sva = static_cast<uintptr_t>(smap->getVirtualAddress());
				static constexpr uint16_t kStreams[3] = { 0x1001u, 0x1081u, 0x1061u };
				for (unsigned i = 0; i < 3u; ++i) {
					adspSmmuEnableBypass(sva, kStreams[i]);
				}
			}
			smap->release();
		}
	}

	// 1. Mux TLMM gpio121..124 (Secondary MI2S: sck, din, ws, dout/I2S_SD1) to func=1, 8mA.
	// CRITICAL: Do NOT set EGPIO_ENABLE (bit 12) — LPASS must retain ownership of I2S pins
	// (exact match to AudioProbe.cpp:382). Setting bit 12 disconnects LPASS BCLK/WS/SD1!
	{
		IODeviceMemory *tm = IODeviceMemory::withRange(0x0F100000ULL, 0x00080000ULL);
		IOMemoryMap *tmap = tm ? tm->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (tm) tm->release();
		if (tmap) {
			const uintptr_t tva = static_cast<uintptr_t>(tmap->getVirtualAddress());
			for (uint32_t g = 121u; g <= 124u; ++g) {
				const uint32_t off = g * 0x1000u;
				*reinterpret_cast<volatile uint32_t *>(tva + off) = (1u << 2) | (3u << 6);
			}
			__asm__ volatile("dsb sy" ::: "memory");
			tmap->release();
		}
	}

	// 2. Request 4 KiB remote intent on adsp_apps (lcid=2) for APM_CMD_GRAPH_OPEN
	if (!glink.gprBigIidAvail) {
		glink.sendCmd(kGlinkCmdRxIntentReq, 2u, 4096u);
		for (unsigned t = 0; t < 500u && !glink.gprBigIidAvail; ++t) {
			(void)glink.pollOnce(nullptr, 0, nullptr);
			IODelay(1000);
		}
	}
	if (!glink.gprBigIidAvail) {
		__atomic_store_n(&gToneErr, 0xE001u, __ATOMIC_RELEASE);
		return;
	}

	// 3. PRM vote SEC_MI2S_IBIT (0x102) @ 1,536,000 Hz (48 kHz 16-bit stereo I2S)
	__atomic_store_n(&gToneStage, 2u, __ATOMIC_RELEASE);
	const uint32_t secClk1[5] = { 1u, 0x102u, 1536000u, 1u, 0u };
	if (!glink.sendPrmVote(5u, 0x0800102Cu, secClk1, 5u)) {
		const uint32_t secClk5[5] = { 1u, 0x102u, 1536000u, 5u, 0u };
		if (!glink.sendPrmVote(6u, 0x0800102Cu, secClk5, 5u)) {
			__atomic_store_n(&gToneErr, 0xE002u, __ATOMIC_RELEASE);
			return;
		}
	}

	uint8_t buf[512];
	uint32_t st = 0xFFFFFFFFu;
	auto sendAndWait = [&](uint32_t dst, uint32_t tok, uint32_t op, uint32_t len, uint32_t errCode) -> bool {
		if (!glink.sendGpr(kClientPort, dst, tok, op, buf, len) ||
		    !glink.waitBasicRsp(tok, &st) || st != 0u) {
			__atomic_store_n(&gToneErr, st ? st : errCode, __ATOMIC_RELEASE);
			return false;
		}
		return true;
	};

	// 4a. Open Speaker Device Graph (SG 0x4005, DIR_TX=1, I2S_SINK 0x6051)
	__atomic_store_n(&gToneStage, 3u, __ATOMIC_RELEASE);
	{
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		uint32_t at = w.paramStart(1u, 0x08001001u); // SG_CONFIG
		w.put32(1); w.put32(kSgSpk); w.put32(3);
		w.put32(0x0800100Eu); w.put32(4); w.put32(2); // PERF_LOW_LATENCY
		w.put32(0x0800100Fu); w.put32(4); w.put32(1); // DIR_TX
		w.put32(0x08001010u); w.put32(4); w.put32(1); // SCENARIO_PLAYBACK
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001000u); // CONTAINER_CONFIG
		w.put32(1); w.put32(kSgSpk); w.put32(4);
		w.put32(0x08001011u); w.put32(8); w.put32(1); w.put32(kContGc);
		w.put32(0x08001012u); w.put32(4); w.put32(1);    // POS_STREAM
		w.put32(0x08001013u); w.put32(4); w.put32(8192);
		w.put32(0x08001014u); w.put32(4); w.put32(2);    // DOMAIN_ADSP
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001002u); // MODULE_LIST
		w.put32(1); w.put32(kSgSpk); w.put32(kSgSpk); w.put32(1);
		w.put32(0x0700100Au); w.put32(kIidI2s);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001003u); // MODULE_PROP
		w.put32(1);
		w.put32(kIidI2s); w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(0);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001004u); // MODULE_CONN (0 links)
		w.put32(0);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		if (w.bad || !sendAndWait(1u, 0x101u, 0x01001000u, w.n, 0xE003u)) return;
	}

	// 4b. Configure Speaker Device (LPAIF=0, SECONDARY=1, I2S_SD1=2, WS_INTERNAL=1, 48k/16b/2ch, fsf=1)
	__atomic_store_n(&gToneStage, 4u, __ATOMIC_RELEASE);
	{
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		uint32_t at = w.paramStart(kIidI2s, 0x08001019u); // PARAM_I2S_INTF
		w.put32(0); w.put32(1); w.put16(2); w.put16(1);
		w.paramEnd(at);
		at = w.paramStart(kIidI2s, 0x08001017u); // PARAM_HW_EP_MF
		w.put32(48000); w.put16(16); w.put16(2); w.put32(1);
		w.paramEnd(at);
		at = w.paramStart(kIidI2s, 0x08001018u); // PARAM_FRAME_SIZE_FACTOR
		w.put32(1);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		if (w.bad || !sendAndWait(1u, 0x102u, 0x01001006u, w.n, 0xE004u)) return;
	}

	// 5a. Open Playback Stream Graph (SG 0x4001: WR_SHMEM -> PCM_DEC -> PCM_CNV -> I2S_SINK 0x6051)
	__atomic_store_n(&gToneStage, 5u, __ATOMIC_RELEASE);
	{
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		uint32_t at = w.paramStart(1u, 0x08001001u); // SG_CONFIG
		w.put32(1); w.put32(kSgPlay); w.put32(3);
		w.put32(0x0800100Eu); w.put32(4); w.put32(2); // PERF_LOW_LATENCY
		w.put32(0x0800100Fu); w.put32(4); w.put32(2); // DIR_RX
		w.put32(0x08001010u); w.put32(4); w.put32(1); // SCENARIO_PLAYBACK
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001000u); // CONTAINER_CONFIG
		w.put32(1); w.put32(kSgPlay); w.put32(4);
		w.put32(0x08001011u); w.put32(8); w.put32(1); w.put32(kContGc);
		w.put32(0x08001012u); w.put32(4); w.put32(1); // POS_STREAM
		w.put32(0x08001013u); w.put32(4); w.put32(8192);
		w.put32(0x08001014u); w.put32(4); w.put32(2); // DOMAIN_ADSP
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001002u); // MODULE_LIST
		w.put32(1); w.put32(kSgPlay); w.put32(kSgPlay); w.put32(3);
		w.put32(0x07001000u); w.put32(kIidShmem);
		w.put32(0x07001005u); w.put32(kIidDec);
		w.put32(0x07001003u); w.put32(kIidCnv);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001003u); // MODULE_PROP
		w.put32(3);
		w.put32(kIidShmem); w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(0); w.put32(1);
		w.put32(kIidDec);   w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(1);
		w.put32(kIidCnv);   w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(1);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001004u); // MODULE_CONN
		w.put32(3);
		w.put32(kIidShmem); w.put32(1); w.put32(kIidDec); w.put32(2);
		w.put32(kIidDec);   w.put32(1); w.put32(kIidCnv); w.put32(2);
		w.put32(kIidCnv);   w.put32(1); w.put32(kIidI2s); w.put32(2);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		if (w.bad || !sendAndWait(1u, 0x103u, 0x01001000u, w.n, 0xE005u)) return;
	}

	// 5b. Configure Playback Stream (PCM_DEC INTERLEAVED + PCM_CNV DEINTERLEAVED_UNPACKED) + WR_SHMEM media format
	{
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		auto putPcmOut = [&](uint32_t iid, uint32_t interleave) {
			const uint32_t at = w.paramStart(iid, 0x08001008u); // PARAM_PCM_OUTPUT
			w.put32(1); w.put32(0x09001000u); w.put32(20u);
			w.put16(16); w.put16(1); w.put16(16); w.put16(15); w.put16(1); w.put16(interleave); w.put16(0);
			w.put16(2); w.put8(1); w.put8(2);
			w.paramEnd(at);
		};
		putPcmOut(kIidDec, 1u);
		putPcmOut(kIidCnv, 3u);
		w.cmdEnd(cmd);
		if (w.bad || !sendAndWait(1u, 0x104u, 0x01001006u, w.n, 0xE014u)) return;
	}
	{
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		const uint32_t at = w.paramStart(kIidShmem, 0x0800100Cu); // PARAM_MEDIA_FORMAT
		const uint32_t body = ((12u + 16u + 2u) + 7u) & ~7u;
		w.put32(1); w.put32(0x09001000u); w.put32(body + 16u - 12u);
		w.put32(48000); w.put16(16); w.put16(1); w.put16(16); w.put16(15); w.put16(1); w.put16(2);
		w.put8(1); w.put8(2);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		if (w.bad || !sendAndWait(kIidShmem, 0x105u, 0x01001006u, w.n, 0xE015u)) return;
	}

	// 6. Map 64 KiB low DRAM WC buffer at 0xD0000000 and fill 4 periods of 480-frame 750 Hz sine
	__atomic_store_n(&gToneStage, 6u, __ATOMIC_RELEASE);
	IODeviceMemory *bm = IODeviceMemory::withRange(kBufPhys, kBufSize);
	IOMemoryMap *bmap = bm ? bm->map(kIOMapAnywhere | kIOMapWriteCombineCache) : nullptr;
	if (bm) bm->release();
	if (!bmap) {
		__atomic_store_n(&gToneErr, 0xE006u, __ATOMIC_RELEASE);
		return;
	}
	static constexpr int16_t kSin64[64] = {
		    0,  1568,  3121,  4645,  6123,  7542,  8889, 10150,
		11314, 12368, 13303, 14111, 14782, 15311, 15692, 15923,
		16000, 15923, 15692, 15311, 14782, 14111, 13303, 12368,
		11314, 10150,  8889,  7542,  6123,  4645,  3121,  1568,
		    0, -1568, -3121, -4645, -6123, -7542, -8889,-10150,
		-11314,-12368,-13303,-14111,-14782,-15311,-15692,-15923,
		-16000,-15923,-15692,-15311,-14782,-14111,-13303,-12368,
		-11314,-10150, -8889, -7542, -6123, -4645, -3121, -1568
	};
	uint8_t *bva = reinterpret_cast<uint8_t *>(bmap->getVirtualAddress());
	uint32_t phase = 0u;
	for (uint32_t s = 0; s < 4u; ++s) {
		int16_t *pcm = reinterpret_cast<int16_t *>(bva + s * kPeriodStride);
		for (uint32_t f = 0; f < 480u; ++f) {
			const int16_t v = kSin64[phase & 63u];
			phase++;
			pcm[f * 2u + 0u] = v;
			pcm[f * 2u + 1u] = v;
		}
	}
	__asm__ volatile("dsb sy" ::: "memory");

	// 7. APM_CMD_SHARED_MEM_MAP_REGIONS (0x0100100C) with 16-byte trailing CMD_HEADER padding
	glink.lastMapHandle = 0u;
	{
		ArW w = { buf, 0u, sizeof(buf), false };
		w.put16(3); w.put16(1); w.put32(0);
		w.put32(kBufPhys); w.put32(1u); w.put32(kBufSize);
		w.padTo(w.n + 16u);
		if (w.bad || !glink.sendGpr(kClientPort, 1u, 0x106u, 0x0100100Cu, buf, w.n)) {
			bmap->release();
			__atomic_store_n(&gToneErr, 0xE007u, __ATOMIC_RELEASE);
			return;
		}
	}
	for (unsigned t = 0; t < 400u && glink.lastMapHandle == 0u; ++t) {
		(void)glink.pollOnce(nullptr, 0, nullptr);
		IODelay(1000);
	}
	const uint32_t mapH = glink.lastMapHandle;
	__atomic_store_n(&gToneMapH, mapH, __ATOMIC_RELEASE);
	if (!mapH) {
		bmap->release();
		__atomic_store_n(&gToneErr, 0xE008u, __ATOMIC_RELEASE);
		return;
	}

	// 8. PREPARE & START both subgraphs only when boot test tone is explicitly enabled (nuwa-audio-tone=1).
	// Default OFF now that dual CS35L41 hardware playback is verified audible; TLMM/PRM/SHMEM stay ready.
	uint32_t toneEn = 0u;
	(void)PE_parse_boot_argn("nuwa-audio-tone", &toneEn, sizeof(toneEn));
	auto graphCmd = [&](uint32_t op, uint32_t sg, uint32_t tok, uint32_t errCode) -> bool {
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		const uint32_t at = w.paramStart(1u, 0x08001005u);
		w.put32(1); w.put32(sg);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		return !w.bad && sendAndWait(1u, tok, op, w.n, errCode);
	};
	if (toneEn) {
		// Power up Dual CS35L41 BEFORE GRAPH_PREPARE/START (exact AudioProbe.cpp:668-669 order)
		uint32_t irq0 = 0u, irq1 = 0u;
		if (&nuwa_speaker_set_active != nullptr) {
			(void)nuwa_speaker_set_active(true, &irq0, &irq1);
		}
		__atomic_store_n(&gToneStage, 7u, __ATOMIC_RELEASE);
		if (!graphCmd(0x01001001u, kSgSpk,  0x107u, 0xE009u) ||
		    !graphCmd(0x01001001u, kSgPlay, 0x108u, 0xE019u)) {
			if (&nuwa_speaker_set_active != nullptr) (void)nuwa_speaker_set_active(false, &irq0, &irq1);
			bmap->release();
			return;
		}
		__atomic_store_n(&gToneStage, 8u, __ATOMIC_RELEASE);
		if (!graphCmd(0x01001002u, kSgSpk,  0x109u, 0xE00Au) ||
		    !graphCmd(0x01001002u, kSgPlay, 0x10Au, 0xE01Au)) {
			if (&nuwa_speaker_set_active != nullptr) (void)nuwa_speaker_set_active(false, &irq0, &irq1);
			bmap->release();
			return;
		}

		// 9. Queue 4 initial periods and feed 150 periods (~1.5 s)
		__atomic_store_n(&gToneStage, 9u, __ATOMIC_RELEASE);
		glink.dataDoneCnt = 0u;
		uint32_t sent = 0u;
		constexpr uint32_t kTotalPeriods = 150u;
		auto queuePeriod = [&](uint32_t idx) -> bool {
			const uint32_t slot = idx & 3u;
			ArW w = { buf, 0u, sizeof(buf), false };
			w.put32(kBufPhys + slot * kPeriodStride); w.put32(1u); w.put32(mapH); w.put32(kPeriodBytes);
			w.put32(0); w.put32(0); w.put32(0);
			w.put32(0); w.put32(0); w.put32(0); w.put32(0);
			return glink.sendGpr(kClientPort, kIidShmem, 0x200u + idx, 0x0400100Au, buf, w.n);
		};
		for (uint32_t i = 0; i < 4u; ++i) {
			if (queuePeriod(sent)) sent++;
		}
		bool midPolled = false;
		for (unsigned ms = 0; ms < 2200u && glink.dataDoneCnt < kTotalPeriods; ++ms) {
			for (unsigned d = 0; d < 16u && glink.rxAvail() >= 8u; ++d) {
				(void)glink.pollOnce(nullptr, 0, nullptr);
			}
			if (!midPolled && glink.dataDoneCnt >= 10u) {
				midPolled = true;
				if (&nuwa_speaker_poll_diag != nullptr) {
					nuwa_speaker_poll_diag();
				}
			}
			while (sent < kTotalPeriods && (sent - glink.dataDoneCnt) < 4u) {
				if (!queuePeriod(sent)) break;
				sent++;
			}
			if (sent >= kTotalPeriods && ms > 1800u) break;
			IOSleep(1);
		}
		if (&nuwa_speaker_set_active != nullptr) {
			(void)nuwa_speaker_set_active(false, &irq0, &irq1);
		}
		__atomic_store_n(&gToneSent, sent, __ATOMIC_RELEASE);
		__atomic_store_n(&gToneDone, glink.dataDoneCnt, __ATOMIC_RELEASE);

		// 10. STOP & CLOSE cleanly (stream first, then speaker device)
		(void)graphCmd(0x01001003u, kSgPlay, 0x10Bu, 0u);
		(void)graphCmd(0x01001003u, kSgSpk,  0x10Cu, 0u);
	}
	(void)graphCmd(0x01001004u, kSgPlay, 0x10Du, 0u);
	(void)graphCmd(0x01001004u, kSgSpk,  0x10Eu, 0u);
	__atomic_store_n(&gToneStage, 10u, __ATOMIC_RELEASE);

	// 11. Stage 2 WCD938x 48 kHz Mono Microphone PCM Capture (100 periods = 1.0 s)
	// Uses second half of 0xD0000000 (+32768) with existing mapH while WCD938x is enumerated.
	const uint32_t slv = __atomic_load_n(&gWcdSlvSt, __ATOMIC_ACQUIRE);
	if (slv & 0x3FFFCu) {
		uint8_t dev = 1u;
		while (dev < 11u && (((slv >> (2u * dev)) & 3u) == 0u)) ++dev;
		IODeviceMemory *swrM = IODeviceMemory::withRange(0x06D30000ULL, 0x6000ULL);
		IOMemoryMap *swrMap = swrM ? swrM->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (swrM) swrM->release();
		IODeviceMemory *txM = IODeviceMemory::withRange(0x06AE0000ULL, 0x1000ULL);
		IOMemoryMap *txMap = txM ? txM->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (txM) txM->release();
		if (swrMap && txMap && dev < 11u) {
			const uintptr_t m = static_cast<uintptr_t>(swrMap->getVirtualAddress());
			const uintptr_t tx = static_cast<uintptr_t>(txMap->getVirtualAddress());
			uint8_t cmdId = 0u;
			auto swrRd32 = [&](uint32_t off) -> uint32_t {
				uint32_t v = *reinterpret_cast<const volatile uint32_t *>(m + off);
				__asm__ volatile("dmb ld" ::: "memory");
				return v;
			};
			auto swrWr32 = [&](uint32_t off, uint32_t v) {
				__asm__ volatile("dmb st" ::: "memory");
				*reinterpret_cast<volatile uint32_t *>(m + off) = v;
				__asm__ volatile("dsb sy" ::: "memory");
			};
			auto nextId = [&]() -> uint8_t { cmdId = (cmdId < 14u) ? (cmdId + 1u) : 0u; return cmdId; };
			auto swrPack = [](uint8_t data, uint8_t d, uint8_t id, uint16_t reg) -> uint32_t {
				return static_cast<uint32_t>(reg) | (static_cast<uint32_t>(id) << 16) |
				       (static_cast<uint32_t>(d) << 20) | (static_cast<uint32_t>(data) << 24);
			};
			auto swrWrite = [&](uint16_t reg, uint8_t val) -> bool {
				for (unsigned i = 0; i < 100u && ((swrRd32(0x5050u) >> 8) & 0x1Fu) >= 8u; ++i) IODelay(50);
				swrWr32(0x5020u, swrPack(val, dev, nextId(), reg));
				return true;
			};
			auto swrRead = [&](uint16_t reg, uint8_t *val) -> bool {
				const uint8_t id = nextId();
				swrWr32(0x5024u, swrPack(1u, dev, id, reg));
				for (unsigned i = 0; i < 200u; ++i) {
					if ((swrRd32(0x5050u) >> 16) & 0x1Fu) {
						const uint32_t v = swrRd32(0x5040u);
						if (((v >> 8) & 0xFu) == id) { *val = static_cast<uint8_t>(v); return true; }
						swrWr32(0x0308u, 1u);
						break;
					}
					IODelay(50);
				}
				return false;
			};
			auto swrUpd = [&](uint16_t reg, uint8_t mask, uint8_t val) -> bool {
				uint8_t v = 0u;
				if (!swrRead(reg, &v)) return false;
				return swrWrite(reg, static_cast<uint8_t>((v & ~mask) | (val & mask)));
			};

			// WCD938x io_init + Micbias3 (2.75V) + ADC2/AMIC3 + gain 18 + Slave/Master data ports
			__atomic_store_n(&gMicCapStage, 1u, __ATOMIC_RELEASE);
			bool ok = swrUpd(0x3103u, 0x0Eu, 0x0Eu) && swrUpd(0x3103u, 0x80u, 0x80u);
			IOSleep(1);
			ok = ok && swrUpd(0x3103u, 0x40u, 0x40u);
			IOSleep(1);
			ok = ok && swrUpd(0x312Au, 0x10u, 0u) && swrUpd(0x3029u, 0xF0u, 0x80u) &&
			     swrUpd(0x3001u, 0x80u, 0x80u) && swrUpd(0x3001u, 0x40u, 0x40u);
			IOSleep(10);
			ok = ok && swrUpd(0x3001u, 0x40u, 0u) && swrUpd(0x345Bu, 0x02u, 0x02u) &&
			     swrUpd(0x31E1u, 0xFFu, 0x14u) && swrUpd(0x31DFu, 0x1Fu, 0x08u);
			static constexpr uint8_t kFb[5] = { 0x55u, 0x44u, 0x11u, 0u, 0u };
			for (unsigned i = 0; i < 5u && ok; ++i) ok = swrWrite(static_cast<uint16_t>(0x34D0u + i), kFb[i]);
			static constexpr uint16_t kBiasRegs[4] = { 0x306Bu, 0x306Eu, 0x3071u, 0x3074u };
			for (unsigned i = 0; i < 4u && ok; ++i) ok = swrUpd(kBiasRegs[i], 0xE0u, 0xE0u);
			ok = ok && swrUpd(0x308Fu, 0x01u, 0u);
			if (ok) {
				__atomic_store_n(&gMicCapStage, 2u, __ATOMIC_RELEASE);
				// Route B (Xiaomi 13 Pro nuwa bottom main mic from pubglite55-UniXNU-nuwa AudioProbe.cpp):
				// MICBIAS1 (0x3022, 2.75V) + AMIC1/ADC1 (0x345A bit0=1, 0x300E gain=16)
				ok = swrUpd(0x3022u, 0x3Fu, 0x23u) && swrUpd(0x3409u, 0xF0u, 0xF0u) &&
				     swrUpd(0x3408u, 0x10u, 0x10u) && swrUpd(0x3417u, 0x01u, 0x01u) &&
				     swrUpd(0x3022u, 0xC0u, 0x40u) && swrUpd(0x345Au, 0x01u, 0x01u) &&
				     swrUpd(0x3408u, 0x18u, 0x18u) && swrUpd(0x3457u, 0x03u, 0x02u) &&
				     swrUpd(0x300Fu, 0x40u, 0x40u) && swrUpd(0x3410u, 0x0Fu, 0x03u) &&
				     swrUpd(0x3409u, 0x10u, 0x10u) && swrUpd(0x300Fu, 0x40u, 0u) &&
				     swrUpd(0x300Eu, 0x1Fu, 16u);
			}
			if (ok) {
				__atomic_store_n(&gMicCapStage, 3u, __ATOMIC_RELEASE);
				for (uint16_t bank = 0u; bank <= 0x10u && ok; bank += 0x10u) {
					ok = swrWrite(static_cast<uint16_t>(0x122u + bank), 1u) &&
					     swrWrite(static_cast<uint16_t>(0x123u + bank), 0u) &&
					     swrWrite(static_cast<uint16_t>(0x124u + bank), 0u) &&
					     swrWrite(static_cast<uint16_t>(0x125u + bank), 0u) &&
					     swrWrite(static_cast<uint16_t>(0x126u + bank), 0xFFu) &&
					     swrWrite(static_cast<uint16_t>(0x128u + bank), 2u);
				}
				// Enable Slave Data Port 1 ch1 (ADC1/AMIC1) on Lane 2 (1-column HCTRL=0xFF)
				ok = ok && swrWrite(0x102u, 0u) && swrWrite(0x103u, 0u) && swrWrite(0x105u, 0x01u);
				for (uint16_t bank = 0u; bank <= 0x10u && ok; bank += 0x10u) {
					ok = swrWrite(static_cast<uint16_t>(0x120u + bank), 0x01u);
				}
			}
			if (ok) {
				__atomic_store_n(&gMicCapStage, 4u, __ATOMIC_RELEASE);
				for (uint32_t bank = 0u; bank < 2u; ++bank) {
					swrWr32(0x1224u + 0x40u * bank, 0x01u | (0x01u << 24)); // sinterval=1, EN_CHAN=ch1 (ADC1/SWR_MIC0)
					swrWr32(0x1228u + 0x40u * bank, 0x02u);                 // LANE_CONTROL = Data Lane 2 (matches 0x128=2)
					swrWr32(0x1234u + 0x40u * bank, 0xF0u);
				}
				swrWr32(0x122Cu, 0u);
				// TX macro decimator 0: SWR_MIC0 (ch1 = ADC1/AMIC1), 48 kHz, 150 Hz HPF, clock on, muted during settle
				auto txRm = [&](uint32_t off, uint32_t clr, uint32_t set) {
					auto *p = reinterpret_cast<volatile uint32_t *>(tx + off);
					*p = (*p & ~clr) | set;
					__asm__ volatile("dsb sy" ::: "memory");
				};
				txRm(0x100u, 0xFu, 1u);
				txRm(0x104u, 0x3u, 1u);
				txRm(0x404u, (3u << 5) | (3u << 1), (2u << 5));
				txRm(0x400u, 0x3Fu, 4u | 0x10u);
				txRm(0x400u, 0u, 0x20u);

				// AudioReach capture graphs: AR_SG_MIC (0x4007) + AR_SG_CAPTURE (0x4003)
				constexpr uint32_t kSgMic = 0x4007u, kSgCap = 0x4003u;
				constexpr uint32_t kIidDma = 0x6070u, kIidCapCnv = 0x6022u, kIidCapEnc = 0x6023u, kIidCapSh = 0x6024u;
				__atomic_store_n(&gMicCapStage, 5u, __ATOMIC_RELEASE);
				bool gOk = true;
				// Open mic device graph
				{
					ArW w = { buf, 0u, sizeof(buf), false };
					const uint32_t cmd = w.cmdStart();
					uint32_t at = w.paramStart(1u, 0x08001001u);
					w.put32(1); w.put32(kSgMic); w.put32(3);
					w.put32(0x0800100Eu); w.put32(4); w.put32(2);
					w.put32(0x0800100Fu); w.put32(4); w.put32(1); // DIR_TX
					w.put32(0x08001010u); w.put32(4); w.put32(2); // SCENARIO_RECORD
					w.paramEnd(at);
					at = w.paramStart(1u, 0x08001000u);
					w.put32(1); w.put32(kSgMic); w.put32(4);
					w.put32(0x08001011u); w.put32(8); w.put32(1); w.put32(kContGc);
					w.put32(0x08001012u); w.put32(4); w.put32(4); // POS_GLOBAL_DEV
					w.put32(0x08001013u); w.put32(4); w.put32(8192);
					w.put32(0x08001014u); w.put32(4); w.put32(2);
					w.paramEnd(at);
					at = w.paramStart(1u, 0x08001002u);
					w.put32(1); w.put32(kSgMic); w.put32(kSgMic); w.put32(1);
					w.put32(0x07001024u); w.put32(kIidDma);
					w.paramEnd(at);
					at = w.paramStart(1u, 0x08001003u);
					w.put32(1);
					w.put32(kIidDma); w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(0); w.put32(1);
					w.paramEnd(at);
					at = w.paramStart(1u, 0x08001004u);
					w.put32(0);
					w.paramEnd(at);
					w.cmdEnd(cmd);
					gOk = !w.bad && sendAndWait(1u, 0x301u, 0x01001000u, w.n, 0xE101u);
				}
				// Config mic device (48k/16b/1ch, fsf=1, LPAIF_RXTX=1, CODEC_TX3=4, ch_mask=1, pwr_mode=0)
				if (gOk) {
					ArW w = { buf, 0u, sizeof(buf), false };
					const uint32_t cmd = w.cmdStart();
					uint32_t at = w.paramStart(kIidDma, 0x08001017u);
					w.put32(48000); w.put16(16); w.put16(1); w.put32(1);
					w.paramEnd(at);
					at = w.paramStart(kIidDma, 0x08001018u);
					w.put32(1);
					w.paramEnd(at);
					at = w.paramStart(kIidDma, 0x08001063u);
					w.put32(1); w.put32(4); w.put32(1);
					w.paramEnd(at);
					at = w.paramStart(kIidDma, 0x08001176u);
					w.put32(0);
					w.paramEnd(at);
					w.cmdEnd(cmd);
					gOk = !w.bad && sendAndWait(1u, 0x302u, 0x01001006u, w.n, 0xE102u);
				}
				// Open capture stream graph (DMA -> PCM_CNV -> PCM_ENC -> RD_SHMEM)
				if (gOk) {
					ArW w = { buf, 0u, sizeof(buf), false };
					const uint32_t cmd = w.cmdStart();
					uint32_t at = w.paramStart(1u, 0x08001001u);
					w.put32(1); w.put32(kSgCap); w.put32(3);
					w.put32(0x0800100Eu); w.put32(4); w.put32(2);
					w.put32(0x0800100Fu); w.put32(4); w.put32(1);
					w.put32(0x08001010u); w.put32(4); w.put32(2);
					w.paramEnd(at);
					at = w.paramStart(1u, 0x08001000u);
					w.put32(1); w.put32(kSgCap); w.put32(4);
					w.put32(0x08001011u); w.put32(8); w.put32(1); w.put32(kContGc);
					w.put32(0x08001012u); w.put32(4); w.put32(4);
					w.put32(0x08001013u); w.put32(4); w.put32(8192);
					w.put32(0x08001014u); w.put32(4); w.put32(2);
					w.paramEnd(at);
					at = w.paramStart(1u, 0x08001002u);
					w.put32(1); w.put32(kSgCap); w.put32(kSgCap); w.put32(3);
					w.put32(0x07001003u); w.put32(kIidCapCnv);
					w.put32(0x07001004u); w.put32(kIidCapEnc);
					w.put32(0x07001001u); w.put32(kIidCapSh);
					w.paramEnd(at);
					at = w.paramStart(1u, 0x08001003u);
					w.put32(3);
					w.put32(kIidCapCnv); w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(1);
					w.put32(kIidCapEnc); w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(1);
					w.put32(kIidCapSh);  w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(0);
					w.paramEnd(at);
					at = w.paramStart(1u, 0x08001004u);
					w.put32(3);
					w.put32(kIidDma);    w.put32(1); w.put32(kIidCapCnv); w.put32(2);
					w.put32(kIidCapCnv); w.put32(1); w.put32(kIidCapEnc); w.put32(2);
					w.put32(kIidCapEnc); w.put32(1); w.put32(kIidCapSh);  w.put32(2);
					w.paramEnd(at);
					w.cmdEnd(cmd);
					gOk = !w.bad && sendAndWait(1u, 0x303u, 0x01001000u, w.n, 0xE103u);
				}
				// Config capture stream (PCM_CNV & PCM_ENC INTERLEAVED mono 16-bit)
				if (gOk) {
					ArW w = { buf, 0u, sizeof(buf), false };
					const uint32_t cmd = w.cmdStart();
					auto putCapOut = [&](uint32_t iid) {
						const uint32_t at = w.paramStart(iid, 0x08001008u);
						w.put32(1); w.put32(0x09001000u); w.put32(20u);
						w.put16(16); w.put16(1); w.put16(16); w.put16(15); w.put16(1); w.put16(1); w.put16(0);
						w.put16(1); w.put8(1);
						w.paramEnd(at);
					};
					putCapOut(kIidCapCnv);
					putCapOut(kIidCapEnc);
					w.cmdEnd(cmd);
					gOk = !w.bad && sendAndWait(1u, 0x304u, 0x01001006u, w.n, 0xE104u);
				}
				if (gOk) {
					gOk = graphCmd(0x01001001u, kSgMic, 0x305u, 0xE105u) &&
					      graphCmd(0x01001001u, kSgCap, 0x306u, 0xE106u) &&
					      graphCmd(0x01001002u, kSgMic, 0x307u, 0xE107u) &&
					      graphCmd(0x01001002u, kSgCap, 0x308u, 0xE108u);
				}
				if (gOk) {
					__atomic_store_n(&gMicCapStage, 6u, __ATOMIC_RELEASE);
					IOSleep(300);
					txRm(0x400u, 0x10u, 0u); // unmute TX dec 0
					constexpr uint32_t kCapOff = 32768u;
					constexpr uint32_t kCapBytes = 960u; // 480 frames * 1 ch * 2 B
					constexpr uint32_t kCapStride = 1024u;
					constexpr uint32_t kCapPeriods = 100u; // 1.0 s
					glink.readDoneCnt = 0u;
					uint32_t asked = 0u, lastSeen = 0u;
					uint32_t totBytes = 0u, peak = 0u, nz = 0u;
					auto queueRead = [&](uint32_t idx) -> bool {
						const uint32_t slot = idx & 3u;
						ArW w = { buf, 0u, sizeof(buf), false };
						w.put32(kBufPhys + kCapOff + slot * kCapStride); w.put32(1u); w.put32(mapH); w.put32(kCapBytes);
						w.put32(0u); w.put32(0u); w.put32(0u); w.put32(0u);
						return glink.sendGpr(kClientPort, kIidCapSh, 0x400u + idx, 0x0400100Bu, buf, w.n);
					};
					for (uint32_t i = 0; i < 4u; ++i) { if (queueRead(asked)) asked++; }
					for (unsigned ms = 0; ms < 1600u && glink.readDoneCnt < kCapPeriods; ++ms) {
						for (unsigned d = 0; d < 16u && glink.rxAvail() >= 8u; ++d) {
							(void)glink.pollOnce(nullptr, 0, nullptr);
						}
						if (glink.readDoneCnt > lastSeen) {
							lastSeen = glink.readDoneCnt;
							const uint32_t rbytes = glink.lastRdBytes;
							totBytes += rbytes;
							if (glink.lastRdAddrLsw >= kBufPhys + kCapOff &&
							    glink.lastRdAddrLsw + rbytes <= kBufPhys + kBufSize) {
								const uint32_t rel = glink.lastRdAddrLsw - kBufPhys;
								const uint32_t nSamp = (rel + rbytes <= kBufSize) ? (rbytes / 2u) : 0u;
								const int16_t *pcm = reinterpret_cast<const int16_t *>(bva + rel);
								for (uint32_t s = 0; s < nSamp && s < 480u; ++s) {
									const uint32_t v = static_cast<uint32_t>(pcm[s] < 0 ? -pcm[s] : pcm[s]);
									if (v > peak) peak = v;
									if (v != 0u) nz++;
								}
							}
						}
						while (asked < kCapPeriods && (asked - glink.readDoneCnt) < 4u) {
							if (!queueRead(asked)) break;
							asked++;
						}
						IOSleep(1);
					}
					// Also scan the 4 WC capture slots directly in case ADSP wrote non-zero samples
					if (peak == 0u) {
						for (uint32_t sl = 0; sl < 4u; ++sl) {
							const int16_t *pcm = reinterpret_cast<const int16_t *>(bva + kCapOff + sl * kCapStride);
							for (uint32_t s = 0; s < 480u; ++s) {
								const uint32_t v = static_cast<uint32_t>(pcm[s] < 0 ? -pcm[s] : pcm[s]);
								if (v > peak) peak = v;
								if (v != 0u) nz++;
							}
						}
					}
					__atomic_store_n(&gMicCapDone, glink.readDoneCnt, __ATOMIC_RELEASE);
					__atomic_store_n(&gMicCapBytes, totBytes, __ATOMIC_RELEASE);
					__atomic_store_n(&gMicCapPeak, peak, __ATOMIC_RELEASE);
					__atomic_store_n(&gMicCapNz, nz, __ATOMIC_RELEASE);
					(void)graphCmd(0x01001003u, kSgCap, 0x309u, 0u);
					(void)graphCmd(0x01001003u, kSgMic, 0x30Au, 0u);
					(void)graphCmd(0x01001004u, kSgCap, 0x30Bu, 0u);
					(void)graphCmd(0x01001004u, kSgMic, 0x30Cu, 0u);
					__atomic_store_n(&gMicCapStage, 7u, __ATOMIC_RELEASE);
				}
			}
		}
		if (swrMap) swrMap->release();
		if (txMap) txMap->release();
	}
	// Keep 0xD0000000 WC mapping and ADSP mapH alive for continuous NuwaAudioService playback
	gDspBufMap = bmap;
	gDspBufVa  = bva;
	gDspMapH   = mapH;
}

static bool initAudioServiceShared(void) {
	if (gAudioCtl) return true;
	const IOOptionBits opts = kIODirectionInOut | kIOMemoryKernelUserShared;
	gAudioCtlMem = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, opts, 4096u, 4096u);
	gAudioOutMem = IOBufferMemoryDescriptor::inTaskWithOptions(
	    kernel_task, opts, NUWA_AUDIO_RING_FRAMES * NUWA_AUDIO_OUT_CHANNELS * sizeof(int16_t), 4096u);
	gAudioInMem = IOBufferMemoryDescriptor::inTaskWithOptions(
	    kernel_task, opts, NUWA_AUDIO_RING_FRAMES * NUWA_AUDIO_IN_CHANNELS * sizeof(int16_t), 4096u);
	if (!gAudioCtlMem || !gAudioOutMem || !gAudioInMem) return false;
	gAudioCtl     = reinterpret_cast<NuwaAudioControl *>(gAudioCtlMem->getBytesNoCopy());
	gAudioOutRing = reinterpret_cast<int16_t *>(gAudioOutMem->getBytesNoCopy());
	gAudioInRing  = reinterpret_cast<int16_t *>(gAudioInMem->getBytesNoCopy());
	memset(gAudioCtl, 0, 4096u);
	memset(gAudioOutRing, 0, NUWA_AUDIO_RING_FRAMES * NUWA_AUDIO_OUT_CHANNELS * sizeof(int16_t));
	memset(gAudioInRing, 0, NUWA_AUDIO_RING_FRAMES * NUWA_AUDIO_IN_CHANNELS * sizeof(int16_t));

	mach_timebase_info_data_t tb = { 1u, 1u };
	clock_timebase_info(&tb);
	if (tb.numer == 0u || tb.denom == 0u) { tb.numer = 1u; tb.denom = 1u; }
	const uint64_t num = 1000000000ULL * tb.denom;
	const uint64_t den = static_cast<uint64_t>(NUWA_AUDIO_RATE) * tb.numer;
	const uint64_t tpfQ32 = ((num / den) << 32) | (((num % den) << 32) / den);
	const uint64_t nowHost = mach_absolute_time();

	gAudioCtl->magic               = NUWA_AUDIO_MAGIC;
	gAudioCtl->version             = NUWA_AUDIO_VERSION;
	gAudioCtl->rate                = NUWA_AUDIO_RATE;
	gAudioCtl->out_channels        = NUWA_AUDIO_OUT_CHANNELS;
	gAudioCtl->in_channels         = NUWA_AUDIO_IN_CHANNELS;
	gAudioCtl->period_frames       = NUWA_AUDIO_PERIOD_FRAMES;
	gAudioCtl->ring_frames         = NUWA_AUDIO_RING_FRAMES;
	gAudioCtl->lead_frames         = 6u * NUWA_AUDIO_PERIOD_FRAMES;  // 60 ms lead (matches pubglite55-nuwa CS35L41)
	gAudioCtl->ticks_per_frame_q32 = tpfQ32;
	gAudioCtl->out_anchor_host     = nowHost;
	gAudioCtl->in_anchor_host      = nowHost;
	__atomic_store_n(&gAudioCtl->state, NuwaAudioOutputReady | NuwaAudioInputReady, __ATOMIC_RELEASE);
	__atomic_store_n(&gAudioServing, 1u, __ATOMIC_RELEASE);

	if (&nuwa_audio_service_static_init != nullptr && &nuwa_audio_service_start != nullptr) {
		void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
		if (handle) {
			nuwa_audio_service_static_init();
			if (OSMetaClass::postModLoad(handle) == kOSReturnSuccess) {
				nuwa_audio_service_start();
			}
		}
	}
	return true;
}

static void serveAudioOutputSession(GlinkRing &glink) {
	if (!gDspBufVa || !gDspMapH || !gAudioCtl || !gAudioOutRing) return;
	constexpr uint32_t kClientPort   = 0x2001u;
	constexpr uint32_t kSgSpk        = 0x4005u;
	constexpr uint32_t kSgPlay       = 0x4001u;
	constexpr uint32_t kIidI2s       = 0x6051u;
	constexpr uint32_t kIidShmem     = 0x6010u;
	constexpr uint32_t kIidDec       = 0x6011u;
	constexpr uint32_t kIidCnv       = 0x6012u;
	constexpr uint32_t kContGc       = 0x0B001001u;
	constexpr uint32_t kBufPhys      = 0xD0000000u;
	constexpr uint32_t kPeriodBytes  = 480u * 2u * 2u;
	constexpr uint32_t kPeriodStride = 2048u;

	uint8_t buf[512];
	uint32_t st = 0xFFFFFFFFu;
	auto sendAndWait = [&](uint32_t dst, uint32_t tok, uint32_t op, uint32_t len) -> bool {
		return glink.sendGpr(kClientPort, dst, tok, op, buf, len) &&
		       glink.waitBasicRsp(tok, &st) && st == 0u;
	};
	auto graphCmd = [&](uint32_t op, uint32_t sg, uint32_t tok) -> bool {
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		const uint32_t at = w.paramStart(1u, 0x08001005u);
		w.put32(1); w.put32(sg);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		return !w.bad && sendAndWait(1u, tok, op, w.n);
	};

	// Open & config speaker device + playback stream graphs (same verified topology as runSpeakerToneTest)
	bool ok = true;
	{
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		uint32_t at = w.paramStart(1u, 0x08001001u);
		w.put32(1); w.put32(kSgSpk); w.put32(3);
		w.put32(0x0800100Eu); w.put32(4); w.put32(2);
		w.put32(0x0800100Fu); w.put32(4); w.put32(1);
		w.put32(0x08001010u); w.put32(4); w.put32(1);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001000u);
		w.put32(1); w.put32(kSgSpk); w.put32(4);
		w.put32(0x08001011u); w.put32(8); w.put32(1); w.put32(kContGc);
		w.put32(0x08001012u); w.put32(4); w.put32(1);
		w.put32(0x08001013u); w.put32(4); w.put32(8192);
		w.put32(0x08001014u); w.put32(4); w.put32(2);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001002u);
		w.put32(1); w.put32(kSgSpk); w.put32(kSgSpk); w.put32(1);
		w.put32(0x0700100Au); w.put32(kIidI2s);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001003u);
		w.put32(1);
		w.put32(kIidI2s); w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(0);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001004u);
		w.put32(0);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		ok = !w.bad && sendAndWait(1u, 0x501u, 0x01001000u, w.n);
	}
	if (ok) {
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		uint32_t at = w.paramStart(kIidI2s, 0x08001019u);
		w.put32(0); w.put32(1); w.put16(2); w.put16(1);
		w.paramEnd(at);
		at = w.paramStart(kIidI2s, 0x08001017u);
		w.put32(48000); w.put16(16); w.put16(2); w.put32(1);
		w.paramEnd(at);
		at = w.paramStart(kIidI2s, 0x08001018u);
		w.put32(1);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		ok = !w.bad && sendAndWait(1u, 0x502u, 0x01001006u, w.n);
	}
	if (ok) {
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		uint32_t at = w.paramStart(1u, 0x08001001u);
		w.put32(1); w.put32(kSgPlay); w.put32(3);
		w.put32(0x0800100Eu); w.put32(4); w.put32(2);
		w.put32(0x0800100Fu); w.put32(4); w.put32(2);
		w.put32(0x08001010u); w.put32(4); w.put32(1);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001000u);
		w.put32(1); w.put32(kSgPlay); w.put32(4);
		w.put32(0x08001011u); w.put32(8); w.put32(1); w.put32(kContGc);
		w.put32(0x08001012u); w.put32(4); w.put32(1);
		w.put32(0x08001013u); w.put32(4); w.put32(8192);
		w.put32(0x08001014u); w.put32(4); w.put32(2);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001002u);
		w.put32(1); w.put32(kSgPlay); w.put32(kSgPlay); w.put32(3);
		w.put32(0x07001000u); w.put32(kIidShmem);
		w.put32(0x07001005u); w.put32(kIidDec);
		w.put32(0x07001003u); w.put32(kIidCnv);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001003u);
		w.put32(3);
		w.put32(kIidShmem); w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(0); w.put32(1);
		w.put32(kIidDec);   w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(1);
		w.put32(kIidCnv);   w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(1);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001004u);
		w.put32(3);
		w.put32(kIidShmem); w.put32(1); w.put32(kIidDec); w.put32(2);
		w.put32(kIidDec);   w.put32(1); w.put32(kIidCnv); w.put32(2);
		w.put32(kIidCnv);   w.put32(1); w.put32(kIidI2s); w.put32(2);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		ok = !w.bad && sendAndWait(1u, 0x503u, 0x01001000u, w.n);
	}
	if (ok) {
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		auto putPcmOut = [&](uint32_t iid, uint32_t interleave) {
			const uint32_t at = w.paramStart(iid, 0x08001008u);
			w.put32(1); w.put32(0x09001000u); w.put32(20u);
			w.put16(16); w.put16(1); w.put16(16); w.put16(15); w.put16(1); w.put16(interleave); w.put16(0);
			w.put16(2); w.put8(1); w.put8(2);
			w.paramEnd(at);
		};
		putPcmOut(kIidDec, 1u);
		putPcmOut(kIidCnv, 3u);
		w.cmdEnd(cmd);
		ok = !w.bad && sendAndWait(1u, 0x504u, 0x01001006u, w.n);
	}
	if (ok) {
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		const uint32_t at = w.paramStart(kIidShmem, 0x0800100Cu);
		const uint32_t body = ((12u + 16u + 2u) + 7u) & ~7u;
		w.put32(1); w.put32(0x09001000u); w.put32(body + 16u - 12u);
		w.put32(48000); w.put16(16); w.put16(1); w.put16(16); w.put16(15); w.put16(1); w.put16(2);
		w.put8(1); w.put8(2);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		ok = !w.bad && sendAndWait(kIidShmem, 0x505u, 0x01001006u, w.n);
	}
	uint32_t irq0 = 0u, irq1 = 0u;
	if (ok && &nuwa_speaker_set_active != nullptr) {
		(void)nuwa_speaker_set_active(true, &irq0, &irq1);
	}
	if (ok) {
		ok = graphCmd(0x01001001u, kSgSpk,  0x506u) &&
		     graphCmd(0x01001001u, kSgPlay, 0x507u) &&
		     graphCmd(0x01001002u, kSgSpk,  0x508u) &&
		     graphCmd(0x01001002u, kSgPlay, 0x509u);
	}
	if (!ok) {
		if (&nuwa_speaker_set_active != nullptr) {
			(void)nuwa_speaker_set_active(false, &irq0, &irq1);
		}
		(void)graphCmd(0x01001004u, kSgPlay, 0x50Eu);
		(void)graphCmd(0x01001004u, kSgSpk,  0x50Fu);
		return;
	}

	__atomic_or_fetch(&gAudioCtl->state, NuwaAudioOutputRunning, __ATOMIC_ACQ_REL);
	const uint64_t nowHost = mach_absolute_time();
	const uint64_t anchor  = gAudioCtl->out_anchor_host;
	const uint64_t tpf     = gAudioCtl->ticks_per_frame_q32;
	uint64_t playFrame = (nowHost > anchor && tpf > 0u)
	                         ? (((nowHost - anchor) << 16) / (tpf >> 16))
	                         : 0ULL;
	glink.dataDoneCnt = 0u;
	uint32_t sent = 0u;
	auto queueFromRing = [&](uint32_t idx) -> bool {
		const uint32_t slot = idx & 3u;
		int16_t *dst = reinterpret_cast<int16_t *>(gDspBufVa + slot * kPeriodStride);
		for (uint32_t f = 0; f < NUWA_AUDIO_PERIOD_FRAMES; ++f) {
			const uint32_t pos = static_cast<uint32_t>((playFrame + f) & (NUWA_AUDIO_RING_FRAMES - 1u));
			int16_t *src = gAudioOutRing + pos * 2u;
			dst[f * 2u + 0u] = src[0];
			dst[f * 2u + 1u] = src[1];
			src[0] = 0;
			src[1] = 0;
		}
		__asm__ volatile("dsb sy" ::: "memory");
		playFrame += NUWA_AUDIO_PERIOD_FRAMES;
		gAudioCtl->out_frames += NUWA_AUDIO_PERIOD_FRAMES;
		ArW w = { buf, 0u, sizeof(buf), false };
		w.put32(kBufPhys + slot * kPeriodStride); w.put32(1u); w.put32(gDspMapH); w.put32(kPeriodBytes);
		w.put32(0); w.put32(0); w.put32(0);
		w.put32(0); w.put32(0); w.put32(0); w.put32(0);
		return glink.sendGpr(kClientPort, kIidShmem, 0x600u + (idx & 0x3FFu), 0x0400100Au, buf, w.n);
	};

	for (uint32_t i = 0; i < 4u; ++i) {
		if (queueFromRing(sent)) sent++;
	}
	uint32_t idleMs = 0u;
	uint32_t inWaitMs = 0u;
	while (idleMs < 500u) {
		for (unsigned d = 0; d < 16u && glink.rxAvail() >= 8u; ++d) {
			(void)glink.pollOnce(nullptr, 0, nullptr);
		}
		while ((sent - glink.dataDoneCnt) < 4u) {
			if (!queueFromRing(sent)) break;
			sent++;
			__atomic_fetch_add(&gAudioServedPeriods, 1u, __ATOMIC_RELAXED);
		}
		const uint32_t wantNow = __atomic_load_n(&gAudioWant, __ATOMIC_ACQUIRE);
		if (wantNow & NuwaAudioInputRunning) {
			/* Full-duplex client (e.g. VoiceMemos) opens Speaker + Mic simultaneously; yield
			 * playback after 150 ms (enough for the record-start chime) so capture isn't starved. */
			if (++inWaitMs >= 150u) break;
		}
		if (wantNow & NuwaAudioOutputRunning) {
			idleMs = 0u;
		} else {
			idleMs++;
		}
		IOSleep(1);
	}
	if (&nuwa_speaker_set_active != nullptr) {
		(void)nuwa_speaker_set_active(false, &irq0, &irq1);
	}
	__atomic_and_fetch(&gAudioCtl->state, ~NuwaAudioOutputRunning, __ATOMIC_ACQ_REL);
	(void)graphCmd(0x01001003u, kSgPlay, 0x50Au);
	(void)graphCmd(0x01001003u, kSgSpk,  0x50Bu);
	(void)graphCmd(0x01001004u, kSgPlay, 0x50Cu);
	(void)graphCmd(0x01001004u, kSgSpk,  0x50Du);
}

static void serveAudioInputSession(GlinkRing &glink) {
	if (!gAudioCtl || !gAudioInRing || !gDspBufVa || gDspMapH == 0u ||
	    __atomic_load_n(&gMicCapStage, __ATOMIC_ACQUIRE) < 7u) {
		return;
	}
	constexpr uint32_t kClientPort = 0x2001u;
	constexpr uint32_t kContGc     = 0x0B001001u;
	constexpr uint32_t kSgMic      = 0x4007u, kSgCap = 0x4003u;
	constexpr uint32_t kIidDma     = 0x6070u, kIidCapCnv = 0x6022u, kIidCapEnc = 0x6023u, kIidCapSh = 0x6024u;
	constexpr uint32_t kBufPhys    = 0xD0000000u;
	constexpr uint32_t kBufSize    = 65536u;
	constexpr uint32_t kCapOff     = 32768u;
	constexpr uint32_t kCapBytes   = 960u; // 480 frames * 1 ch * 2 B
	constexpr uint32_t kCapStride  = 1024u;

	uint8_t buf[512];
	uint32_t st = 0xFFFFFFFFu;
	auto sendAndWait = [&](uint32_t dst, uint32_t tok, uint32_t op, uint32_t len) -> bool {
		return glink.sendGpr(kClientPort, dst, tok, op, buf, len) &&
		       glink.waitBasicRsp(tok, &st) && st == 0u;
	};
	auto graphCmd = [&](uint32_t op, uint32_t sg, uint32_t tok) -> bool {
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		const uint32_t at = w.paramStart(1u, 0x08001005u);
		w.put32(1); w.put32(sg);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		return !w.bad && sendAndWait(1u, tok, op, w.n);
	};

	bool ok = true;
	{
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		uint32_t at = w.paramStart(1u, 0x08001001u);
		w.put32(1); w.put32(kSgMic); w.put32(3);
		w.put32(0x0800100Eu); w.put32(4); w.put32(2);
		w.put32(0x0800100Fu); w.put32(4); w.put32(1);
		w.put32(0x08001010u); w.put32(4); w.put32(2);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001000u);
		w.put32(1); w.put32(kSgMic); w.put32(4);
		w.put32(0x08001011u); w.put32(8); w.put32(1); w.put32(kContGc);
		w.put32(0x08001012u); w.put32(4); w.put32(4);
		w.put32(0x08001013u); w.put32(4); w.put32(8192);
		w.put32(0x08001014u); w.put32(4); w.put32(2);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001002u);
		w.put32(1); w.put32(kSgMic); w.put32(kSgMic); w.put32(1);
		w.put32(0x07001024u); w.put32(kIidDma);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001003u);
		w.put32(1);
		w.put32(kIidDma); w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(0); w.put32(1);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001004u);
		w.put32(0);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		ok = !w.bad && sendAndWait(1u, 0x701u, 0x01001000u, w.n);
	}
	if (ok) {
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		uint32_t at = w.paramStart(kIidDma, 0x08001017u);
		w.put32(48000); w.put16(16); w.put16(1); w.put32(1);
		w.paramEnd(at);
		at = w.paramStart(kIidDma, 0x08001018u);
		w.put32(1);
		w.paramEnd(at);
		at = w.paramStart(kIidDma, 0x08001063u);
		w.put32(1); w.put32(4); w.put32(1);
		w.paramEnd(at);
		at = w.paramStart(kIidDma, 0x08001176u);
		w.put32(0);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		ok = !w.bad && sendAndWait(1u, 0x702u, 0x01001006u, w.n);
	}
	if (ok) {
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		uint32_t at = w.paramStart(1u, 0x08001001u);
		w.put32(1); w.put32(kSgCap); w.put32(3);
		w.put32(0x0800100Eu); w.put32(4); w.put32(2);
		w.put32(0x0800100Fu); w.put32(4); w.put32(1);
		w.put32(0x08001010u); w.put32(4); w.put32(2);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001000u);
		w.put32(1); w.put32(kSgCap); w.put32(4);
		w.put32(0x08001011u); w.put32(8); w.put32(1); w.put32(kContGc);
		w.put32(0x08001012u); w.put32(4); w.put32(4);
		w.put32(0x08001013u); w.put32(4); w.put32(8192);
		w.put32(0x08001014u); w.put32(4); w.put32(2);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001002u);
		w.put32(1); w.put32(kSgCap); w.put32(kSgCap); w.put32(3);
		w.put32(0x07001003u); w.put32(kIidCapCnv);
		w.put32(0x07001004u); w.put32(kIidCapEnc);
		w.put32(0x07001001u); w.put32(kIidCapSh);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001003u);
		w.put32(3);
		w.put32(kIidCapCnv); w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(1);
		w.put32(kIidCapEnc); w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(1);
		w.put32(kIidCapSh);  w.put32(1); w.put32(0x08001015u); w.put32(8); w.put32(1); w.put32(0);
		w.paramEnd(at);
		at = w.paramStart(1u, 0x08001004u);
		w.put32(3);
		w.put32(kIidDma);    w.put32(1); w.put32(kIidCapCnv); w.put32(2);
		w.put32(kIidCapCnv); w.put32(1); w.put32(kIidCapEnc); w.put32(2);
		w.put32(kIidCapEnc); w.put32(1); w.put32(kIidCapSh);  w.put32(2);
		w.paramEnd(at);
		w.cmdEnd(cmd);
		ok = !w.bad && sendAndWait(1u, 0x703u, 0x01001000u, w.n);
	}
	if (ok) {
		ArW w = { buf, 0u, sizeof(buf), false };
		const uint32_t cmd = w.cmdStart();
		auto putCapOut = [&](uint32_t iid) {
			const uint32_t at = w.paramStart(iid, 0x08001008u);
			w.put32(1); w.put32(0x09001000u); w.put32(20u);
			w.put16(16); w.put16(1); w.put16(16); w.put16(15); w.put16(1); w.put16(1); w.put16(0);
			w.put16(1); w.put8(1);
			w.paramEnd(at);
		};
		putCapOut(kIidCapCnv);
		putCapOut(kIidCapEnc);
		w.cmdEnd(cmd);
		ok = !w.bad && sendAndWait(1u, 0x704u, 0x01001006u, w.n);
	}
	if (ok) {
		ok = graphCmd(0x01001001u, kSgMic, 0x705u) &&
		     graphCmd(0x01001001u, kSgCap, 0x706u) &&
		     graphCmd(0x01001002u, kSgMic, 0x707u) &&
		     graphCmd(0x01001002u, kSgCap, 0x708u);
	}
	if (!ok) {
		__atomic_fetch_add(&gMicSrvErr, 1u, __ATOMIC_RELAXED);
		(void)graphCmd(0x01001004u, kSgCap, 0x70Eu);
		(void)graphCmd(0x01001004u, kSgMic, 0x70Fu);
		return;
	}

	__atomic_or_fetch(&gAudioCtl->state, NuwaAudioInputRunning, __ATOMIC_ACQ_REL);
	const uint64_t nowHost = mach_absolute_time();
	const uint64_t anchor  = gAudioCtl->in_anchor_host;
	const uint64_t tpf16   = gAudioCtl->ticks_per_frame_q32 >> 16;
	uint64_t capFrame = (nowHost > anchor && tpf16 > 0u)
	                        ? (((nowHost - anchor) << 16) / tpf16)
	                        : 0ULL;
	capFrame += 4u * NUWA_AUDIO_PERIOD_FRAMES;
	gAudioCtl->in_written = capFrame;
	__asm__ volatile("dsb sy" ::: "memory");
	glink.readDoneCnt = 0u;
	uint32_t asked = 0u, lastSeen = 0u;
	auto queueRead = [&](uint32_t idx) -> bool {
		const uint32_t slot = idx & 3u;
		ArW w = { buf, 0u, sizeof(buf), false };
		w.put32(kBufPhys + kCapOff + slot * kCapStride); w.put32(1u); w.put32(gDspMapH); w.put32(kCapBytes);
		w.put32(0u); w.put32(0u); w.put32(0u); w.put32(0u);
		return glink.sendGpr(kClientPort, kIidCapSh, 0x800u + (idx & 0x3FFu), 0x0400100Bu, buf, w.n);
	};
	for (uint32_t i = 0; i < 4u; ++i) {
		if (queueRead(asked)) asked++;
	}
	uint32_t idleMs = 0u;
	while (idleMs < 500u) {
		for (unsigned d = 0; d < 16u && glink.rxAvail() >= 8u; ++d) {
			(void)glink.pollOnce(nullptr, 0, nullptr);
		}
		if (glink.readDoneCnt > lastSeen) {
			lastSeen = glink.readDoneCnt;
			const uint32_t rbytes = glink.lastRdBytes;
			if (rbytes <= kCapBytes &&
			    glink.lastRdAddrLsw >= kBufPhys + kCapOff &&
			    glink.lastRdAddrLsw <= kBufPhys + kBufSize - rbytes) {
				const uint32_t rel = glink.lastRdAddrLsw - kBufPhys;
				uint32_t nSamp = (rel <= kBufSize - rbytes) ? (rbytes / 2u) : 0u;
				if (nSamp > NUWA_AUDIO_PERIOD_FRAMES) nSamp = NUWA_AUDIO_PERIOD_FRAMES;
				const int16_t *pcm = reinterpret_cast<const int16_t *>(gDspBufVa + rel);
				for (uint32_t s = 0; s < nSamp; ++s) {
					const uint32_t pos = static_cast<uint32_t>((capFrame + s) & (NUWA_AUDIO_RING_FRAMES - 1u));
					gAudioInRing[pos] = pcm[s];
				}
				__asm__ volatile("dsb sy" ::: "memory");
				capFrame += nSamp;
				gAudioCtl->in_written = capFrame;
				gAudioCtl->in_frames += nSamp;
				__atomic_fetch_add(&gAudioServedInPeriods, 1u, __ATOMIC_RELAXED);
			}
		}
		while ((asked - glink.readDoneCnt) < 4u) {
			if (!queueRead(asked)) break;
			asked++;
		}
		const uint32_t want = __atomic_load_n(&gAudioWant, __ATOMIC_ACQUIRE);
		if (want & NuwaAudioInputRunning) idleMs = 0u;
		else idleMs++;
		if ((want & NuwaAudioOutputRunning) && !(want & NuwaAudioInputRunning)) break;
		IOSleep(1);
	}
	__atomic_and_fetch(&gAudioCtl->state, ~NuwaAudioInputRunning, __ATOMIC_ACQ_REL);
	(void)graphCmd(0x01001003u, kSgCap, 0x70Au);
	(void)graphCmd(0x01001003u, kSgMic, 0x70Bu);
	(void)graphCmd(0x01001004u, kSgCap, 0x70Cu);
	(void)graphCmd(0x01001004u, kSgMic, 0x70Du);
}

static void adspThreadEntry(void *, wait_result_t) {
	// Publish IOService "NuwaAudio" immediately at boot BEFORE launchd spawns mediaserverd,
	// so NuwaAudio.driver maps shared memory on first drvInitialize() before VirtualAudio.plugin runs.
	(void)initAudioServiceShared();
	struct Lun4DoneGuard {
		~Lun4DoneGuard() { __atomic_store_n(&gAdspLun4Done, 1u, __ATOMIC_RELEASE); }
	} lun4DoneGuard;
	// Wait until first lock-screen frames appear (flips >= 3) + 1s so ADSP never collides
	// with early kernel/UFS boot storm, while delivering real battery % & audio right at lock screen.
	while (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) < 4u) {
		IOSleep(250);
	}
	if (&nuwa_psci_early_gate != nullptr) {
		__atomic_store_n(&nuwa_psci_early_gate, 1u, __ATOMIC_RELEASE);
	}
	IOSleep(1000);

	// 1. Mount modem_b (active slot b — modem_a OS4.0.2.0 ADSP firmware resets on slot b) with fallback to modem_a
	NuwaModemFat::Fs fs;
	const char *modemPart = "modem_b";
	if (!fs.mountFromGpt(ufsLun4Read, nullptr, "modem_b")) {
		modemPart = "modem_a";
		if (!fs.mountFromGpt(ufsLun4Read, nullptr, "modem_a")) {
			IOLog("nuwa-adsp: modem_b/modem_a GPT/FAT16 mount failed\n");
			return;
		}
	}
	__atomic_store_n(&gStage, 1u, __ATOMIC_RELEASE);
	IOLog("nuwa-adsp: %s mounted lba=%llu blocks=%llu\n", modemPart,
	      static_cast<unsigned long long>(fs.partStartLba),
	      static_cast<unsigned long long>(fs.partBlocks));

	// 2. Map IPCC
	IODeviceMemory *ipccMem = IODeviceMemory::withRange(kIpccPhys, kIpccSize);
	IOMemoryMap *ipccMap = ipccMem ? ipccMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (ipccMem) ipccMem->release();
	if (!ipccMap) return;
	volatile uint32_t *ipccVa = reinterpret_cast<volatile uint32_t *>(ipccMap->getVirtualAddress());

	// 3. Boot ADSP DTB (SubsysID=36)
	const int dtbRc = loadAndBootPas(fs, "adsp_dtb", kPasIdAdspDtb, kAdspDtbPhys, kAdspDtbSize);
	__atomic_store_n(&gDtbRc, dtbRc, __ATOMIC_RELEASE);
	IOLog("nuwa-adsp: adsp_dtb PAS rc=%d\n", dtbRc);
	if (dtbRc != 0) return;
	__atomic_store_n(&gStage, 2u, __ATOMIC_RELEASE);

	// 4. Send AOP QMP load_state=on for ADSP
	const int qmpRc = sendAopQmpAdspOn(ipccVa);
	__atomic_store_n(&gQmpRc, qmpRc, __ATOMIC_RELEASE);
	IOLog("nuwa-adsp: AOP QMP rc=%d\n", qmpRc);
	if (__atomic_load_n(&gAdspMode, __ATOMIC_ACQUIRE) < 2u) {
		return;
	}

	// 5. Map SMEM & pre-zero GLINK-SMEM ring (items 478/479/480) BEFORE booting ADSP
	// (matching verified dfeebb9 / 3d4d9be) so warm-reboot stale pointers never desync ADSP xprt_smem.
	IODeviceMemory *smemMem = IODeviceMemory::withRange(kSmemPhys, kSmemSize);
	IOMemoryMap *smemMap = smemMem ? smemMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (smemMem) smemMem->release();
	if (!smemMap) return;
	uint8_t *smemVa = reinterpret_cast<uint8_t *>(smemMap->getVirtualAddress());

	GlinkRing glink;
	glink.ipccVa = ipccVa;
	uint32_t partSz = 0;
	uint8_t *part = smemFindPartition(smemVa, kSmemHostApps, kSmemHostAdsp, &partSz);
	if (!part) {
		__atomic_store_n(&gGlinkRc, -11, __ATOMIC_RELEASE);
		IOLog("nuwa-adsp: SMEM 0<->2 partition not found\n");
		return;
	}
	uint32_t descSz = 0, txSz = 0, rxSz = 0;
	uint8_t *desc = smemFindOrAllocItem(part, partSz, kSmemItemGlinkDesc, 16u, &descSz);
	uint8_t *tx   = smemFindOrAllocItem(part, partSz, kSmemItemGlinkTx, 16384u, &txSz);
	uint8_t *rx   = smemFindOrAllocItem(part, partSz, kSmemItemGlinkRx, 16384u, &rxSz);
	if (!desc || !tx || !rx || descSz < 16u || txSz < 1024u || rxSz < 1024u) {
		__atomic_store_n(&gGlinkRc, -12, __ATOMIC_RELEASE);
		IOLog("nuwa-adsp: SMEM GLINK alloc failed\n");
		return;
	}
	volatile uint32_t *d32 = reinterpret_cast<volatile uint32_t *>(desc);
	d32[0] = 0u; d32[1] = 0u; d32[2] = 0u; d32[3] = 0u;
	__asm__ volatile("dsb sy" ::: "memory");
	glink.txTail = &d32[0]; glink.txHead = &d32[1];
	glink.rxTail = &d32[2]; glink.rxHead = &d32[3];
	glink.txFifo = tx; glink.txSize = txSz;
	glink.rxFifo = rx; glink.rxSize = rxSz;
	glink.saveRingSnap();

	// 5b. Vote SM8550 ADSP power domains (lcx.lvl, lmx.lvl) ON before PAS_AUTH_AND_RESET
	// (matching Linux qcom_q6v5_pas.c; after flips>=15 UEFI's early lcx/lmx state may have collapsed).
	adspVotePowerDomains();

	// 6. Boot main ADSP (SubsysID=1) now that SMEM rings are cleanly zeroed and lcx/lmx are voted.
	const int adspRc = loadAndBootPas(fs, "adsp", kPasIdAdsp, kAdspPhys, kAdspSize);
	__atomic_store_n(&gAdspRc, adspRc, __ATOMIC_RELEASE);
	IOLog("nuwa-adsp: adsp PAS rc=%d\n", adspRc);
	if (adspRc != 0) return;
	__atomic_store_n(&gStage, 3u, __ATOMIC_RELEASE);

	// Wait up to 4s for ADSP SMP2P slave-kernel ready (bit 1) before sending GLINK VERSION.
	for (unsigned s = 0; s < 80u; ++s) {
		const uint32_t st = adspReadSmp2pState(part, partSz);
		__atomic_store_n(&gSmp2pState, st, __ATOMIC_RELEASE);
		if (st & 0x2u) break; // ready
		IOSleep(50);
	}
	static const char kChanName[] = "PMIC_RTR_ADSP_APPS";
	glink.sendCmd(kGlinkCmdVersion, 1u, 0u);
	glink.saveRingSnap();

	for (unsigned w = 0; w < 3000u && (!glink.openDone || !glink.remoteIid); ++w) {
		glink.pollOnce(nullptr, 0, nullptr);
		if ((w % 25u) == 0u) {
			__atomic_store_n(&gSmp2pState, adspReadSmp2pState(part, partSz), __ATOMIC_RELEASE);
		}
		if (glink.versionDone && !glink.openSent) {
			glink.sendCmd(kGlinkCmdOpen, 1u, static_cast<uint32_t>(sizeof(kChanName)), kChanName, sizeof(kChanName));
			glink.openSent = true;
		}
		if (glink.openDone && glink.remoteCid && !glink.remoteIid && (w % 50u) == 0u) {
			glink.sendCmd(kGlinkCmdRxIntentReq, 1u, 128u);
		}
		if (w > 0u && (w % 100u) == 0u && (!glink.openDone || !glink.remoteIid)) {
			glink.ringDoorbell();
		}
		if (w == 1200u) {
			__atomic_store_n(&gAdspLun4Done, 1u, __ATOMIC_RELEASE);
		}
		if ((w & 0xfu) == 0u) {
			glink.saveRingSnap();
		}
		IOSleep(10);
	}
	__atomic_store_n(&gAdspLun4Done, 1u, __ATOMIC_RELEASE);
	glink.saveRingSnap();
	if (!glink.openDone) {
		__atomic_store_n(&gGlinkRc, -2, __ATOMIC_RELEASE);
		IOLog("nuwa-adsp: GLINK PMIC_RTR_ADSP_APPS open timeout\n");
		return;
	}
	__atomic_store_n(&gGlinkRc, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&gStage, 4u, __ATOMIC_RELEASE);
	IOLog("nuwa-adsp: GLINK PMIC_RTR_ADSP_APPS open (rcid=%u riid=%u)\n",
	      glink.remoteCid, glink.remoteIid);

	// 6b. Also open AudioReach GPR channel "adsp_apps" (lcid=2) on the same SMEM GLINK ring
	// for Dual CS35L41 Stage 2 playback & WCD938x PRM/SoundWire mic bring-up.
	static const char kGprChanName[] = "adsp_apps";
	if (!glink.gprOpenSent) {
		glink.sendCmd(kGlinkCmdOpen, 2u, static_cast<uint32_t>(sizeof(kGprChanName)),
		              kGprChanName, sizeof(kGprChanName));
		glink.gprOpenSent = true;
	}

	// 7. Continuous qcom_battmgr polling loop (every 2s) + USB SDP limit & screen-off fast charging
	uint32_t spfAttempts = 0u;
	bool prmVoted = false;
	bool toneDone = false;
	uint32_t lastAppliedLimitMa = 0u;
	for (;;) {
		// Always drain incoming GLINK control frames (late remote OPEN / INTENT) so st=4 never wedges.
		for (unsigned d = 0; d < 32u && glink.rxAvail() >= 8u; ++d) {
			(void)glink.pollOnce(nullptr, 0, nullptr);
		}
		if (glink.openDone && glink.remoteCid && !glink.remoteIid) {
			glink.sendCmd(kGlinkCmdRxIntentReq, 1u, 128u);
		}
		if (glink.gprOpenDone && glink.gprRemoteCid && !glink.gprRemoteIid) {
			glink.sendCmd(kGlinkCmdRxIntentReq, 2u, 128u);
		}
		if (spfAttempts < 3u && __atomic_load_n(&gSpfRspOp, __ATOMIC_RELAXED) == 0u &&
		    glink.gprOpenDone && glink.gprIidTail != glink.gprIidHead) {
			spfAttempts++;
			uint32_t spf = 0, op = 0;
			if (glink.querySpfState(&spf, &op)) {
				__atomic_store_n(&gSpfState, spf, __ATOMIC_RELEASE);
			}
			if (op != 0u) {
				__atomic_store_n(&gSpfRspOp, op, __ATOMIC_RELEASE);
			}
		}
		// Once AudioReach SPF is READY (spf==1), issue PRM LPASS/HW_CORE/TX_CORE_CLK(0x30c) votes
		// and safely probe va_swr_master@0x06D30000 HW version for WCD938x microphone bring-up.
		if (!prmVoted && __atomic_load_n(&gSpfState, __ATOMIC_ACQUIRE) == 1u) {
			prmVoted = true;
			const uint32_t coreMacro = 1u;  // LPASS HW_CORE_ID_LPASS / MACRO
			const uint32_t coreDcodec = 2u; // HW_CORE_ID_DCODEC
			const uint32_t txClk[5] = { 1u, 0x30cu, 19200000u, 1u, 0u }; // num=1, TX_CORE_CLK 0x30c, 19.2MHz COUPLE_NO
			(void)glink.sendPrmVote(1u, 0x0800102Bu, &coreMacro, 1u);    // PARAM_ID_RSC_LPASS_CORE
			(void)glink.sendPrmVote(2u, 0x08001032u, &coreMacro, 1u);    // PARAM_ID_RSC_HW_CORE (1)
			(void)glink.sendPrmVote(3u, 0x08001032u, &coreDcodec, 1u);   // PARAM_ID_RSC_HW_CORE (2)
			(void)glink.sendPrmVote(4u, 0x0800102Cu, txClk, 5u);         // PARAM_ID_RSC_AUDIO_HW_CLK (0x30c)
			if (__atomic_load_n(&gPrmAckMask, __ATOMIC_ACQUIRE) == 0xFu) {
				// 0. Vote WCD938x power rails ON: ldob15 (1.8V IO) + bobb1 (3.3V buck/rxtx)
				IODeviceMemory *cm = IODeviceMemory::withRange(kCmdDbPhys, kCmdDbSize);
				IOMemoryMap *cmap = cm ? cm->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
				if (cm) cm->release();
				IODeviceMemory *rm = IODeviceMemory::withRange(kRscDrv2Phys, kRscDrv2Size);
				IOMemoryMap *rmap = rm ? rm->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
				if (rm) rm->release();
				if (cmap && rmap) {
					const auto *cdb = reinterpret_cast<const volatile uint8_t *>(cmap->getVirtualAddress());
					const uintptr_t rsc = static_cast<uintptr_t>(rmap->getVirtualAddress());
					uint32_t addr = 0;
					if (adspCmdDbFind(cdb, "ldob15", addr)) (void)adspRpmhSetVrm(rsc, addr, 1800u, 7u, 1u);
					if (adspCmdDbFind(cdb, "bobb1", addr)) (void)adspRpmhSetVrm(rsc, addr, 3300u, 6u, 1u);
					else if (adspCmdDbFind(cdb, "bob1", addr)) (void)adspRpmhSetVrm(rsc, addr, 3300u, 6u, 1u);
					IOSleep(5);
				}
				if (cmap) cmap->release();
				if (rmap) rmap->release();

				// 1. Pulse WCD938x reset (APSS TLMM gpio108, drv=7, LOW 2ms -> HIGH 20ms)
				IODeviceMemory *tlmmM = IODeviceMemory::withRange(0x0F100000ULL, 0x00080000ULL);
				IOMemoryMap *tlmmMap = tlmmM ? tlmmM->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
				if (tlmmM) tlmmM->release();
				if (tlmmMap) {
					const uintptr_t tva = static_cast<uintptr_t>(tlmmMap->getVirtualAddress());
					const uint32_t off = 108u * 0x1000u;
					const uint32_t cur = *reinterpret_cast<const volatile uint32_t *>(tva + off);
					const uint32_t eg = (cur & (1u << 11)) ? (1u << 12) : 0u;
					*reinterpret_cast<volatile uint32_t *>(tva + off + 4u) = 0u;
					*reinterpret_cast<volatile uint32_t *>(tva + off) = (7u << 6) | (1u << 9) | eg;
					__asm__ volatile("dsb sy" ::: "memory");
					IOSleep(2);
					*reinterpret_cast<volatile uint32_t *>(tva + off + 4u) = (1u << 1);
					__asm__ volatile("dsb sy" ::: "memory");
					IOSleep(20);
					tlmmMap->release();
				}
				// 2. Configure LPI TLMM (0x06E80000) pins 0/1/2/14 + LPI Slew (0x0725A000) for TX SoundWire
				IODeviceMemory *lpiM = IODeviceMemory::withRange(0x06E80000ULL, 0x00010000ULL);
				IOMemoryMap *lpiMap = lpiM ? lpiM->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
				if (lpiM) lpiM->release();
				IODeviceMemory *slewM = IODeviceMemory::withRange(0x0725A000ULL, 0x1000ULL);
				IOMemoryMap *slewMap = slewM ? slewM->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
				if (slewM) slewM->release();
				if (lpiMap && slewMap) {
					const uintptr_t lva = static_cast<uintptr_t>(lpiMap->getVirtualAddress());
					volatile uint32_t *slewReg = reinterpret_cast<volatile uint32_t *>(slewMap->getVirtualAddress());
					static constexpr struct { uint32_t pin, slew, pull; } kPins[4] = {
						{ 0u, 0u, 0u }, { 1u, 2u, 2u }, { 2u, 4u, 2u }, { 14u, 6u, 2u }
					};
					uint32_t sv = *slewReg;
					for (unsigned p = 0; p < 4u; ++p) {
						*reinterpret_cast<volatile uint32_t *>(lva + kPins[p].pin * 0x1000u) = (1u << 2) | kPins[p].pull;
						sv = (sv & ~(3u << kPins[p].slew)) | (1u << kPins[p].slew);
					}
					*slewReg = sv;
					__asm__ volatile("dsb sy" ::: "memory");
				}
				if (lpiMap) lpiMap->release();
				if (slewMap) slewMap->release();
				// 3. Enable VA macro (0x06D44000) fsgen + mic clk div + SWR reset pulse, then TX macro (0x06AE0000)
				IODeviceMemory *vaM = IODeviceMemory::withRange(0x06D44000ULL, 0x1000ULL);
				IOMemoryMap *vaMap = vaM ? vaM->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
				if (vaM) vaM->release();
				IODeviceMemory *txM = IODeviceMemory::withRange(0x06AE0000ULL, 0x1000ULL);
				IOMemoryMap *txMap = txM ? txM->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
				if (txM) txM->release();
				if (vaMap && txMap) {
					const uintptr_t vva = static_cast<uintptr_t>(vaMap->getVirtualAddress());
					const uintptr_t tva = static_cast<uintptr_t>(txMap->getVirtualAddress());
					auto regOr = [](uintptr_t b, uint32_t o, uint32_t m) {
						auto *p = reinterpret_cast<volatile uint32_t *>(b + o);
						*p = *p | m;
						__asm__ volatile("dsb sy" ::: "memory");
					};
					auto regRm = [](uintptr_t b, uint32_t o, uint32_t clr, uint32_t set) {
						auto *p = reinterpret_cast<volatile uint32_t *>(b + o);
						*p = (*p & ~clr) | set;
						__asm__ volatile("dsb sy" ::: "memory");
					};
					regOr(vva, 0x00u, 1u);
					regOr(vva, 0x04u, 3u);
					regRm(vva, 0x04u, 2u, 1u);
					regOr(vva, 0x80u, 2u);
					for (uint32_t r = 0xD0u; r <= 0xD8u; r += 4u) regRm(vva, r, 0xEEu, 0xCCu);
					regOr(vva, 0x08u, 2u); regOr(vva, 0x08u, 1u); regRm(vva, 0x08u, 2u, 0u);
					regOr(tva, 0x90u, 1u);
					regOr(tva, 0x00u, 1u);
					regOr(tva, 0x04u, 1u);
					regOr(tva, 0x08u, 2u); regOr(tva, 0x08u, 1u); regRm(tva, 0x08u, 2u, 0u);
				}
				if (vaMap) vaMap->release();
				if (txMap) txMap->release();
				// 4. Enable va_swr_master@0x06D30000 (SWRM v2.0.0) auto-enumeration & read WCD938x Slave Dev ID
				IODeviceMemory *swrMem = IODeviceMemory::withRange(0x06D30000ULL, 0x6000ULL);
				IOMemoryMap *swrMap = swrMem ? swrMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
				if (swrMem) swrMem->release();
				if (swrMap) {
					const uintptr_t sva = static_cast<uintptr_t>(swrMap->getVirtualAddress());
					const uint32_t ver = *reinterpret_cast<const volatile uint32_t *>(sva + 0x0000u);
					__atomic_store_n(&gSwrHwVer, ver, __ATOMIC_RELEASE);
					*reinterpret_cast<volatile uint32_t *>(sva + 0x0008u) = 1u;          // soft reset
					__asm__ volatile("dsb sy" ::: "memory");
					IOSleep(1);
					*reinterpret_cast<volatile uint32_t *>(sva + 0x101Cu) = (1u << 3) | 7u; // 50x16
					*reinterpret_cast<volatile uint32_t *>(sva + 0x0500u) = 1u;          // SWRM_ENUMERATOR_CFG enable
					*reinterpret_cast<volatile uint32_t *>(sva + 0x1048u) =
					    (*reinterpret_cast<const volatile uint32_t *>(sva + 0x1048u) & ~(0x1Fu << 17)) | (0x1Fu << 17);
					*reinterpret_cast<volatile uint32_t *>(sva + 0x0018u) = 1u;          // SWRM_LINK_MANAGER_EE = CPU1
					*reinterpret_cast<volatile uint32_t *>(sva + 0x5060u) = 1u;          // SWRM_V2_0_CLK_CTRL_CLK_START
					*reinterpret_cast<volatile uint32_t *>(sva + 0x0314u) = 7u | (1u << 31);
					*reinterpret_cast<volatile uint32_t *>(sva + 0x0004u) = 1u;
					*reinterpret_cast<volatile uint32_t *>(sva + 0x0004u) = 2u;
					*reinterpret_cast<volatile uint32_t *>(sva + 0x5008u) = 0xFFFFFFFFu;
					*reinterpret_cast<volatile uint32_t *>(sva + 0x5004u) = 0x1FFFFu;
					*reinterpret_cast<volatile uint32_t *>(sva + 0x0004u) = 3u;
					__asm__ volatile("dsb sy" ::: "memory");
					for (unsigned i = 0; i < 200u && !(*reinterpret_cast<const volatile uint32_t *>(sva + 0x5064u) & 1u); ++i) {
						IOSleep(1);
					}
					IOSleep(50);
					const uint32_t mcpSt = *reinterpret_cast<const volatile uint32_t *>(sva + 0x5064u);
					const uint32_t slvSt = *reinterpret_cast<const volatile uint32_t *>(sva + 0x1090u);
					uint32_t id1 = *reinterpret_cast<const volatile uint32_t *>(sva + 0x0530u);
					uint32_t id2 = *reinterpret_cast<const volatile uint32_t *>(sva + 0x0534u);
					if (id1 == 0u && id2 == 0u) {
						id1 = *reinterpret_cast<const volatile uint32_t *>(sva + 0x0538u);
						id2 = *reinterpret_cast<const volatile uint32_t *>(sva + 0x053Cu);
					}
					__atomic_store_n(&gSwrMcpSt,  mcpSt, __ATOMIC_RELEASE);
					__atomic_store_n(&gWcdSlvSt,  slvSt, __ATOMIC_RELEASE);
					__atomic_store_n(&gWcdDevId1, id1,   __ATOMIC_RELEASE);
					__atomic_store_n(&gWcdDevId2, id2,   __ATOMIC_RELEASE);
					swrMap->release();
				}
			}
		}
		// Run one-shot Stage 2 AudioReach Secondary MI2S 750 Hz test tone once PRM & Dual CS35L41 are ready,
		// then publish IOService "NuwaAudio" so iOS mediaserverd/audiomxd can play real audio out of speakers.
		if (!toneDone && prmVoted && __atomic_load_n(&gPrmAckMask, __ATOMIC_ACQUIRE) == 0xFu &&
		    &nuwa_speaker_ready != nullptr && nuwa_speaker_ready()) {
			toneDone = true;
			runSpeakerToneTest(glink);
			(void)initAudioServiceShared();
		}
		glink.saveRingSnap();
		uint32_t cap = 0, mv = 0, ma = 0, temp = 0, st = 0;
		uint32_t uOn = 0, uMv = 0, uMa = 0, uMax = 0, uIcl = 0, uUsbType = 0, uType = 0;
		const bool okCap = glink.queryBattmgrProp(kOpBattPropGet, kBattPropCapacity, &cap);
		const bool okMv  = glink.queryBattmgrProp(kOpBattPropGet, kBattPropVoltNow, &mv);
		(void)glink.queryBattmgrProp(kOpBattPropGet, kBattPropCurrNow, &ma);
		// SM8550 qcom_battmgr: BATT_TEMP sits at prop 13 or 14 (centi-C or deci-C, ~10..80C);
		// prop 12 was returning 2000000 (2.0A charge current limit).
		uint32_t t13 = 0, t14 = 0;
		(void)glink.queryBattmgrProp(kOpBattPropGet, 13u, &t13);
		(void)glink.queryBattmgrProp(kOpBattPropGet, 14u, &t14);
		temp = (t14 >= 100u && t14 <= 8000u) ? t14 :
		       (t13 >= 100u && t13 <= 8000u) ? t13 : t14;
		(void)glink.queryBattmgrProp(kOpBattPropGet, kBattPropStatus, &st);
		(void)glink.queryBattmgrProp(kOpUsbPropGet, kUsbPropOnline, &uOn);
		(void)glink.queryBattmgrProp(kOpUsbPropGet, kUsbPropVoltNow, &uMv);
		(void)glink.queryBattmgrProp(kOpUsbPropGet, kUsbPropCurrNow, &uMa);
		(void)glink.queryBattmgrProp(kOpUsbPropGet, kUsbPropCurrMax, &uMax);
		(void)glink.queryBattmgrProp(kOpUsbPropGet, kUsbPropInputCurrLim, &uIcl);
		(void)glink.queryBattmgrProp(kOpUsbPropGet, kUsbPropType, &uUsbType);
		(void)glink.queryBattmgrProp(kOpUsbPropGet, kUsbPropAdapType, &uType);
		uint32_t bReal = 0, bSusp = 0;
		if (glink.queryBattmgrProp(kOpBoardPropGet, 0x07u, &bReal)) {
			__atomic_store_n(&gBoardRealType, bReal, __ATOMIC_RELEASE);
		}
		if (glink.queryBattmgrProp(kOpBoardPropGet, 0x2Au, &bSusp)) {
			__atomic_store_n(&gBoardInSusp, bSusp, __ATOMIC_RELEASE);
		}
		if (okCap && okMv) {
			gTelem.capacityPct  = (cap > 100u) ? (cap / 100u) : cap;
			gTelem.voltageMv    = (mv > 100000u) ? (mv / 1000u) : mv;
			gTelem.currentMa    = static_cast<int32_t>(ma) / 1000;
			int32_t rawT = static_cast<int32_t>(temp);
			if (rawT > 100000) rawT /= 10000;
			else if (rawT > 1000) rawT /= 10;
			gTelem.tempDeciC    = rawT;
			gTelem.battStatus   = st;
			gTelem.usbOnline    = uOn;
			gTelem.usbVoltMv    = (uMv > 100000u) ? (uMv / 1000u) : uMv;
			gTelem.usbCurrMa    = (uMa > 100000u) ? (uMa / 1000u) : uMa;
			gTelem.usbCurrMaxMa = (uMax > 100000u) ? (uMax / 1000u) : uMax;
			__atomic_store_n(&gUsbIclMa, (uIcl >= 10000u) ? (uIcl / 1000u) : uIcl, __ATOMIC_RELEASE);
			__atomic_store_n(&gUsbTypeRaw, uUsbType, __ATOMIC_RELEASE);
			gTelem.usbAdapType  = uType;
			gTelem.pollCount++;
			__atomic_store_n(&gTelem.valid, 1u, __ATOMIC_RELEASE);
			__atomic_store_n(&gStage, 5u, __ATOMIC_RELEASE);

			// Apply USB input current limit strictly per ShengBattmgr.c:122-145:
			// write ONLY prop 5 (kUsbPropInputCurrLim), never read-only prop 4 (kUsbPropCurrMax).
			// SDP (port==1) requests 900 mA (within SDP voter cap); CDP (port==3) requests 1500 mA.
			// For SDP, also apply Xiaomi XM_PROP_MTBF_CURRENT (Owner=32778, op=0x51, prop=0x55, mA)
			// with periodic keep-alive while VBUS >= 4600 mV (ADSP hardware AICL remains active).
			const uint32_t port = (uType != 0u) ? uType : uUsbType;
			const uint32_t sdpMa = __atomic_load_n(&gUsbSdpLimitMa, __ATOMIC_RELAXED);
			if (uOn != 0u) {
				const uint32_t curIclMa = __atomic_load_n(&gUsbIclMa, __ATOMIC_RELAXED);
				uint32_t wantMa = 0u;
				if (port == 1u && sdpMa > 0u) {
					wantMa = (sdpMa > 900u) ? 900u : sdpMa;
				} else if (port == 3u) {
					wantMa = 1500u;
				}
				static uint32_t iclRetryCnt = 0u;
				static uint32_t lastPort = 0u;
				if (port != lastPort || wantMa != lastAppliedLimitMa) {
					lastPort = port;
					iclRetryCnt = 0u;
				}
				const bool iclNeeded = (wantMa > 0u && curIclMa + 100u < wantMa && iclRetryCnt < 3u);
				if (wantMa > 0u && (wantMa != lastAppliedLimitMa || (iclNeeded && (gTelem.pollCount % 3u) == 0u))) {
					if (wantMa == lastAppliedLimitMa) ++iclRetryCnt;
					const bool ok5 = glink.setBattmgrProp(kOpUsbPropSet, kUsbPropInputCurrLim, wantMa * 1000u);
					__atomic_store_n(&gUsbSetMask, ok5 ? 2u : 0u, __ATOMIC_RELEASE);
					if (ok5) {
						lastAppliedLimitMa = wantMa;
						__atomic_store_n(&gChgBoostApplied, wantMa, __ATOMIC_RELEASE);
					}
				}
				// Xiaomi XM_PROP_MTBF_CURRENT (0x5D / 93 on SM8550): readback via op=0x50; on SDP write 1500 mA via op=0x51
				// with ~15s periodic keep-alive while VBUS >= 4600 mV.
				uint32_t mtbfRb = 0u;
				if (glink.queryBattmgrProp(kOpBoardPropGet, kXmPropMtbfCurrent, &mtbfRb)) {
					__atomic_store_n(&gXmMtbfVal, mtbfRb, __ATOMIC_RELEASE);
				}
				const uint32_t mtbfTarget = __atomic_load_n(&gXmMtbfTargetMa, __ATOMIC_RELAXED);
				if (port == 1u && mtbfTarget > 0u && gTelem.usbVoltMv >= 4600u &&
				    (mtbfRb != mtbfTarget || (gTelem.pollCount % 5u) == 1u)) {
					const bool okMtbf = glink.setBattmgrProp(kOpBoardPropSet, kXmPropMtbfCurrent, mtbfTarget);
					__atomic_store_n(&gXmMtbfSetOk, okMtbf ? 1u : 0u, __ATOMIC_RELEASE);
					if (okMtbf && glink.queryBattmgrProp(kOpBoardPropGet, kXmPropMtbfCurrent, &mtbfRb)) {
						__atomic_store_n(&gXmMtbfVal, mtbfRb, __ATOMIC_RELEASE);
					}
				}
			}
			// Append A: Xiaomi PD/PPS HMAC charge authentication framework (ShengChargeAuth).
			// Strictly runs only on PD attachments (usb_type 6/7/8); zero effect on BC 1.2 CDP/SDP.
			{
				if (!gChargeAuth.enabled) {
					const ShengChargeCrypto crypto = { nuwaChargeRandom, nuwaChargeHmac };
					sheng_charge_auth_init(&gChargeAuth, &crypto);
				}
				uint64_t nowNs = 0;
				absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
				const uint64_t nowMs = nowNs / 1000000ULL;
				sheng_charge_auth_observe(&gChargeAuth, uOn != 0u ? 1 : 0, static_cast<int>(uUsbType), nowMs);
				for (unsigned step = 0; step < 4u; ++step) {
					uint8_t authReq[SHENG_CHARGE_REQUEST_BYTES];
					const uint32_t reqLen = sheng_charge_auth_next(&gChargeAuth, nowMs, authReq);
					if (reqLen == 0u) break;
					uint8_t authRsp[128];
					uint32_t rspLen = 0;
					if (glink.exchangeBattmgrRaw(authReq, reqLen, authRsp, sizeof(authRsp), &rspLen)) {
						(void)sheng_charge_auth_receive(&gChargeAuth, authRsp, rspLen, nowMs);
					} else {
						sheng_charge_auth_timeout(&gChargeAuth, nowMs);
						break;
					}
				}
			}
		}
		if (__atomic_load_n(&gXmScanReq, __ATOMIC_ACQUIRE) == 1u) {
			size_t pos = 0;
			gXmScanBuf[0] = '\0';
			for (uint32_t pid = 0u; pid < 96u && pos + 24u < sizeof(gXmScanBuf); ++pid) {
				uint32_t val = 0;
				if (glink.queryBattmgrProp(kOpBoardPropGet, pid, &val)) {
					int n = snprintf(gXmScanBuf + pos, sizeof(gXmScanBuf) - pos, " %x=%u", pid, val);
					if (n > 0) pos += static_cast<size_t>(n);
				}
			}
			__atomic_store_n(&gXmScanReq, 2u, __ATOMIC_RELEASE);
		}
		glink.saveRingSnap();
		for (unsigned slice = 0; slice < 600u; ++slice) {
			const uint32_t want = __atomic_load_n(&gAudioWant, __ATOMIC_ACQUIRE);
			if (want & NuwaAudioInputRunning) {
				serveAudioInputSession(glink);
				break;
			}
			if (want & NuwaAudioOutputRunning) {
				serveAudioOutputSession(glink);
				if ((__atomic_load_n(&gAudioWant, __ATOMIC_ACQUIRE) & NuwaAudioInputRunning) != 0u) {
					serveAudioInputSession(glink);
					break;
				}
				/* Stay responsive for rapid follow-up UI key-clicks before blocking on battmgr RPCs. */
				if (slice < 560u) { slice = 560u; continue; }
				break;
			}
			IOSleep(5);
		}
	}
}

}  // namespace

extern "C" void nuwa_adsp_start(void) {
	unsigned en = 2u;
	(void)PE_parse_boot_argn("nuwa-adsp", &en, sizeof(en));
	if (en == 0u) {
		__atomic_store_n(&gAdspLun4Done, 1u, __ATOMIC_RELEASE);
		return;
	}
	if (__atomic_exchange_n(&gStarted, 1u, __ATOMIC_ACQ_REL) != 0u) return;
	unsigned sdpMa = 900u;
	(void)PE_parse_boot_argn("nuwa-usb-sdp-ma", &sdpMa, sizeof(sdpMa));
	__atomic_store_n(&gUsbSdpLimitMa, sdpMa, __ATOMIC_RELEASE);
	unsigned mtbfMa = 1500u;
	(void)PE_parse_boot_argn("nuwa-xm-mtbf", &mtbfMa, sizeof(mtbfMa));
	__atomic_store_n(&gXmMtbfTargetMa, mtbfMa, __ATOMIC_RELEASE);
	__atomic_store_n(&gAdspMode, en, __ATOMIC_RELEASE);
	thread_t th = THREAD_NULL;
	if (kernel_thread_start(adspThreadEntry, nullptr, &th) == KERN_SUCCESS && th != THREAD_NULL) {
		thread_deallocate(th);
	} else {
		__atomic_store_n(&gAdspLun4Done, 1u, __ATOMIC_RELEASE);
	}
}

extern "C" bool nuwa_adsp_lun4_done(void) {
	return __atomic_load_n(&gAdspLun4Done, __ATOMIC_ACQUIRE) != 0u;
}

extern "C" bool nuwa_adsp_get_telemetry(struct NuwaBattmgrTelemetry *out) {
	if (!out || __atomic_load_n(&gTelem.valid, __ATOMIC_ACQUIRE) == 0u) return false;
	*out = gTelem;
	return true;
}

extern "C" void nuwa_adsp_get_glink_ring(uint32_t out[4]) {
	if (!out) return;
	out[0] = __atomic_load_n(&gGlinkRingSnap[0], __ATOMIC_RELAXED);
	out[1] = __atomic_load_n(&gGlinkRingSnap[1], __ATOMIC_RELAXED);
	out[2] = __atomic_load_n(&gGlinkRingSnap[2], __ATOMIC_RELAXED);
	out[3] = __atomic_load_n(&gGlinkRingSnap[3], __ATOMIC_RELAXED);
}

extern "C" void nuwa_adsp_status_row(char *buf, size_t cap) {
	if (!buf || !cap) return;
	const uint32_t st = __atomic_load_n(&gStage, __ATOMIC_ACQUIRE);
	if (__atomic_load_n(&gTelem.valid, __ATOMIC_ACQUIRE)) {
		snprintf(buf, cap,
		         "ADSP st=%u bat=%u%% %umV %dmA %d.%dC usb=%u/%umV/%umA(max%u/icl%u/lim%u/m%u/t%u,%u/b%u,%u/mtbf%u,%u) spf=%u prm=%x swr=%x/%x wcd=%x/%x/%x tone=%u/%u/%u/%x mic=%u/%u/%u/%u/%u n=%u",
		         st, gTelem.capacityPct, gTelem.voltageMv, gTelem.currentMa,
		         gTelem.tempDeciC / 10, (gTelem.tempDeciC >= 0 ? gTelem.tempDeciC : -gTelem.tempDeciC) % 10,
		         gTelem.usbOnline, gTelem.usbVoltMv, gTelem.usbCurrMa,
		         gTelem.usbCurrMaxMa, __atomic_load_n(&gUsbIclMa, __ATOMIC_RELAXED),
		         __atomic_load_n(&gChgBoostApplied, __ATOMIC_RELAXED),
		         __atomic_load_n(&gUsbSetMask, __ATOMIC_RELAXED),
		         __atomic_load_n(&gUsbTypeRaw, __ATOMIC_RELAXED), gTelem.usbAdapType,
		         __atomic_load_n(&gBoardRealType, __ATOMIC_RELAXED),
		         __atomic_load_n(&gBoardInSusp, __ATOMIC_RELAXED),
		         __atomic_load_n(&gXmMtbfVal, __ATOMIC_RELAXED),
		         __atomic_load_n(&gXmMtbfSetOk, __ATOMIC_RELAXED),
		         __atomic_load_n(&gSpfState, __ATOMIC_RELAXED),
		         __atomic_load_n(&gPrmAckMask, __ATOMIC_RELAXED),
		         __atomic_load_n(&gSwrHwVer, __ATOMIC_RELAXED),
		         __atomic_load_n(&gSwrMcpSt, __ATOMIC_RELAXED),
		         __atomic_load_n(&gWcdSlvSt, __ATOMIC_RELAXED),
		         __atomic_load_n(&gWcdDevId1, __ATOMIC_RELAXED),
		         __atomic_load_n(&gWcdDevId2, __ATOMIC_RELAXED),
		         __atomic_load_n(&gToneStage, __ATOMIC_RELAXED),
		         __atomic_load_n(&gToneSent, __ATOMIC_RELAXED),
		         __atomic_load_n(&gToneDone, __ATOMIC_RELAXED),
		         __atomic_load_n(&gToneErr, __ATOMIC_RELAXED),
		         __atomic_load_n(&gMicCapStage, __ATOMIC_RELAXED),
		         __atomic_load_n(&gMicCapDone, __ATOMIC_RELAXED),
		         __atomic_load_n(&gMicCapBytes, __ATOMIC_RELAXED),
		         __atomic_load_n(&gMicCapPeak, __ATOMIC_RELAXED),
		         __atomic_load_n(&gMicCapNz, __ATOMIC_RELAXED),
		         gTelem.pollCount);
	} else {
		snprintf(buf, cap, "ADSP st=%u dtb=%d qmp=%d adsp=%d glink=%d arc=%u smp2p=%x rc=%u/%u/%u(%s)",
		         st, __atomic_load_n(&gDtbRc, __ATOMIC_RELAXED),
		         __atomic_load_n(&gQmpRc, __ATOMIC_RELAXED),
		         __atomic_load_n(&gAdspRc, __ATOMIC_RELAXED),
		         __atomic_load_n(&gGlinkRc, __ATOMIC_RELAXED),
		         __atomic_load_n(&gArcVotesOk, __ATOMIC_RELAXED),
		         __atomic_load_n(&gSmp2pState, __ATOMIC_RELAXED),
		         __atomic_load_n(&gGlinkRemoteCid, __ATOMIC_RELAXED),
		         __atomic_load_n(&gGlinkRemoteIid, __ATOMIC_RELAXED),
		         __atomic_load_n(&gGlinkOpenCnt, __ATOMIC_RELAXED),
		         gGlinkLastChan);
	}
}

extern "C" IOBufferMemoryDescriptor *nuwa_audio_memory(uint32_t type) {
	if (!__atomic_load_n(&gAudioServing, __ATOMIC_ACQUIRE)) return nullptr;
	IOBufferMemoryDescriptor *m = (type == NuwaAudioMemoryControl) ? gAudioCtlMem :
	                              (type == NuwaAudioMemoryOutput)  ? gAudioOutMem :
	                              (type == NuwaAudioMemoryInput)   ? gAudioInMem  : nullptr;
	if (m) m->retain();
	return m;
}

extern "C" int nuwa_adsp_mic_test(uint32_t durationMs, uint32_t *outFrames, uint32_t *outPeriods,
                                   uint32_t *outNonZero, int32_t *outPeak) {
	if (!__atomic_load_n(&gAudioServing, __ATOMIC_ACQUIRE) || !gAudioCtl || !gAudioInRing) return -19;
	if (durationMs < 50u) durationMs = 50u;
	if (durationMs > 1000u) durationMs = 1000u;
	const uint64_t f0 = gAudioCtl->in_frames;
	const uint32_t p0 = __atomic_load_n(&gAudioServedInPeriods, __ATOMIC_RELAXED);
	const uint64_t w0 = gAudioCtl->in_written;
	__atomic_or_fetch(&gAudioWant, NuwaAudioInputRunning, __ATOMIC_ACQ_REL);
	// Wait up to 3.5s for adspThreadEntry to finish any in-flight battmgr RPC and start SPF capture
	for (unsigned w = 0; w < 175u; ++w) {
		if ((__atomic_load_n(&gAudioCtl->state, __ATOMIC_ACQUIRE) & NuwaAudioInputRunning) != 0u) {
			break;
		}
		IOSleep(20);
	}
	IOSleep(durationMs);
	__atomic_and_fetch(&gAudioWant, ~NuwaAudioInputRunning, __ATOMIC_ACQ_REL);
	const uint64_t f1 = gAudioCtl->in_frames;
	const uint32_t p1 = __atomic_load_n(&gAudioServedInPeriods, __ATOMIC_RELAXED);
	const uint64_t w1 = gAudioCtl->in_written;
	uint32_t nz = 0u;
	int32_t pk = 0;
	const uint64_t n = (w1 > w0) ? ((w1 - w0 > NUWA_AUDIO_RING_FRAMES) ? NUWA_AUDIO_RING_FRAMES : (w1 - w0)) : 0ULL;
	for (uint64_t i = 0; i < n; ++i) {
		const int16_t s = gAudioInRing[static_cast<uint32_t>((w0 + i) & (NUWA_AUDIO_RING_FRAMES - 1u))];
		if (s != 0) nz++;
		const int32_t a = (s < 0) ? -static_cast<int32_t>(s) : static_cast<int32_t>(s);
		if (a > pk) pk = a;
	}
	if (outFrames) *outFrames = static_cast<uint32_t>(f1 - f0);
	if (outPeriods) *outPeriods = p1 - p0;
	if (outNonZero) *outNonZero = nz;
	if (outPeak) *outPeak = pk;
	return 0;
}

extern "C" int nuwa_audio_request(uint32_t selector) {
	if (!__atomic_load_n(&gAudioServing, __ATOMIC_ACQUIRE)) return -1;
	switch (selector) {
	case NuwaAudioStartOutput: __atomic_or_fetch(&gAudioWant, NuwaAudioOutputRunning, __ATOMIC_ACQ_REL); return 0;
	case NuwaAudioStopOutput:  __atomic_and_fetch(&gAudioWant, ~NuwaAudioOutputRunning, __ATOMIC_ACQ_REL); return 0;
	case NuwaAudioStartInput:  __atomic_or_fetch(&gAudioWant, NuwaAudioInputRunning, __ATOMIC_ACQ_REL); return 0;
	case NuwaAudioStopInput:   __atomic_and_fetch(&gAudioWant, ~NuwaAudioInputRunning, __ATOMIC_ACQ_REL); return 0;
	default: return -1;
	}
}

extern "C" void nuwa_audio_status_row(char *buf, size_t cap) {
	if (!buf || !cap) return;
	const int32_t s0 = (&nuwa_audio_service_stats != nullptr) ? __atomic_load_n(&nuwa_audio_service_stats[0], __ATOMIC_RELAXED) : 0;
	const int32_t s1 = (&nuwa_audio_service_stats != nullptr) ? __atomic_load_n(&nuwa_audio_service_stats[1], __ATOMIC_RELAXED) : 0;
	const int32_t s3 = (&nuwa_audio_service_stats != nullptr) ? __atomic_load_n(&nuwa_audio_service_stats[3], __ATOMIC_RELAXED) : 0;
	const int32_t s5 = (&nuwa_audio_service_stats != nullptr) ? __atomic_load_n(&nuwa_audio_service_stats[5], __ATOMIC_RELAXED) : 0;
	if (!gAudioCtl) {
		snprintf(buf, cap, "AUD svc=%d/%d/%d/%d serving=0", s0, s1, s3, s5);
		return;
	}
	const NuwaAudioDiag *dg = reinterpret_cast<const NuwaAudioDiag *>(
	    reinterpret_cast<const uint8_t *>(gAudioCtl) + NUWA_AUDIO_DIAG_OFFSET);
	char unk[80];
	size_t uo = 0;
	const uint32_t total = dg->count < NUWA_AUDIO_DIAG_SLOTS ? dg->count : NUWA_AUDIO_DIAG_SLOTS;
	uint32_t emitted = 0u;
	for (uint32_t pass = 0u; pass < 2u && emitted < 6u; ++pass) {
		for (uint32_t i = 0u; i < total && emitted < 6u && uo + 12u < sizeof(unk); ++i) {
			const uint32_t v = dg->selector[i];
			const uint32_t w = dg->where[i];
			const bool isThrow = (w == 0xEE000000u);
			if ((pass == 0u) != isThrow) continue;
			if (emitted) unk[uo++] = ',';
			if (isThrow) {
				uo += static_cast<size_t>(snprintf(unk + uo, sizeof(unk) - uo, "T:%x", v));
			} else {
				auto ch = [](uint32_t x) -> char { return (x >= 32u && x < 127u) ? static_cast<char>(x) : '.'; };
				unk[uo++] = ch(v >> 24); unk[uo++] = ch((v >> 16) & 0xFFu);
				unk[uo++] = ch((v >> 8) & 0xFFu); unk[uo++] = ch(v & 0xFFu);
			}
			emitted++;
		}
	}
	unk[uo] = '\0';
	char va[128];
	size_t vo = 0;
	const uint32_t vlen = dg->va_path_len < (sizeof(va) - 1u) ? dg->va_path_len : (sizeof(va) - 1u);
	for (uint32_t i = 0; i < vlen && i < sizeof(dg->va_path); ++i) {
		const char c = dg->va_path[i];
		va[vo++] = (c >= 32 && c < 127) ? c : '.';
	}
	va[vo] = '\0';
	const uint32_t micErr = __atomic_load_n(&gMicSrvErr, __ATOMIC_RELAXED);
	if (micErr > 0u) {
		snprintf(buf, cap,
		         "AUD svc=%d/%d/%d/%d ld=%u vol=%u/%u m=%u io=%u/%u wr=%u/%u pk=%u clk=%u/%d sp=%u/%u/%u in=%u/%u act=%u/%u unk=%u(%s) va=[%s]",
		         s0, s1, s3, s5, dg->loads, dg->volume_milli, dg->volume_sets, dg->muted,
		         dg->start_io_calls, dg->stop_io_calls, dg->writes, dg->frames_total,
		         dg->mix_peak, dg->host_clock, dg->host_clock_result,
		         __atomic_load_n(&gAudioServedPeriods, __ATOMIC_RELAXED),
		         __atomic_load_n(&gAudioServedInPeriods, __ATOMIC_RELAXED),
		         micErr,
		         dg->in_reads, dg->in_misses, dg->act_writes, dg->act_signals, dg->count, unk, va);
	} else {
		snprintf(buf, cap,
		         "AUD svc=%d/%d/%d/%d ld=%u vol=%u/%u m=%u io=%u/%u wr=%u/%u pk=%u clk=%u/%d sp=%u/%u in=%u/%u act=%u/%u unk=%u(%s) va=[%s]",
		         s0, s1, s3, s5, dg->loads, dg->volume_milli, dg->volume_sets, dg->muted,
		         dg->start_io_calls, dg->stop_io_calls, dg->writes, dg->frames_total,
		         dg->mix_peak, dg->host_clock, dg->host_clock_result,
		         __atomic_load_n(&gAudioServedPeriods, __ATOMIC_RELAXED),
		         __atomic_load_n(&gAudioServedInPeriods, __ATOMIC_RELAXED),
		         dg->in_reads, dg->in_misses, dg->act_writes, dg->act_signals, dg->count, unk, va);
	}
}

extern "C" int nuwa_adsp_xm_scan(char *buf, size_t cap) {
	if (!buf || !cap) return -1;
	uint32_t st = __atomic_load_n(&gXmScanReq, __ATOMIC_ACQUIRE);
	if (st == 0u) {
		__atomic_store_n(&gXmScanReq, 1u, __ATOMIC_RELEASE);
		snprintf(buf, cap, "XM scan queued (re-run xm-scan in 2s)\r\n");
		return 1;
	}
	if (st == 1u) {
		snprintf(buf, cap, "XM scan in progress\r\n");
		return 1;
	}
	snprintf(buf, cap, "XM:%s\r\n", gXmScanBuf);
	__atomic_store_n(&gXmScanReq, 0u, __ATOMIC_RELEASE);
	return 0;
}

extern "C" void nuwa_charge_auth_status_row(char *buf, size_t cap) {
	if (!buf || !cap) return;
	snprintf(buf, cap, "AUTH en=%u st=%u on=%u gv=%x av=%x rd=%u wr=%u err=%u to=%u res=%d",
	         static_cast<unsigned>(gChargeAuth.enabled),
	         static_cast<unsigned>(gChargeAuth.state),
	         static_cast<unsigned>(gChargeAuth.online),
	         static_cast<unsigned>(gChargeAuth.gauge_verified),
	         static_cast<unsigned>(gChargeAuth.adapter_verified),
	         static_cast<unsigned>(gChargeAuth.reads),
	         static_cast<unsigned>(gChargeAuth.writes),
	         static_cast<unsigned>(gChargeAuth.errors),
	         static_cast<unsigned>(gChargeAuth.timeouts),
	         static_cast<int>(gChargeAuth.result));
}
