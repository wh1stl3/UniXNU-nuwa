/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8550 WCN7850 Bluetooth UART14 / QCA HCI bring-up for nuwa (Xiaomi 13 Pro).
 * Direct port of pubglite55-UniXNU-nuwa/package/BluetoothProbe.cpp (BSD-2-Clause-Patent)
 * + Kerfand-UniXNU-fuxi/drivers/QcaBluetooth (qbt_core + qbt_linux + btqca + qbt_geni + qbt_transport).
 * Uses NuwaModemFat LUN4 bluetooth_b/bluetooth_a firmware reader (zero gpuaddon bloat).
 * Default ON (opt-out via boot-arg nuwa-bt=0; zero default BOOT_ARGS cost). */

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSData.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>
#include <sys/errno.h>

#include "qbt.h"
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

struct NuwaBtState {
	Region gcc, uart, wrapper, tlmm, smmu;
	IOBufferMemoryDescriptor *dma = nullptr;
	struct smmu_plan domain = {};
	uint64_t dmaPa = 0;
	struct qbt_geni geni = {};
	struct qbt *core = nullptr;
	uint32_t pending = 0;
	uint32_t started = 0;
	bool serialIrq = false;
	bool dmaAttached = false;
	bool ready = false;
	volatile uint32_t powerReq = 0; // 0=none, 1=on, 2=off

	// Telemetry
	volatile uint32_t stage = 0; // 0=idle,1=wait_wcn,2=hw,5=fw/boot,7=ready,99=err
	volatile int32_t err = 0;
	uint32_t baud = 115200;
	uint8_t bdAddr[6] = { 0x02u, 0x13u, 0x85u, 0x50u, 0x5Au, 0xADu };
	char fwPart[16] = {};
	uint32_t fwCount = 0;
	IOService *radio = nullptr;
	uint32_t txBytes = 0, rxBytes = 0;
	uint16_t lastTxOp[3] = { 0, 0, 0 };
	uint8_t lastRxEvt = 0, lastRxSt = 0;
	uint16_t lastRxOp = 0;
};

static NuwaBtState gBt;

static void wakeWorker(void *) {
	__atomic_store_n(&gBt.pending, 1u, __ATOMIC_RELEASE);
	thread_wakeup((event_t)&gBt.pending);
}

static void waitUntil(void *, uint64_t deadline) {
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
	return gBt.core ? qbt_receive(gBt.core, bytes, n) : n;
}

static int transportPower(void *, bool on) {
	__atomic_store_n(&gBt.powerReq, on ? 1u : 2u, __ATOMIC_RELEASE);
	wakeWorker(nullptr);
	return 0;
}

static void pump(void *) {
	if (qbt_geni_service(&gBt.geni)) wakeWorker(nullptr);
	if (gBt.geni.state == QBT_GENI_FAILED && gBt.core) {
		qbt_fail(gBt.core, gBt.geni.error);
	}
}

static int quiesceGeni() {
	uint64_t end = nowNs(nullptr) + 40000000ULL;
	for (;;) {
		int e = qbt_geni_quiesce(&gBt.geni);
		if (e == 0) return 0;
		if (e != -EINPROGRESS && e != -EBUSY) return e;
		pump(nullptr);
		if (gBt.geni.state == QBT_GENI_STOPPED) return 0;
		if (nowNs(nullptr) >= end) return -ETIMEDOUT;
		uint64_t next = qbt_geni_deadline(&gBt.geni);
		if (next > end) next = end;
		waitUntil(nullptr, next);
	}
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

static size_t writeUart(void *, const uint8_t *p, size_t n) {
	return qbt_geni_write(&gBt.geni, p, n);
}

static bool drained(void *) {
	return qbt_geni_drained(&gBt.geni);
}

static int flow(void *, bool enabled) {
	qbt_geni_set_flow(&gBt.geni, enabled);
	return 0;
}

static int clockVote(void *, bool enabled) {
	return enabled ? 0 : -ENOTSUP;
}

static int setRate(void *, uint32_t baud) {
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

static void *qbtAlloc(void *, size_t n) { return IOMallocData(n); }
static void qbtFree(void *, void *p, size_t n) { IOFreeData(p, n); }

static size_t nativeRx(void *, const uint8_t *bytes, size_t n) {
	gBt.rxBytes += static_cast<uint32_t>(n);
	if (n >= 2u && bytes[0] == 0x04u) {
		gBt.lastRxEvt = bytes[1];
		if (bytes[1] == 0x0Eu && n >= 7u) {
			gBt.lastRxOp = static_cast<uint16_t>(bytes[4] | (bytes[5] << 8));
			gBt.lastRxSt = bytes[6];
			if (gBt.lastRxSt == 0x00u && n <= 128u) {
				if (gBt.lastRxOp == 0x2003u && n >= 15u) {
					uint8_t patched[128];
					memcpy(patched, bytes, n);
					patched[8] &= static_cast<uint8_t>(~0x30u); // mask LE Extended/Periodic Advertising
					return qbt_transport_receive(patched, static_cast<uint32_t>(n));
				}
				if (gBt.lastRxOp == 0x1002u && n >= 71u) {
					uint8_t patched[128];
					memcpy(patched, bytes, n);
					patched[7 + 36] &= static_cast<uint8_t>(~0xFEu); // 0x2035..0x203B
					patched[7 + 37] = 0x00u;                         // 0x203C..0x2043
					patched[7 + 38] &= static_cast<uint8_t>(~0x7Fu); // 0x2044..0x204A
					return qbt_transport_receive(patched, static_cast<uint32_t>(n));
				}
			}
		} else if (bytes[1] == 0x0Fu && n >= 7u) {
			gBt.lastRxOp = static_cast<uint16_t>(bytes[5] | (bytes[6] << 8));
			gBt.lastRxSt = bytes[3];
		}
	}
	return qbt_transport_receive(bytes, static_cast<uint32_t>(n));
}

static bool btUfsLun4Read(void *, uint64_t lba, uint32_t blocks, void *dst) {
	return native_ufs_read_lun_blocks(4u, lba, blocks, dst) != 0;
}

static int firmwareGet(void *, const char *name, const uint8_t **data, size_t *size) {
	if (!name || !data || !size) return -EINVAL;
	*data = nullptr;
	*size = 0;
	const char *base = (strncmp(name, "qca/", 4) == 0) ? (name + 4) : name;
	NuwaModemFat::Fs *btFs = static_cast<NuwaModemFat::Fs *>(IOMallocZeroData(sizeof(NuwaModemFat::Fs)));
	if (!btFs) return -ENOMEM;
	bool mounted = btFs->mountFromGpt(btUfsLun4Read, nullptr, "bluetooth_b");
	if (mounted) {
		strlcpy(gBt.fwPart, "bluetooth_b", sizeof(gBt.fwPart));
	} else {
		mounted = btFs->mountFromGpt(btUfsLun4Read, nullptr, "bluetooth_a");
		if (mounted) strlcpy(gBt.fwPart, "bluetooth_a", sizeof(gBt.fwPart));
	}
	int rc = -ENOENT;
	if (mounted) {
		constexpr uint32_t kMaxFw = 512u * 1024u;
		uint8_t *tmp = static_cast<uint8_t *>(IOMallocData(kMaxFw));
		if (tmp) {
			const uint32_t len = btFs->readFile(base, tmp, kMaxFw);
			if (len > 0u) {
				uint8_t *exact = static_cast<uint8_t *>(IOMallocData(len));
				if (exact) {
					memcpy(exact, tmp, len);
					*data = exact;
					*size = len;
					gBt.fwCount++;
					rc = 0;
				} else {
					rc = -ENOMEM;
				}
			}
			IOFreeData(tmp, kMaxFw);
		} else {
			rc = -ENOMEM;
		}
	}
	IOFreeData(btFs, sizeof(NuwaModemFat::Fs));
	return rc;
}

static void firmwarePut(void *, const uint8_t *data, size_t size) {
	if (data && size) IOFreeData(const_cast<uint8_t *>(data), size);
}

static void qbtLog(void *, int level, const char *line) {
	if (level <= 3 && line) printf("[nuwa-bt] %s\n", line);
}

// Ported from pubglite55-UniXNU-nuwa/package/BluetoothProbe.cpp:250-290 (BSD-2-Clause-Patent).
static void publishBluetoothService() {
	IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
	if (chosen) {
		(void)chosen->setProperty("mac-address-bluetooth0", gBt.bdAddr, 6u);
		chosen->release();
	}
	IORegistryEntry *node = IORegistryEntry::fromPath("/arm-io/bluetooth", gIODTPlane);
	if (node) {
		(void)node->setProperty("local-mac-address", gBt.bdAddr, 6u);
		node->release();
	}
	if (!gBt.radio) {
		IOService *radio = new IOService;
		if (radio && radio->init()) {
			radio->setName("bluetooth");
			const uint32_t enc = 1u;
			const uint32_t spd = 3200000u;
			OSData *encData = OSData::withBytes(&enc, sizeof(enc));
			OSData *spdData = OSData::withBytes(&spd, sizeof(spd));
			bool ok = encData && spdData &&
			          radio->setProperty("device_type", "bluetooth") &&
			          radio->setProperty("transport-encoding", encData) &&
			          radio->setProperty("transport-speed", spdData) &&
			          radio->setProperty("local-mac-address", gBt.bdAddr, 6u);
			if (encData) encData->release();
			if (spdData) spdData->release();
			IOService *provider = IOService::getPlatform();
			if (ok && provider && radio->attach(provider)) {
				gBt.radio = radio;
				radio->registerService();
			} else {
				radio->release();
			}
		} else if (radio) {
			radio->release();
		}
	}
}

static void btTransportLoop() {
	uint8_t txBuf[2048];
	for (;;) {
		const uint32_t pReq = __atomic_exchange_n(&gBt.powerReq, 0u, __ATOMIC_ACQ_REL);
		if (pReq != 0u) {
			const bool en = (pReq == 1u);
			qbt_transport_power_result(en, en ? (gBt.ready ? 0 : ENETDOWN) : 0, "WCN7850", gBt.baud);
		}
		qbt_step(gBt.core);
		size_t cap;
		while ((cap = qbt_transmit_capacity(gBt.core)) > 0u && qbt_transport_tx_pending() > 0u) {
			uint32_t want = (cap < sizeof(txBuf)) ? static_cast<uint32_t>(cap) : static_cast<uint32_t>(sizeof(txBuf));
			uint32_t n = qbt_transport_tx_take(txBuf, want);
			if (n == 0u) break;
			gBt.txBytes += n;
			if (n >= 3u && txBuf[0] == 0x01u) {
				gBt.lastTxOp[0] = gBt.lastTxOp[1];
				gBt.lastTxOp[1] = gBt.lastTxOp[2];
				gBt.lastTxOp[2] = static_cast<uint16_t>(txBuf[1] | (txBuf[2] << 8));
			}
			if (qbt_transmit(gBt.core, txBuf, n) != 0) {
				gBt.err = -EIO;
				break;
			}
			qbt_step(gBt.core);
		}
		pump(nullptr);
		const uint64_t now = nowNs(nullptr);
		uint64_t dl = qbt_deadline(gBt.core);
		if (dl == 0u || dl > now + 50000000ULL) dl = now + 50000000ULL;
		waitUntil(nullptr, dl);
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
	gBt.dma = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, opts, kDmaBytes, PAGE_SIZE);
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

	const struct qbt_platform qops = {
		nullptr, qbtAlloc, qbtFree, nowNs, writeUart, drained, setRate, flow,
		clockVote, pump, waitUntil, nativeRx, firmwareGet, firmwarePut, qbtLog, nullptr
	};
	gBt.core = qbt_create(&qops);
	if (!gBt.core) { gBt.err = -ENOMEM; gBt.stage = 99u; return; }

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
	e = qbt_geni_start(&gBt.geni);
	if (e) { gBt.err = e; gBt.stage = 99u; return; }

	// 5. Boot WCN7850 via QcaBluetooth + mainline btqca
	gBt.stage = 5u;
	e = qbt_boot(gBt.core, 3200000u, gBt.bdAddr);
	if (e != 0) {
		gBt.err = e;
		gBt.stage = 99u;
		qbt_transport_boot_result(e < 0 ? -e : EIO, nullptr, 0);
		return;
	}
	publishBluetoothService();
	qbt_set_service(gBt.core, true);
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
	struct qbt_info info = {};
	struct qbt_stats st = {};
	if (gBt.core) {
		qbt_get_info(gBt.core, &info);
		qbt_get_stats(gBt.core, &st);
	}
	snprintf(buf, cap,
	         "BT st=%u err=%d baud=%u soc=%x rom=%x/%x fw=%u(%s) tlv=%llu/%llu rst=%llu mac=%02x:%02x:%02x:%02x:%02x:%02x irq=%llu qbt=%u/%u/%u/%u tx=%u rx=%u op=%04x/%04x/%04x ev=%02x:%04x:%02x",
	         static_cast<unsigned>(gBt.stage),
	         static_cast<int>(gBt.err),
	         static_cast<unsigned>(gBt.baud),
	         static_cast<unsigned>(info.soc),
	         static_cast<unsigned>(info.rom),
	         static_cast<unsigned>(info.patch),
	         static_cast<unsigned>(gBt.fwCount),
	         gBt.fwPart[0] ? gBt.fwPart : "-",
	         static_cast<unsigned long long>(st.tlv_sent),
	         static_cast<unsigned long long>(st.tlv_acks),
	         static_cast<unsigned long long>(st.resets),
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
	         static_cast<unsigned>(gBt.txBytes),
	         static_cast<unsigned>(gBt.rxBytes),
	         static_cast<unsigned>(gBt.lastTxOp[0]),
	         static_cast<unsigned>(gBt.lastTxOp[1]),
	         static_cast<unsigned>(gBt.lastTxOp[2]),
	         static_cast<unsigned>(gBt.lastRxEvt),
	         static_cast<unsigned>(gBt.lastRxOp),
	         static_cast<unsigned>(gBt.lastRxSt));
}
