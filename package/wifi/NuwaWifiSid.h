// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 PCIe0 RC0-local BDF-to-SID reset table (qcom_pcie_config_sid_1_9_0).
#pragma once
#include <stdint.h>

struct NuwaWifiSidIo {
	void *cookie;
	uint32_t (*read)(void *, unsigned);
	void (*write)(void *, unsigned, uint32_t);
};

static inline unsigned nuwa_wifi_sid_hash(uint16_t bdf) {
	unsigned crc = 0;
	for (int shift = 8; shift >= 0; shift -= 8) {
		crc ^= (bdf >> shift) & 255u;
		for (unsigned bit = 0; bit < 8u; ++bit) {
			crc = (crc & 128u) ? (((crc << 1) ^ 7u) & 255u) : ((crc << 1) & 255u);
		}
	}
	return crc;
}

static inline int nuwa_wifi_sid_reset(const NuwaWifiSidIo *io, bool coldReset,
                                      uint32_t endpoint, uint32_t buses,
                                      uint32_t rootCmd, uint32_t epCmd,
                                      unsigned *oldNonzero) {
	if (!io || !io->read || !io->write || !coldReset || endpoint != 0x110717CBu ||
	    (buses & 0xFFFFFFu) != 0x010100u || (rootCmd & 4u) || (epCmd & 4u)) {
		return -1;
	}
	unsigned occupied = 0;
	for (unsigned i = 0; i < 256u; ++i) {
		occupied += io->read(io->cookie, 0x2000u + 4u * i) != 0u;
	}
	if (oldNonzero) *oldNonzero = occupied;
	for (unsigned i = 0; i < 256u; ++i) {
		io->write(io->cookie, 0x2000u + 4u * i, 0u);
	}
	for (unsigned i = 0; i < 256u; ++i) {
		if (io->read(io->cookie, 0x2000u + 4u * i)) return -2;
	}
	const unsigned hash = nuwa_wifi_sid_hash(0x100u);
	const uint32_t entry = (0x100u << 16) | (1u << 8);
	io->write(io->cookie, 0x2000u + 4u * hash, entry);
	if (io->read(io->cookie, 0x2000u + 4u * hash) != entry) return -3;
	const uint32_t cfg = io->read(io->cookie, 0x2C00u);
	io->write(io->cookie, 0x2C00u, cfg & ~1u);
	if (io->read(io->cookie, 0x2C00u) != (cfg & ~1u)) return -4;
	return 0;
}
