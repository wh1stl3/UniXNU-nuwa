/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure state-machine core for SM8550 PM8550B (PPID=0x729) read-only VBUS/APSD
 * hot-plug detection and DWC3 D+ pull-up control (zero PM8550B register writes). */
#ifndef NUWA_USB_HOTPLUG_CORE_H
#define NUWA_USB_HOTPLUG_CORE_H

#include <stdint.h>

enum NuwaUsbHpState : uint32_t {
	kNuwaHpUnplugged = 0u,
	kNuwaHpWaitApsd  = 1u,
	kNuwaHpHostData  = 2u,
	kNuwaHpWallDcp   = 3u,
};

enum NuwaUsbHpAction : uint32_t {
	kNuwaHpActNone       = 0u,
	kNuwaHpActDisconnect = 1u, /* Clear DCTL.RUN_STOP + QSCRATCH UTMI_OTG_VBUS_VALID */
	kNuwaHpActConnect    = 2u, /* Assert QSCRATCH VBUS_VALID + DCTL.RUN_STOP = 1 */
};

/* PM8550B SCPQ_USB (PPID 0x729) read-only register bits (verified on live nuwa) */
static constexpr uint8_t kPmUsbVbusBit     = 0x02u; /* 0x2906 bit 1: USBIN_PLUGIN */
static constexpr uint8_t kPmUsbApsdDoneBit = 0x01u; /* 0x290A bit 0: APSD_DTC_STATUS_DONE */
static constexpr uint8_t kPmUsbResSdpBit   = 0x01u; /* 0x290B bit 0: SDP */
static constexpr uint8_t kPmUsbResCdpBit   = 0x04u; /* 0x290B bit 2: CDP */
static constexpr uint8_t kPmUsbResDcpBit   = 0x08u; /* 0x290B bit 3: DCP */
static constexpr uint64_t kNuwaApsdTimeoutNs = 800000000ULL; /* 800 ms */
static constexpr uint8_t  kNuwaVbusDropDebounce = 3u;        /* 3 polls (~360 ms) to ignore ADSP APSD glitches */

struct NuwaUsbHpMachine {
	uint32_t state = kNuwaHpUnplugged;
	uint64_t apsdStartNs = 0;
	uint8_t  lastVbus = 0;
	uint8_t  lastApsdSts = 0;
	uint8_t  lastApsdRes = 0;
	uint8_t  forcePullup = 0;
	uint8_t  vbusDropStreak = 0;
	uint32_t attachCnt = 0;
	uint32_t unplugCnt = 0;
	uint32_t dcpCnt = 0;
};

static inline bool nuwa_usb_hp_is_pure_dcp(uint8_t apsdRes) {
	return ((apsdRes & kPmUsbResDcpBit) != 0u) &&
	       ((apsdRes & (kPmUsbResSdpBit | kPmUsbResCdpBit)) == 0u);
}

static inline NuwaUsbHpAction nuwa_usb_hp_step(NuwaUsbHpMachine *m,
                                               uint8_t reg2906,
                                               uint8_t reg290A,
                                               uint8_t reg290B,
                                               uint64_t nowNs) {
	if (!m) return kNuwaHpActNone;
	const uint8_t vbus = (reg2906 & kPmUsbVbusBit) ? 1u : 0u;
	m->lastVbus = vbus;
	m->lastApsdSts = reg290A;
	m->lastApsdRes = reg290B;

	if (vbus == 0u) {
		if (m->state != kNuwaHpUnplugged) {
			const bool wasHost = (m->state == kNuwaHpHostData);
			if (wasHost) {
				if (m->vbusDropStreak < 255u) m->vbusDropStreak++;
				if (m->vbusDropStreak < kNuwaVbusDropDebounce) {
					return kNuwaHpActNone;
				}
			}
			m->state = kNuwaHpUnplugged;
			m->apsdStartNs = 0;
			m->vbusDropStreak = 0;
			m->unplugCnt++;
			return wasHost ? kNuwaHpActDisconnect : kNuwaHpActNone;
		}
		m->vbusDropStreak = 0;
		return kNuwaHpActNone;
	}

	/* vbus == 1 */
	m->vbusDropStreak = 0;
	if (m->state == kNuwaHpUnplugged) {
		m->state = kNuwaHpWaitApsd;
		m->apsdStartNs = nowNs;
	}

	if (m->state == kNuwaHpWaitApsd) {
		const bool apsdDone = (reg290A & kPmUsbApsdDoneBit) != 0u;
		const bool timedOut = (nowNs >= m->apsdStartNs) &&
		                      ((nowNs - m->apsdStartNs) >= kNuwaApsdTimeoutNs);
		if (!apsdDone && !timedOut) {
			return kNuwaHpActNone;
		}
		if (apsdDone && !m->forcePullup && nuwa_usb_hp_is_pure_dcp(reg290B)) {
			m->state = kNuwaHpWallDcp;
			m->dcpCnt++;
			return kNuwaHpActNone;
		}
		m->state = kNuwaHpHostData;
		m->attachCnt++;
		return kNuwaHpActConnect;
	}

	return kNuwaHpActNone;
}

#endif
