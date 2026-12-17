/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Runtime max_mem-tiered GPU non-compositor BO cache budget and 8G/12G/16G
 * outside-memory cluster selector (shared between kernel telemetry and host simulation tests). */
#ifndef NUWA_RAM_TIER_H
#define NUWA_RAM_TIER_H

#include <stdint.h>

struct NuwaRamTierPolicy {
	const char *skuName;      /* "8G", "12G", or "16G" */
	uint32_t nonCompBoCapMiB; /* GPU non-compositor BO cache budget (MiB) */
};

static inline NuwaRamTierPolicy nuwa_ram_tier_for_max_mem(uint64_t maxMemBytes) {
	if (maxMemBytes >= (12ULL << 30)) {
		return {"16G", 384u};
	}
	if (maxMemBytes >= (7ULL << 30)) {
		return {"12G", 256u};
	}
	return {"8G", 128u};
}

struct NuwaOutsideRange {
	uint64_t base;
	uint64_t end;
};

static inline uint32_t nuwa_select_outside_cluster(NuwaOutsideRange *ranges,
                                                   uint32_t count,
                                                   uint64_t physBase,
                                                   uint64_t winEnd,
                                                   uint64_t maxSpanBytes,
                                                   uint64_t alignMask,
                                                   uint64_t *outLow,
                                                   uint64_t *outHigh) {
	if (!ranges || count == 0u || !outLow || !outHigh) return 0u;
	for (uint32_t i = 1u; i < count; ++i) {
		NuwaOutsideRange cur = ranges[i];
		uint32_t j = i;
		while (j > 0u && ranges[j - 1u].base > cur.base) {
			ranges[j] = ranges[j - 1u];
			--j;
		}
		ranges[j] = cur;
	}
	uint32_t bestStart = 0u, bestEnd = 0u;
	uint64_t bestBytes = 0u, bestLow = 0u, bestHigh = 0u;
	for (uint32_t i = 0u; i < count; ++i) {
		const bool isBelow = (ranges[i].end <= physBase);
		if (!isBelow && ranges[i].base < winEnd) continue;
		uint64_t cLow = ranges[i].base & ~alignMask;
		if (!isBelow && cLow < winEnd) {
			cLow = (winEnd + alignMask) & ~alignMask;
		}
		uint64_t total = 0u;
		for (uint32_t j = i; j < count; ++j) {
			if (isBelow != (ranges[j].end <= physBase)) break;
			if (!isBelow && ranges[j].base < winEnd) break;
			uint64_t cHigh = (ranges[j].end + alignMask) & ~alignMask;
			if (isBelow && cHigh > physBase) cHigh = physBase & ~alignMask;
			if (cHigh <= cLow || (cHigh - cLow) > maxSpanBytes) break;
			total += ranges[j].end - ranges[j].base;
			if (total > bestBytes) {
				bestBytes = total;
				bestStart = i;
				bestEnd = j + 1u;
				bestLow = cLow;
				bestHigh = cHigh;
			}
		}
	}
	if (bestBytes == 0u) return 0u;
	uint32_t kept = 0u;
	for (uint32_t i = bestStart; i < bestEnd; ++i) {
		NuwaOutsideRange r = ranges[i];
		if (r.base < bestLow) r.base = bestLow;
		if (r.end > bestHigh) r.end = bestHigh;
		if (r.base < r.end) {
			ranges[kept++] = r;
		}
	}
	*outLow = bestLow;
	*outHigh = bestHigh;
	return kept;
}

#endif
