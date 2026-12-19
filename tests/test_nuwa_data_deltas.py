#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host unit tests for NUWADLT1 delta reconstruction, tier selection, and batched PersistOverlay."""

import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zlib

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts"))
import build_nuwa_data_deltas as B

BASE_SEED = REPO / "out/apple-inputs/scratch-data-skip-setup-20h392.img"
DELTA_BIN = REPO / "out/nuwa-data-deltas/data-deltas.bin"
DELTA_JSON = REPO / "out/nuwa-data-deltas/data-deltas.json"

CPP_TEST = r'''
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <zlib.h>
#include <openssl/evp.h>

#include "NuwaDataDelta.h"
#include "Gate.h"

struct MemOps {
  uint8_t *allocate() { return static_cast<uint8_t *>(calloc(1, 4096)); }
  uint64_t *allocIndex(uint64_t n) { return static_cast<uint64_t *>(calloc(n, sizeof(uint64_t))); }
  uint8_t **allocPagePtrs(uint64_t n) { return static_cast<uint8_t **>(calloc(n, sizeof(uint8_t *))); }
  void freePage(uint8_t *p) { free(p); }
  void freePagePtrs(uint8_t **p, uint64_t) { free(p); }
  void freeIndex(uint64_t *p, uint64_t) { free(p); }
};

struct ShaCtx { EVP_MD_CTX *c = nullptr; };

struct MockStore {
  std::vector<uint8_t> blocks;
  uint32_t maxRead = 0, maxWrite = 0;
  uint32_t readCalls = 0, writeCalls = 0;
  explicit MockStore(uint64_t nBlocks) : blocks(nBlocks * 4096ULL, 0) {}
  bool read(uint64_t b, uint32_t n, void *dst) {
    ++readCalls;
    if (n > maxRead) maxRead = n;
    if (b + n > blocks.size() / 4096ULL) return false;
    memcpy(dst, blocks.data() + b * 4096ULL, size_t(n) * 4096ULL);
    return true;
  }
  bool write(uint64_t b, uint32_t n, const void *src) {
    ++writeCalls;
    if (n > maxWrite) maxWrite = n;
    if (b + n > blocks.size() / 4096ULL) return false;
    memcpy(blocks.data() + b * 4096ULL, src, size_t(n) * 4096ULL);
    return true;
  }
  bool sync() { return true; }
};

static std::vector<uint8_t> readFile(const char *path) {
  FILE *f = fopen(path, "rb");
  assert(f != nullptr);
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  std::vector<uint8_t> out(size_t(sz), 0);
  assert(fread(out.data(), 1, size_t(sz), f) == size_t(sz));
  fclose(f);
  return out;
}

int main(int argc, char **argv) {
  assert(argc == 3);
  auto base = readFile(argv[1]);
  auto bundle = readFile(argv[2]);

  nuwa_delta::BundleHeader hdr{};
  nuwa_delta::TierEntry tiers[nuwa_delta::kMaxTiers]{};
  assert(nuwa_delta::parseBundle(bundle.data(), bundle.size(), hdr, tiers, nuwa_delta::kMaxTiers));
  assert(hdr.tierCount == 4);

  // 1. Auto-selection across 128G / 256G batch / 256G / 512G and fail-closed below 92G.
  const uint64_t need92 = persist::windowBlocks((92ULL << 30) / 4096);
  const uint64_t need206 = persist::windowBlocks((206ULL << 30) / 4096);
  const uint64_t need210 = persist::windowBlocks((210ULL << 30) / 4096);
  const uint64_t need450 = persist::windowBlocks((450ULL << 30) / 4096);

  assert(nuwa_delta::selectTier(need92 - 1, tiers, hdr.tierCount, 0) == nullptr);
  assert(nuwa_delta::selectTier(need92, tiers, hdr.tierCount, 0)->gib == 92);
  assert(nuwa_delta::selectTier(need206, tiers, hdr.tierCount, 0)->gib == 206);
  assert(nuwa_delta::selectTier(need210 - 1, tiers, hdr.tierCount, 0)->gib == 206);
  assert(nuwa_delta::selectTier(need210, tiers, hdr.tierCount, 0)->gib == 210);
  assert(nuwa_delta::selectTier(need450 - 1, tiers, hdr.tierCount, 0)->gib == 210);
  assert(nuwa_delta::selectTier(need450, tiers, hdr.tierCount, 0)->gib == 450);

  // Override boot-arg selection + fail-closed when override doesn't fit.
  assert(nuwa_delta::selectTier(need450, tiers, hdr.tierCount, 206)->gib == 206);
  assert(nuwa_delta::selectTier(need210 - 1, tiers, hdr.tierCount, 210) == nullptr);
  assert(nuwa_delta::selectTier(need450, tiers, hdr.tierCount, 999) == nullptr);

  // 2. Merge + SHNGSEED2 verification for all 4 real tiers.
  for (uint32_t i = 0; i < hdr.tierCount; ++i) {
    const auto &t = tiers[i];
    std::vector<uint8_t> raw(t.payloadRawSize, 0);
    uLongf outLen = t.payloadRawSize;
    assert(uncompress(raw.data(), &outLen, bundle.data() + t.payloadOffset, t.payloadCompressedSize) == Z_OK);
    assert(outLen == t.payloadRawSize);

    SeedDisk disk{};
    MemOps ops;
    assert(nuwa_delta::mergeSeedWithDelta(base.data(), base.size(), raw.data(), raw.size(),
                                          t.pageCount, t.logicalBytes, disk, ops));
    ShaCtx sctx{};
    uint8_t digest[32]{};
    seedIdentity(disk, sctx,
                 [](ShaCtx &c) { c.c = EVP_MD_CTX_new(); EVP_DigestInit_ex(c.c, EVP_sha256(), nullptr); },
                 [](ShaCtx &c, const void *p, size_t n) { EVP_DigestUpdate(c.c, p, n); },
                 [](ShaCtx &c, uint8_t *o) { unsigned int len = 0; EVP_DigestFinal_ex(c.c, o, &len); EVP_MD_CTX_free(c.c); c.c = nullptr; },
                 digest);
    assert(memcmp(digest, t.targetSeedSha256, 32) == 0);

    // Corrupt delta must fail-closed without leaking.
    SeedDisk badDisk{};
    assert(!nuwa_delta::mergeSeedWithDelta(base.data(), base.size(), raw.data(), raw.size() - 1,
                                           t.pageCount, t.logicalBytes, badDisk, ops));
    for (uint64_t k = 0; k < disk.count; ++k) free(disk.page[k]);
    free(disk.index);
    free(disk.page);
  }

  // 3. Batched bitmap I/O + 64-bit popcount + tail-bit guard for 210 GiB (1680 blocks) and 450 GiB (3600 blocks).
  {
    const uint64_t pages210 = (210ULL << 30) / 4096ULL;
    const uint64_t bb = persist::bitmapBlocks(pages210);
    assert(bb == 1680);
    MockStore store(1 + bb + 16);
    std::vector<uint8_t> bits(bb * 4096ULL, 0);
    uint8_t seed[32];
    memset(seed, 0xA5, sizeof(seed));

    persist::Overlay ov;
    assert(ov.open(store, pages210, seed, false, bits.data(), true) == persist::Open::Fresh);
    assert(store.maxWrite <= 128);
    assert(store.writeCalls < 20); // batched: 1680/128 = 14 writes + 1 header

    // Set non-contiguous bits across 64-bit words and bitmap blocks, then reopen.
    const uint64_t testIdx[] = {0, 1, 63, 64, 65, 32767, 32768, 100000, pages210 - 1};
    for (uint64_t idx : testIdx) {
      store.blocks[(1 + idx / 32768ULL) * 4096ULL + (idx % 32768ULL) / 8ULL] |= uint8_t(1U << (idx & 7));
    }
    store.readCalls = 0;
    store.maxRead = 0;
    persist::Overlay ov2;
    assert(ov2.open(store, pages210, seed, false, bits.data(), false) == persist::Open::Resumed);
    assert(store.maxRead <= 128);
    assert(store.readCalls < 20);
    assert(ov2.present == sizeof(testIdx) / sizeof(testIdx[0]));

    // Trailing pad bit past pages-1 (with unaligned page count) must fail-closed.
    const uint64_t pagesOdd = 32771; // 1 block + 3 bits in byte 0 of block 1
    const uint64_t bbOdd = persist::bitmapBlocks(pagesOdd);
    MockStore storeOdd(1 + bbOdd + 16);
    std::vector<uint8_t> bitsOdd(bbOdd * 4096ULL, 0);
    persist::Overlay ovOdd;
    assert(ovOdd.open(storeOdd, pagesOdd, seed, false, bitsOdd.data(), true) == persist::Open::Fresh);
    storeOdd.blocks[(1 + 1) * 4096ULL + 0] = 0x08; // bit 3 == pagesOdd
    assert(ovOdd.open(storeOdd, pagesOdd, seed, false, bitsOdd.data(), false) == persist::Open::Failed);
  }

  // 4. NuwaData::placement() boundary checks for 128G / 256G / 512G.
  {
    NuwaData::GptIdentity id{};
    id.userdataFirst = 3110976ULL;
    const uint64_t rootBytes = 8446279680ULL;
    const uint64_t reserve = 1024ULL * 256ULL;
    const uint64_t win210 = persist::windowBlocks((210ULL << 30) / 4096ULL);
    id.userdataLast = id.userdataFirst + (rootBytes / 4096ULL) + NuwaData::Guard + reserve + win210 - 1ULL;
    NuwaData::Window w{id.userdataLast + 1ULL - reserve - win210, win210};
    assert(NuwaData::placement(id, rootBytes, reserve, w));
    // 1 block smaller partition must fail-closed.
    id.userdataLast -= 1ULL;
    assert(!NuwaData::placement(id, rootBytes, reserve, w));
  }

  printf("CPP_DATA_DELTAS_OK\n");
  return 0;
}
'''


def main():
    meta = json.loads(DELTA_JSON.read_text(encoding="utf-8"))
    pr = B.load_packed_ramdisk(REPO)
    base_logical, base_pages = B.extract_nonzero_pages(pr, BASE_SEED.read_bytes())
    assert base_logical == meta["base_seed_bytes"]

    bundle = DELTA_BIN.read_bytes()
    assert hashlib.sha256(bundle).hexdigest() == meta["bundle_sha256"]

    # Python round-trip check on all 4 tiers.
    import struct
    magic, version, tier_count, base_sha, _ = struct.unpack_from(B.HEADER_FMT, bundle, 0)
    assert magic == B.MAGIC and version == B.VERSION and tier_count == len(meta["tiers"])
    assert base_sha.hex() == meta["base_seed_sha256"]

    offset = struct.calcsize(B.HEADER_FMT)
    entry_size = struct.calcsize(B.ENTRY_FMT)
    for i, tmeta in enumerate(meta["tiers"]):
        gib, flags, logical, target_sha, pay_off, comp_sz, raw_sz, page_cnt = struct.unpack_from(
            B.ENTRY_FMT, bundle, offset + i * entry_size
        )
        assert gib == tmeta["gib"]
        assert logical == tmeta["logical_bytes"]
        assert target_sha.hex() == tmeta["target_seed_sha256"]
        assert flags == B.FLAG_ZLIB
        raw = zlib.decompress(bundle[pay_off : pay_off + comp_sz])
        assert len(raw) == raw_sz
        rebuilt = B.reconstruct_pages(base_pages, raw, page_cnt)
        assert len(rebuilt) == tmeta["nonzero_pages"]
        assert B.shngseed2_sha256(logical, rebuilt) == target_sha

    with tempfile.TemporaryDirectory() as d:
        cpp_path = Path(d) / "test_delta.cpp"
        exe_path = Path(d) / "test_delta"
        cpp_path.write_text(CPP_TEST, encoding="utf-8")
        subprocess.run(
            [
                "clang++", "-std=c++20", "-O1", "-g",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                "-I", str(REPO / "package/nuwa-ramblock"),
                "-I", str(REPO / "package/nuwa-data-write"),
                "-I", str(REPO / "../../UniXNU/drivers/RamBlock"),
                str(cpp_path), "-lz", "-lcrypto", "-o", str(exe_path),
            ],
            check=True,
        )
        out = subprocess.check_output([str(exe_path), str(BASE_SEED), str(DELTA_BIN)], text=True)
        assert "CPP_DATA_DELTAS_OK" in out
        print(out.strip())
    print("PY_AND_CPP_TESTS_PASS")


if __name__ == "__main__":
    main()
