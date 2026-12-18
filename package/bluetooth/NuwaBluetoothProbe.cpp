/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8550 WCN7850 Bluetooth UART14 / QCA HCI bring-up for nuwa (Xiaomi 13 Pro).
 * Adapted from pubglite55-UniXNU-nuwa/package/BluetoothProbe.cpp (BSD-2-Clause-Patent)
 * and Kerfand-UniXNU-fuxi/drivers/QcaBluetooth/src/qbt_geni.c (GPL-2.0-only).
 * Reuses NuwaWifi's WCN7850 RPMh VRM rails + Sm8550Platform Sm8550GeniUart/Sm8550Gcc +
 * NuwaModemFat LUN4 bluetooth_b/bluetooth_a firmware reader (zero gpuaddon bloat).
 * Default ON (opt-out via boot-arg nuwa-bt=0; zero default BOOT_ARGS cost). */

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>
#include <sys/errno.h>

#include "qbt_geni.h"
#include "qbt_transport.h"
#include "Sm8550GeniUart.h"
#include "../nuwa-touch/SmmuBypass.h"
#include "../adsp/NuwaModemFat.h"

extern "C" {
int armcpu_spi_attach(uint32_t intid, bool edge, void (*fn)(void *), void *arg,
                      uint32_t *outGic, uint64_t *outMeta);
int armcpu_spi_mask(uint32_t intid, bool masked);
bool sm8550_apps_smmu_lock(void);
void sm8550_apps_smmu_unlock(void);
int native_ufs_read_lun_blocks(uint8_t lun, uint64_t lba, uint32_t blocks, void *dst);
bool nuwa_wifi_wcn_ready(void) __attribute__((weak_import));
bool nuwa_adsp_lun4_done(void) __attribute__((weak_import));
}

namespace {

constexpr unsigned kBtEnable = 81u;
constexpr unsigned kSwCtrl   = 82u;
constexpr uint32_t kBtEnableCfg = (7u << 6) | (1u << 9); // 16 mA, no bias, output
constexpr uint32_t kDmaBytes = 32768u;

static_assert(QBT_GENI_TX_SIZE <= 4096u &&
              4096u + QBT_GENI_RX_COUNT * QBT_GENI_RX_SIZE <= kDmaBytes,
              "GENI buffers exceed UART DMA window");

struct Region {
	IOMemoryMap *map = nullptr;
	volatile uint32_t *va = nullptr;
};

static bool mapRegion(Region &r, uint64_t base, size_t bytes) {
	if (r.va) return true;
	IODeviceMemory *mem = IODeviceMemory::withRange(base, bytes);
	r.map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (mem) mem->release();
	r.va = r.map ? reinterpret_cast<volatile uint32_t *>(r.map->getVirtualAddress()) : nullptr;
	return r.va != nullptr;
}

static inline void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }

static uint64_t nowNs(void *) {
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}

// Simple H4 RX ring buffer fed by qbt_geni_service()
constexpr size_t kRxRingCap = 4096u;
struct NuwaBtState {
	Region gcc, uart, wrapper, tlmm, smmu;
	IOBufferMemoryDescriptor *dma = nullptr;
	struct smmu_plan domain = {};
	uint64_t dmaPa = 0;
	struct qbt_geni geni = {};
	uint32_t pending = 0;
	uint32_t started = 0;
	bool serialIrq = false;
	bool dmaAttached = false;
	bool ready = false;
	volatile uint32_t powerReq = 0; // 0=none, 1=on, 2=off

	// Ring buffer for incoming H4 bytes
	uint8_t rxRing[kRxRingCap] = {};
	uint32_t rxHead = 0;
	uint32_t rxTail = 0;

	// Telemetry
	volatile uint32_t stage = 0; // 0=idle,1=wait_wcn,2=hw,3=ver,4=baud,5=fw,6=reset,7=ready,99=err
	volatile int32_t err = 0;
	uint32_t productId = 0;
	uint32_t socId = 0;
	uint16_t romVer = 0;
	uint16_t patchVer = 0;
	uint16_t boardId = 0;
	uint32_t baud = 115200;
	uint32_t tlvSent = 0;
	uint32_t fwLoaded = 0; // bit0=rampatch, bit1=nvm
	uint32_t hciResetOk = 0;
	uint32_t bdAddrOk = 0;
	uint8_t bdAddr[6] = {};
	char fwPart[16] = {};
	char nvmName[24] = {};
	uint32_t fatDiag = 0;
};

static NuwaBtState gBt;

static void wakeWorker(void *) {
	__atomic_store_n(&gBt.pending, 1u, __ATOMIC_RELEASE);
	thread_wakeup((event_t)&gBt.pending);
}

static void waitUntil(uint64_t deadline) {
	if (__atomic_exchange_n(&gBt.pending, 0u, __ATOMIC_ACQ_REL)) return;
	uint64_t absDl = 0;
	nanoseconds_to_absolutetime(deadline, &absDl);
	assert_wait_deadline((event_t)&gBt.pending, THREAD_UNINT, absDl);
	if (__atomic_exchange_n(&gBt.pending, 0u, __ATOMIC_ACQ_REL)) {
		clear_wait(current_thread(), THREAD_AWAKENED);
	} else {
		thread_block(THREAD_CONTINUE_NULL);
	}
}

static uint32_t urd(void *, uint32_t reg) { return gBt.uart.va[reg / 4u]; }
static void uwr(void *, uint32_t reg, uint32_t val) { gBt.uart.va[reg / 4u] = val; barrier(); }
static uint32_t grd(void *, uint32_t reg) { return gBt.gcc.va[reg / 4u]; }
static void gwr(void *, uint32_t reg, uint32_t val) { gBt.gcc.va[reg / 4u] = val; barrier(); }
static void delayUs(void *, unsigned us) { IODelay(us); }
static void dmaBarrier(void *) { barrier(); }

static void dmaSync(void *, const struct qbt_dma_buffer *buf, size_t bytes, bool device, bool tx) {
	if (bytes && (device || !tx)) {
		uint64_t ctr = 0;
		__asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
		size_t line = 4u << ((ctr >> 16) & 15u);
		uintptr_t at = reinterpret_cast<uintptr_t>(buf->bytes) & ~(line - 1u);
		uintptr_t end = reinterpret_cast<uintptr_t>(buf->bytes) + bytes;
		for (; at < end; at += line) {
			if (tx) __asm__ volatile("dc cvac, %0" :: "r"(at) : "memory");
			else if (device) __asm__ volatile("dc civac, %0" :: "r"(at) : "memory");
			else __asm__ volatile("dc ivac, %0" :: "r"(at) : "memory");
		}
	}
	barrier();
}

static uint32_t srd(void *, unsigned reg) { return gBt.smmu.va[reg / 4u]; }
static void swr(void *, unsigned reg, uint32_t val) { gBt.smmu.va[reg / 4u] = val; barrier(); }

static void irqMask(void *, bool masked) {
	if (gBt.serialIrq) (void)armcpu_spi_mask(SM8550_UART14_INTID, masked);
}

static void serialIrq(void *) { qbt_geni_irq(&gBt.geni); }

static void configPin(unsigned gpio, uint32_t cfg, int out = -1) {
	if (out >= 0) gBt.tlmm.va[(gpio * 4096u + 4u) / 4u] = out ? 2u : 0u;
	gBt.tlmm.va[(gpio * 4096u) / 4u] = cfg;
	barrier();
}

static size_t rxPush(void *, const uint8_t *bytes, size_t n) {
	if (__atomic_load_n(&gBt.ready, __ATOMIC_ACQUIRE)) {
		return qbt_transport_receive(bytes, static_cast<uint32_t>(n));
	}
	size_t pushed = 0;
	while (pushed < n) {
		uint32_t next = (gBt.rxHead + 1u) % kRxRingCap;
		if (next == gBt.rxTail) break;
		gBt.rxRing[gBt.rxHead] = bytes[pushed++];
		gBt.rxHead = next;
	}
	return pushed;
}

static int transportPower(void *, bool on) {
	__atomic_store_n(&gBt.powerReq, on ? 1u : 2u, __ATOMIC_RELEASE);
	wakeWorker(nullptr);
	return 0;
}

static uint32_t rxAvail() {
	return (gBt.rxHead + kRxRingCap - gBt.rxTail) % kRxRingCap;
}

static bool rxPop(uint8_t *out) {
	if (gBt.rxHead == gBt.rxTail) return false;
	*out = gBt.rxRing[gBt.rxTail];
	gBt.rxTail = (gBt.rxTail + 1u) % kRxRingCap;
	return true;
}

static void rxFlush() {
	gBt.rxHead = gBt.rxTail = 0;
}

static void pumpOnce() {
	if (qbt_geni_service(&gBt.geni)) wakeWorker(nullptr);
}

static bool writeAll(const uint8_t *data, size_t len, uint64_t timeoutMs) {
	uint64_t end = nowNs(nullptr) + timeoutMs * 1000000ULL;
	size_t off = 0;
	while (off < len) {
		pumpOnce();
		size_t n = qbt_geni_write(&gBt.geni, data + off, len - off);
		off += n;
		if (off >= len) break;
		if (gBt.geni.state == QBT_GENI_FAILED) return false;
		if (nowNs(nullptr) >= end) return false;
		uint64_t dl = nowNs(nullptr) + 2000000ULL;
		if (dl > end) dl = end;
		waitUntil(dl);
	}
	return true;
}

static bool drainTx(uint64_t timeoutMs) {
	uint64_t end = nowNs(nullptr) + timeoutMs * 1000000ULL;
	while (!qbt_geni_drained(&gBt.geni)) {
		pumpOnce();
		if (gBt.geni.state == QBT_GENI_FAILED) return false;
		if (nowNs(nullptr) >= end) return false;
		uint64_t dl = nowNs(nullptr) + 1000000ULL;
		if (dl > end) dl = end;
		waitUntil(dl);
	}
	return true;
}

// Read one complete HCI H4 event (type=0x04) skipping IBS bytes (0xFC/0xFD/0xFE).
static bool readHciEvent(uint8_t *evCode, uint8_t *params, uint8_t *paramLen, uint64_t timeoutMs) {
	uint64_t end = nowNs(nullptr) + timeoutMs * 1000000ULL;
	enum { kSync, kCode, kLen, kBody } st = kSync;
	uint8_t code = 0, plen = 0, got = 0;
	while (nowNs(nullptr) < end) {
		pumpOnce();
		uint8_t b = 0;
		while (rxPop(&b)) {
			if (st == kSync) {
				if (b == 0xFDu) {
					uint8_t ack = 0xFCu;
					(void)qbt_geni_write(&gBt.geni, &ack, 1u);
					continue;
				}
				if (b == 0xFCu || b == 0xFEu) continue;
				if (b == 0x04u) st = kCode;
			} else if (st == kCode) {
				code = b;
				st = kLen;
			} else if (st == kLen) {
				plen = b;
				got = 0;
				if (plen == 0u) {
					*evCode = code;
					*paramLen = 0u;
					return true;
				}
				st = kBody;
			} else {
				params[got++] = b;
				if (got == plen) {
					*evCode = code;
					*paramLen = plen;
					return true;
				}
			}
		}
		if (gBt.geni.state == QBT_GENI_FAILED) return false;
		uint64_t dl = nowNs(nullptr) + 2000000ULL;
		if (dl > end) dl = end;
		waitUntil(dl);
	}
	return false;
}

// Send an HCI command (0x01, op_lo, op_hi, len, payload...) and wait for Command Complete (0x0E)
// or specific vendor event (expectEv != 0).
static int hciCmdSync(uint16_t opcode, const uint8_t *payload, uint8_t plen,
                      uint8_t expectEv, uint8_t *outBuf, uint8_t *outLen, uint64_t timeoutMs) {
	uint8_t frame[260];
	frame[0] = 0x01u;
	frame[1] = static_cast<uint8_t>(opcode & 0xFFu);
	frame[2] = static_cast<uint8_t>(opcode >> 8);
	frame[3] = plen;
	if (plen && payload) memcpy(frame + 4u, payload, plen);
	if (!writeAll(frame, 4u + plen, timeoutMs)) return -EIO;

	uint64_t end = nowNs(nullptr) + timeoutMs * 1000000ULL;
	while (nowNs(nullptr) < end) {
		uint8_t ev = 0, elen = 0;
		uint8_t ep[256];
		uint64_t remMs = (end - nowNs(nullptr)) / 1000000ULL;
		if (remMs == 0u) remMs = 1u;
		if (!readHciEvent(&ev, ep, &elen, remMs)) return -ETIMEDOUT;
		if (expectEv != 0u) {
			if (ev == expectEv) {
				if (outBuf && outLen) {
					uint8_t copy = elen < *outLen ? elen : *outLen;
					memcpy(outBuf, ep, copy);
					*outLen = copy;
				}
				return 0;
			}
			// Also accept Command Complete with error status for early abort
			if (ev == 0x0Eu && elen >= 4u) {
				uint16_t rop = static_cast<uint16_t>(ep[1]) | (static_cast<uint16_t>(ep[2]) << 8);
				if (rop == opcode && ep[3] != 0u) return -EIO;
			}
		} else {
			if (ev == 0x0Eu && elen >= 4u) {
				uint16_t rop = static_cast<uint16_t>(ep[1]) | (static_cast<uint16_t>(ep[2]) << 8);
				if (rop == opcode) {
					if (outBuf && outLen) {
						uint8_t pay = elen - 3u;
						uint8_t copy = pay < *outLen ? pay : *outLen;
						memcpy(outBuf, ep + 3u, copy);
						*outLen = copy;
					}
					return ep[3] == 0u ? 0 : -EIO;
				}
			}
		}
	}
	return -ETIMEDOUT;
}

static int quiesceGeni() {
	uint64_t end = nowNs(nullptr) + 40000000ULL;
	for (;;) {
		int e = qbt_geni_quiesce(&gBt.geni);
		if (e == 0) return 0;
		if (e != -EINPROGRESS && e != -EBUSY) return e;
		pumpOnce();
		if (gBt.geni.state == QBT_GENI_STOPPED) return 0;
		if (nowNs(nullptr) >= end) return -ETIMEDOUT;
		uint64_t next = qbt_geni_deadline(&gBt.geni);
		if (next > end) next = end;
		waitUntil(next);
	}
}

static int setBaudRate(uint32_t baud) {
	int e = quiesceGeni();
	if (e) return e;
	uint32_t hz = 0;
	struct sm8550_geni_clock_io io = { nullptr, grd, gwr, delayUs };
	e = sm8550_geni_uart14_source(&io, baud, &hz);
	if (!e) e = qbt_geni_set_rate(&gBt.geni, baud, hz, 16u);
	if (!e) e = qbt_geni_resume(&gBt.geni);
	if (!e) gBt.baud = baud;
	return e;
}

static int stopEngine() {
	irqMask(nullptr, true);
	uwr(nullptr, 0xe1cu, 0u);
	if ((urd(nullptr, 0x40u) & 0x1001u) || (urd(nullptr, 0xe40u) & 3u)) {
		uwr(nullptr, 0x604u, 2u);
		uwr(nullptr, 0x634u, 2u);
		unsigned i = 0;
		for (; i < 1000u && (urd(nullptr, 0x40u) & 0x1001u); ++i) IODelay(1);
		if (i == 1000u) return -ETIMEDOUT;
		uwr(nullptr, 0xc58u, 1u);
		uwr(nullptr, 0xd58u, 1u);
		for (i = 0; i < 1000u && (urd(nullptr, 0xe40u) & 3u); ++i) IODelay(1);
		if (i == 1000u) return -ETIMEDOUT;
	}
	uwr(nullptr, 0x618u, UINT32_MAX);
	uwr(nullptr, 0x648u, UINT32_MAX);
	uwr(nullptr, 0xc44u, UINT32_MAX);
	uwr(nullptr, 0xd44u, UINT32_MAX);
	gBt.geni.state = QBT_GENI_OFF;
	gBt.geni.rx_busy = gBt.geni.tx_busy = false;
	return 0;
}

static bool btUfsLun4Read(void *, uint64_t lba, uint32_t blocks, void *dst) {
	return native_ufs_read_lun_blocks(4u, lba, blocks, dst) == 0;
}

static uint32_t le32(const uint8_t *p) {
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
	       (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
static uint16_t le16(const uint8_t *p) {
	return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

// Download a QCA TLV file (rampatch or NVM) over EDL_PATCH_TLV_REQ_CMD (0xFC00, sub=0x1E).
static int downloadTlv(const uint8_t *buf, uint32_t len, bool isRampatch) {
	if (!buf || len < 8u) return -EINVAL;
	uint8_t cfg = 0; // bit0: skip_evt (0=wait ack each chunk, 1=only final)
	if (isRampatch && len >= 20u && buf[0] == 1u) {
		cfg = buf[14];
	}
	const bool skipPerChunk = (cfg & 0x01u) != 0u;
	// First 4 bytes are QCA TLV file header (type + 24-bit length); Linux btqca sends the whole buffer
	// starting at offset 0 for WCN7850 ELF/TLV? Wait: Linux btqca qca_download_firmware skips 4-byte
	// tlv_type_hdr for RAMPATCH/NVM (`segment = data + 4`, `remain = tlv_len`). Let's match Linux btqca!
	const uint32_t tlvLen = le32(buf) >> 8;
	const uint8_t *seg = buf;
	uint32_t rem = len;
	if (tlvLen > 0u && tlvLen + 4u <= len) {
		seg = buf + 4u;
		rem = tlvLen;
	}
	uint32_t off = 0;
	while (off < rem) {
		const uint32_t chunk = (rem - off > 243u) ? 243u : (rem - off);
		const bool isLast = (off + chunk >= rem);
		uint8_t cmd[245];
		cmd[0] = 0x1Eu; // EDL_PATCH_TLV_REQ_CMD
		cmd[1] = static_cast<uint8_t>(chunk);
		memcpy(cmd + 2u, seg + off, chunk);
		gBt.tlvSent++;
		if (skipPerChunk && !isLast) {
			uint8_t frame[249];
			frame[0] = 0x01u;
			frame[1] = 0x00u;
			frame[2] = 0xFCu;
			frame[3] = static_cast<uint8_t>(chunk + 2u);
			memcpy(frame + 4u, cmd, chunk + 2u);
			if (!writeAll(frame, chunk + 6u, 1000u)) return -EIO;
		} else {
			uint8_t rsp[16] = {};
			uint8_t rlen = sizeof(rsp);
			int e = hciCmdSync(0xFC00u, cmd, static_cast<uint8_t>(chunk + 2u), 0u, rsp, &rlen, 2000u);
			if (e != 0) {
				return e;
			}
		}
		off += chunk;
	}
	return 0;
}

static int runHciResetAndBdAddr() {
	uint8_t rsp[16] = {};
	uint8_t rlen = sizeof(rsp);
	int e = hciCmdSync(0x0C03u, nullptr, 0u, 0u, rsp, &rlen, 2000u);
	if (e != 0) return e;
	gBt.hciResetOk++;

	rlen = sizeof(rsp);
	e = hciCmdSync(0x1009u, nullptr, 0u, 0u, rsp, &rlen, 2000u);
	if (e != 0 || rlen < 7u) return e ? e : -EIO;
	// HCI_Read_BD_ADDR returns status(1) + BD_ADDR(6, LSB first)
	for (unsigned i = 0; i < 6u; ++i) gBt.bdAddr[i] = rsp[6u - i];
	gBt.bdAddrOk++;
	return 0;
}

static void btTransportLoop() {
	uint8_t txBuf[2048];
	for (;;) {
		const uint32_t pReq = __atomic_exchange_n(&gBt.powerReq, 0u, __ATOMIC_ACQ_REL);
		if (pReq != 0u) {
			const bool en = (pReq == 1u);
			qbt_transport_power_result(en, en ? (gBt.ready ? 0 : ENETDOWN) : 0, "WCN7850", gBt.baud);
		}
		pumpOnce();
		while (qbt_transport_tx_pending() > 0u) {
			uint32_t n = qbt_transport_tx_take(txBuf, static_cast<uint32_t>(sizeof(txBuf)));
			if (n == 0u) break;
			if (!writeAll(txBuf, n, 1000u)) {
				gBt.err = -EIO;
				break;
			}
			pumpOnce();
		}
		waitUntil(nowNs(nullptr) + 50000000ULL);
	}
}

static void btBringupThread(void *, wait_result_t) {
	thread_set_thread_name(current_thread(), "nuwa-bt");
	const struct qbt_transport_ops tops = { nullptr, wakeWorker, transportPower };
	(void)qbt_transport_init(&tops);
	gBt.stage = 1u;

	// 1. Wait for NuwaWifi to power on shared WCN7850 rails + WLAN_EN (up to 15s)
	if (&nuwa_wifi_wcn_ready != nullptr) {
		for (unsigned i = 0; i < 300u && !nuwa_wifi_wcn_ready(); ++i) {
			IOSleep(50);
		}
		if (!nuwa_wifi_wcn_ready()) {
			gBt.err = -ETIMEDOUT;
			gBt.stage = 99u;
			return;
		}
	}
	if (&nuwa_adsp_lun4_done != nullptr) {
		for (unsigned i = 0; i < 150u && !nuwa_adsp_lun4_done(); ++i) {
			IOSleep(50);
		}
	}

	gBt.stage = 2u;
	if (!mapRegion(gBt.gcc, 0x100000ULL, 0x80000u) ||
	    !mapRegion(gBt.uart, SM8550_UART14_BASE, 0x4000u) ||
	    !mapRegion(gBt.wrapper, SM8550_QUP2_BASE, 0x2000u) ||
	    !mapRegion(gBt.tlmm, 0x0F100000ULL, 0x60000u) ||
	    !mapRegion(gBt.smmu, 0x15000000ULL, 0xD0000u)) {
		gBt.err = -ENOMEM;
		gBt.stage = 99u;
		return;
	}

	const IOOptionBits opts = static_cast<IOOptionBits>(kIODirectionInOut) |
	                          static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous) |
	                          static_cast<IOOptionBits>(kIOMemoryMapperNone);
	gBt.dma = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, opts, kDmaBytes, 4096u);
	if (!gBt.dma) {
		gBt.err = -ENOMEM;
		gBt.stage = 99u;
		return;
	}
	IOByteCount segLen = 0;
	gBt.dmaPa = gBt.dma->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone);
	if (!gBt.dma->getBytesNoCopy() || !gBt.dmaPa || segLen < kDmaBytes) {
		gBt.err = -EIO;
		gBt.stage = 99u;
		return;
	}

	// Keep BT in reset while configuring UART14 + SMMU bypass
	for (unsigned gpio = 76u; gpio <= 79u; ++gpio) configPin(gpio, gpio >= 78u ? 3u : 1u);
	configPin(kSwCtrl, 1u);
	configPin(kBtEnable, kBtEnableCfg, 0);
	IOSleep(100);

	if (!sm8550_gcc_update32(gBt.gcc.va + 0x52018u / 4u, 0u, 1u)) {
		gBt.err = -EIO;
		gBt.stage = 99u;
		return;
	}
	for (unsigned i = 0; i < 1000u && !(grd(nullptr, 0u) & (1u << 31)); ++i) IODelay(1);
	if (!(grd(nullptr, 0u) & (1u << 31)) ||
	    !sm8550_geni_uart14_vote(gBt.gcc.va + 0x52010u / 4u, true)) {
		gBt.err = -EIO;
		gBt.stage = 99u;
		return;
	}
	for (unsigned i = 0; i < 1000u && (grd(nullptr, 0x1e754u) & (1u << 31)); ++i) IODelay(1);
	if (gBt.wrapper.va[1] < 0x20050000u || (((urd(nullptr, 0x68u) >> 8) & 255u) != 2u)) {
		gBt.err = -ENXIO;
		gBt.stage = 99u;
		return;
	}

	int e = stopEngine();
	if (e) { gBt.err = e; gBt.stage = 99u; return; }

	// Program apps_smmu bypass for QUP2 UART14 SID 0x423 under shared lock
	if (!sm8550_apps_smmu_lock()) { gBt.err = -ENOMEM; gBt.stage = 99u; return; }
	const struct smmu_io sio = { nullptr, srd, swr };
	gBt.domain = smmu_plan_bypass(&sio, SM8550_QUP2_SID, gBt.dmaPa, kDmaBytes);
	const char *smmuErr = gBt.domain.error ? gBt.domain.error
	                                       : smmu_configure_bypass(&sio, &gBt.domain, SM8550_QUP2_SID);
	sm8550_apps_smmu_unlock();
	if (smmuErr) {
		gBt.err = -EIO;
		gBt.stage = 99u;
		return;
	}
	gBt.dmaAttached = true;

	uint8_t *bytes = static_cast<uint8_t *>(gBt.dma->getBytesNoCopy());
	struct qbt_dma_buffer tx = { bytes, gBt.dmaPa, QBT_GENI_TX_SIZE };
	struct qbt_dma_buffer rx[QBT_GENI_RX_COUNT];
	for (unsigned i = 0; i < QBT_GENI_RX_COUNT; ++i) {
		rx[i] = { bytes + 4096u + i * QBT_GENI_RX_SIZE,
		          gBt.dmaPa + 4096u + i * QBT_GENI_RX_SIZE,
		          QBT_GENI_RX_SIZE };
	}
	struct qbt_geni_ops gops = { nullptr, urd, uwr, dmaBarrier, dmaSync, nowNs, irqMask, wakeWorker, rxPush };
	e = qbt_geni_prepare(&gBt.geni, &gops, &tx, rx);
	if (e) { gBt.err = e; gBt.stage = 99u; return; }

	uint32_t hz = 0;
	struct sm8550_geni_clock_io clocks = { nullptr, grd, gwr, delayUs };
	e = sm8550_geni_uart14_source(&clocks, 115200u, &hz);
	if (!e) e = qbt_geni_set_rate(&gBt.geni, 115200u, hz, 16u);
	if (e) { gBt.err = e; gBt.stage = 99u; return; }
	gBt.baud = 115200u;

	if (!gBt.serialIrq) {
		e = armcpu_spi_attach(SM8550_UART14_INTID, false, serialIrq, nullptr, nullptr, nullptr);
		if (e) { gBt.err = -EIO; gBt.stage = 99u; return; }
		gBt.serialIrq = true;
		irqMask(nullptr, true);
	}

	// Release BT_EN and mux UART14 pins
	configPin(kBtEnable, kBtEnableCfg, 1);
	IOSleep(60);
	for (unsigned gpio = 76u; gpio <= 79u; ++gpio) {
		configPin(gpio, (1u << 2) | (gpio >= 78u ? 3u : 1u));
	}
	rxFlush();
	e = qbt_geni_start(&gBt.geni);
	if (e) { gBt.err = e; gBt.stage = 99u; return; }

	// 3. Read QCA SoC version (0xFC00, sub=0x19 EDL_GET_APPVER_REQ -> Command Complete 0x0E)
	gBt.stage = 3u;
	uint8_t verSub = 0x19u;
	uint8_t rsp[32] = {};
	uint8_t rlen = sizeof(rsp);
	e = hciCmdSync(0xFC00u, &verSub, 1u, 0u, rsp, &rlen, 1500u);
	if (e == 0 && rlen >= 15u) {
		// Command Complete payload: [0]=status, [1]=sub(0x19), [2]=0, [3..6]=prod, [7..8]=patch, [9..10]=rom, [11..14]=soc
		gBt.productId = le32(rsp + 3u);
		gBt.patchVer  = le16(rsp + 7u);
		gBt.romVer    = le16(rsp + 9u);
		gBt.socId     = le32(rsp + 11u);
	} else {
		// Fallback: try direct HCI_Reset at 115200 to confirm UART14 + WCN7850 controller is alive
		e = runHciResetAndBdAddr();
		if (e == 0) {
			__atomic_store_n(&gBt.ready, true, __ATOMIC_RELEASE);
			gBt.stage = 7u;
			qbt_transport_boot_result(0, "WCN7850", gBt.baud);
			btTransportLoop();
			return;
		}
		gBt.err = e;
		gBt.stage = 99u;
		qbt_transport_boot_result(e < 0 ? -e : EIO, nullptr, 0);
		return;
	}

	// Optional: query board ID (0xFC00, sub=0x23 -> Command Complete 0x0E)
	uint8_t bidSub = 0x23u;
	rlen = sizeof(rsp);
	if (hciCmdSync(0xFC00u, &bidSub, 1u, 0u, rsp, &rlen, 500u) == 0 && rlen >= 5u) {
		gBt.boardId = static_cast<uint16_t>((static_cast<uint16_t>(rsp[3]) << 8) | rsp[4]);
	}

	// 4. Switch UART14 to 3.2 Mbps (QCA_BAUDRATE_3200000 = 0x11)
	gBt.stage = 4u;
	qbt_geni_set_flow(&gBt.geni, false);
	uint8_t baudCmd[5] = { 0x01u, 0x48u, 0xFCu, 0x01u, 0x11u };
	if (writeAll(baudCmd, sizeof(baudCmd), 500u) && drainTx(500u)) {
		IOSleep(2);
		if (setBaudRate(3200000u) == 0) {
			qbt_geni_set_flow(&gBt.geni, true);
			IOSleep(20);
			// Drain any late 0xFC48 command complete
			for (unsigned i = 0; i < 5u; ++i) { pumpOnce(); IOSleep(2); }
			rxFlush();
		} else {
			qbt_geni_set_flow(&gBt.geni, true);
		}
	}

	// 5. Load WCN7850 rampatch & NVM from UFS LUN4 bluetooth_b (fallback bluetooth_a)
	gBt.stage = 5u;
	NuwaModemFat::Fs *btFs = static_cast<NuwaModemFat::Fs *>(IOMallocZeroData(sizeof(NuwaModemFat::Fs)));
	if (btFs) {
		bool mounted = btFs->mountFromGpt(btUfsLun4Read, nullptr, "bluetooth_b");
		if (mounted) {
			strlcpy(gBt.fwPart, "bluetooth_b", sizeof(gBt.fwPart));
		} else {
			mounted = btFs->mountFromGpt(btUfsLun4Read, nullptr, "bluetooth_a");
			if (mounted) strlcpy(gBt.fwPart, "bluetooth_a", sizeof(gBt.fwPart));
		}
		if (!mounted) {
			mounted = btFs->mountFromGpt(btUfsLun4Read, nullptr, "modem_a");
			if (mounted) strlcpy(gBt.fwPart, "modem_a", sizeof(gBt.fwPart));
		}
		if (!mounted) {
			gBt.fatDiag = (static_cast<uint32_t>(btFs->secBuf[0]) << 24) |
			              (static_cast<uint32_t>(btFs->secBuf[1]) << 16) |
			              (static_cast<uint32_t>(btFs->secBuf[2]) << 8) |
			              static_cast<uint32_t>(btFs->secBuf[3]);
		}
		if (mounted) {
			constexpr uint32_t kMaxFw = 512u * 1024u;
			uint8_t *fwBuf = static_cast<uint8_t *>(IOMallocData(kMaxFw));
			if (fwBuf) {
				char rpName[24];
				snprintf(rpName, sizeof(rpName), "hmtbtfw%02x.tlv", static_cast<unsigned>(gBt.romVer & 0xFFu));
				uint32_t rpLen = btFs->readFile(rpName, fwBuf, kMaxFw);
				if (rpLen == 0u) rpLen = btFs->readFile("hmtbtfw20.tlv", fwBuf, kMaxFw);
				if (rpLen > 0u && downloadTlv(fwBuf, rpLen, true) == 0) {
					gBt.fwLoaded |= 1u;
				}
				// NVM: try board-specific hmtnvXX.bYY then hmtnvXX.bin
				char nvmCand[4][24];
				unsigned nCand = 0;
				if (gBt.boardId != 0u) {
					snprintf(nvmCand[nCand++], 24u, "hmtnv%02x.b%02x",
					         static_cast<unsigned>(gBt.romVer & 0xFFu),
					         static_cast<unsigned>(gBt.boardId & 0xFFu));
				}
				snprintf(nvmCand[nCand++], 24u, "hmtnv%02x.bin", static_cast<unsigned>(gBt.romVer & 0xFFu));
				strlcpy(nvmCand[nCand++], "hmtnv20.b01", 24u);
				strlcpy(nvmCand[nCand++], "hmtnv20.bin", 24u);
				for (unsigned c = 0; c < nCand; ++c) {
					uint32_t nvmLen = btFs->readFile(nvmCand[c], fwBuf, kMaxFw);
					if (nvmLen > 0u) {
						strlcpy(gBt.nvmName, nvmCand[c], sizeof(gBt.nvmName));
						if (downloadTlv(fwBuf, nvmLen, false) == 0) {
							gBt.fwLoaded |= 2u;
						}
						break;
					}
				}
				IOFreeData(fwBuf, kMaxFw);
			}
		}
		IOFreeData(btFs, sizeof(NuwaModemFat::Fs));
	}

	// 6. HCI_Reset (0x0C03) + HCI_Read_BD_ADDR (0x1009)
	gBt.stage = 6u;
	IOSleep(50);
	rxFlush();
	e = runHciResetAndBdAddr();
	if (e != 0) {
		gBt.err = e;
		gBt.stage = 99u;
		qbt_transport_boot_result(e < 0 ? -e : EIO, nullptr, 0);
		return;
	}
	__atomic_store_n(&gBt.ready, true, __ATOMIC_RELEASE);
	gBt.stage = 7u;
	qbt_transport_boot_result(0, "WCN7850", gBt.baud);
	btTransportLoop();
}

} // namespace

extern "C" void nuwa_bluetooth_start(void) {
	uint32_t en = 1u;
	(void)PE_parse_boot_argn("nuwa-bt", &en, sizeof(en));
	if (en == 0u) return;
	uint32_t exp = 0u;
	if (!__atomic_compare_exchange_n(&gBt.started, &exp, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		return;
	}
	thread_t th = nullptr;
	if (kernel_thread_start(btBringupThread, nullptr, &th) == KERN_SUCCESS && th) {
		thread_deallocate(th);
	}
}

extern "C" void nuwa_bt_status_row(char *buf, size_t cap) {
	if (!buf || cap == 0u) return;
	snprintf(buf, cap,
	         "BT st=%u err=%d baud=%u soc=%x rom=%x/%x bid=%x fw=%u(%s/%s) tlv=%u rst=%u mac=%02x:%02x:%02x:%02x:%02x:%02x irq=%llu qbt=%u/%u/%u/%u diag=%x",
	         static_cast<unsigned>(gBt.stage),
	         static_cast<int>(gBt.err),
	         static_cast<unsigned>(gBt.baud),
	         static_cast<unsigned>(gBt.socId),
	         static_cast<unsigned>(gBt.romVer),
	         static_cast<unsigned>(gBt.patchVer),
	         static_cast<unsigned>(gBt.boardId),
	         static_cast<unsigned>(gBt.fwLoaded),
	         gBt.fwPart[0] ? gBt.fwPart : "-",
	         gBt.nvmName[0] ? gBt.nvmName : "-",
	         static_cast<unsigned>(gBt.tlvSent),
	         static_cast<unsigned>(gBt.hciResetOk),
	         static_cast<unsigned>(gBt.bdAddr[0]),
	         static_cast<unsigned>(gBt.bdAddr[1]),
	         static_cast<unsigned>(gBt.bdAddr[2]),
	         static_cast<unsigned>(gBt.bdAddr[3]),
	         static_cast<unsigned>(gBt.bdAddr[4]),
	         static_cast<unsigned>(gBt.bdAddr[5]),
	         static_cast<unsigned long long>(gBt.geni.stats.interrupts),
	         static_cast<unsigned>(qbt_transport_activity[0]),
	         static_cast<unsigned>(qbt_transport_activity[1]),
	         static_cast<unsigned>(qbt_transport_activity[2]),
	         static_cast<unsigned>(qbt_transport_activity[3]),
	         static_cast<unsigned>(gBt.fatDiag));
}
