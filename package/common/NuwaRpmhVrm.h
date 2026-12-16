#pragma once
/* Shared SM8550 cmd-db + RPMh DRV2 VRM regulator voting helper. */

#include <IOKit/IOLib.h>
#include <stdint.h>
#include <string.h>

namespace nuwa_rpmh {

constexpr uint64_t kCmdDbPhys   = 0x81C60000ULL;
constexpr uint64_t kCmdDbSize   = 0x00020000ULL;
constexpr uint64_t kRscDrv2Phys = 0x17A20000ULL;
constexpr uint64_t kRscDrv2Size = 0x00010000ULL;

inline uint32_t rd32(uintptr_t base, uint32_t off) {
	uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + off);
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

inline void wr32(uintptr_t base, uint32_t off, uint32_t v) {
	__asm__ volatile("dmb st" ::: "memory");
	*reinterpret_cast<volatile uint32_t *>(base + off) = v;
	__asm__ volatile("dsb sy" ::: "memory");
}

inline uint16_t rd16le(const volatile uint8_t *p) {
	return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

inline uint32_t rd32le(const volatile uint8_t *p) {
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
	       (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

inline bool cmdDbFind(const volatile uint8_t *base, const char *name, uint32_t &addr) {
	static const uint8_t magic[4] = {0xdb, 0x30, 0x03, 0x0c};
	for (unsigned i = 0; i < 4; ++i) if (base[4 + i] != magic[i]) return false;
	const size_t len = strlen(name);
	if (!len || len > 8) return false;
	const volatile uint8_t *data = base + 144;
	for (unsigned h = 0; h < 8; ++h) {
		const volatile uint8_t *hdr = base + 8 + h * 16;
		if (!rd16le(hdr)) break;
		const unsigned hdrOff = rd16le(hdr + 2), count = rd16le(hdr + 6);
		if (144u + hdrOff > kCmdDbSize) break;
		if (static_cast<uint64_t>(count) * 24ULL > kCmdDbSize - 144u - hdrOff) break;
		for (unsigned e = 0; e < count; ++e) {
			const volatile uint8_t *ent = data + hdrOff + e * 24;
			bool match = true;
			for (unsigned k = 0; k < 8 && match; ++k) {
				if (ent[k] != (k < len ? static_cast<uint8_t>(name[k]) : 0)) match = false;
			}
			if (match) { addr = rd32le(ent + 16); return true; }
		}
	}
	return false;
}

inline bool enableVrm(uintptr_t rsc, uint32_t resAddr, uint32_t mv, uint32_t mode) {
	if (!resAddr || resAddr == 0xFFFFFFFFu || resAddr >= 0x80000u || (resAddr & 3u)) return false;
	constexpr uint32_t kTcsOff = 0x0D00u;
	constexpr uint32_t kTcsStride = 672u;
	const uintptr_t tb = rsc + kTcsOff;
	unsigned tcs = 3u;
	uintptr_t t = 0;
	for (unsigned i = 0; i < 3u; ++i) {
		uintptr_t cand = tb + i * kTcsStride;
		if (rd32(cand, 0x28u) & 1u) { tcs = i; t = cand; break; }
	}
	if (tcs >= 3u) return false;

	wr32(t, 0x2Cu, 0u);
	wr32(t, 0x20u, 0u);
	uint32_t control = rd32(t, 0x24u);
	wr32(t, 0x24u, control & ~(1u << 24));
	wr32(t, 0x24u, control & ~((1u << 24) | (1u << 16)));

	const uint32_t msgId = 8u | (1u << 16) | (1u << 8);
	const uint32_t addrs[3] = { resAddr, resAddr + 8u, resAddr + 4u };
	const uint32_t datas[3] = { mv, mode, 1u };
	for (unsigned i = 0; i < 3u; ++i) {
		wr32(t, 0x34u + i * 24u, msgId);
		wr32(t, 0x38u + i * 24u, addrs[i]);
		wr32(t, 0x3Cu + i * 24u, datas[i]);
	}
	wr32(t, 0x20u, 7u);
	wr32(t, 0x2Cu, 7u);
	wr32(tb, 0x00u, rd32(tb, 0x00u) | (1u << tcs));
	wr32(tb, 0x08u, 1u << tcs);
	wr32(t, 0x24u, 1u << 16);
	wr32(t, 0x24u, (1u << 16) | (1u << 24));

	bool ok = false;
	for (unsigned i = 0; i < 5000u; ++i) {
		if (rd32(tb, 0x04u) & (1u << tcs)) { ok = true; break; }
		IODelay(100);
	}
	control = rd32(t, 0x24u);
	wr32(t, 0x24u, control & ~(1u << 24));
	wr32(t, 0x24u, control & ~((1u << 24) | (1u << 16)));
	wr32(t, 0x2Cu, 0u);
	wr32(t, 0x20u, 0u);
	wr32(tb, 0x08u, 1u << tcs);
	return ok;
}

}  // namespace nuwa_rpmh
