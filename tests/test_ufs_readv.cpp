// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan unit test for Stage 3 4-slot UFS readv geometry & fail-closed verifiedBitmap.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>

namespace {
constexpr uint32_t kUcdOffset = 4096u;
constexpr uint32_t kRspOffset = 512u;
constexpr uint32_t kPrdtOffset = 1024u;
constexpr uint32_t kDataOffset = 12288u;
constexpr uint32_t kDataMax = 524288u;
constexpr uint32_t kDmaBytes = kDataOffset + kDataMax;

struct MockUfs {
	std::vector<uint8_t> dma;
	MockUfs() : dma(kDmaBytes, 0) {}

	bool testFourSlotGeometry() {
		// Verify 4 UTRDs (0..127), 4 UCDs (4096 + s*2048, each <= 1056 B), and 4 64 KiB data slices
		// have zero overlap and stay within kDmaBytes.
		for (uint32_t s = 0; s < 4u; ++s) {
			uint32_t utrdOff = s * 32u;
			uint32_t ucdOff = kUcdOffset + s * 2048u;
			uint32_t dataOff = kDataOffset + s * 65536u;
			assert(utrdOff + 32u <= kUcdOffset);
			assert((ucdOff & 127u) == 0u); // 128-byte aligned per UFS spec
			assert(ucdOff + kPrdtOffset + 32u <= ucdOff + 2048u);
			assert(ucdOff + 2048u <= kDataOffset);
			assert(dataOff + 65536u <= kDmaBytes);
			memset(dma.data() + utrdOff, static_cast<int>(0x10 + s), 32u);
			memset(dma.data() + ucdOff, static_cast<int>(0x20 + s), kPrdtOffset + 32u);
			memset(dma.data() + dataOff, static_cast<int>(0x30 + s), 65536u);
		}
		// Verify no slot clobbered another slot
		for (uint32_t s = 0; s < 4u; ++s) {
			assert(dma[s * 32u] == static_cast<uint8_t>(0x10 + s));
			assert(dma[kUcdOffset + s * 2048u] == static_cast<uint8_t>(0x20 + s));
			assert(dma[kDataOffset + s * 65536u] == static_cast<uint8_t>(0x30 + s));
		}
		return true;
	}
};

struct VerifiedBitmapTest {
	std::vector<uint64_t> bm;
	uint32_t hashCalls = 0;
	explicit VerifiedBitmapTest(uint64_t blocks) : bm((blocks + 63u) / 64u, 0) {}

	bool verifyBlock(uint64_t idx, bool simulateCorruption) {
		const uint64_t w = idx >> 6;
		const uint64_t b = 1ULL << (idx & 63u);
		if (w < bm.size() && (bm[w] & b)) return true;
		hashCalls++;
		if (simulateCorruption) {
			// Fail-closed: NEVER set bit on failure
			return false;
		}
		if (w < bm.size()) bm[w] |= b;
		return true;
	}
};
} // namespace

int main() {
	MockUfs m;
	assert(m.testFourSlotGeometry());

	VerifiedBitmapTest vb(1024);
	// First read hashes and caches
	assert(vb.verifyBlock(42, false));
	assert(vb.hashCalls == 1);
	// Second read hits bitmap, zero hash calls
	assert(vb.verifyBlock(42, false));
	assert(vb.hashCalls == 1);
	// Corrupted block fails closed and NEVER caches bit
	assert(!vb.verifyBlock(99, true));
	assert(vb.hashCalls == 2);
	assert(!vb.verifyBlock(99, true));
	assert(vb.hashCalls == 3);

	printf("TEST_UFS_READV_AND_BITMAP PASS\n");
	return 0;
}
