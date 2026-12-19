// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "SeedDisk.h"
#include "PersistOverlay.h"

namespace nuwa_delta {

constexpr uint32_t kVersion = 1;
constexpr uint32_t kMaxTiers = 32;
constexpr uint32_t kFlagZlib = 1u;
constexpr uint64_t kRecReplace = 0;
constexpr uint64_t kRecDelete = 1;
constexpr size_t kHeaderBytes = 56;
constexpr size_t kEntryBytes = 64;

struct BundleHeader {
  uint32_t version;
  uint32_t tierCount;
  uint8_t baseSeedSha256[32];
};

struct TierEntry {
  uint32_t gib;
  uint32_t flags;
  uint64_t logicalBytes;
  uint8_t targetSeedSha256[32];
  uint32_t payloadOffset;
  uint32_t payloadCompressedSize;
  uint32_t payloadRawSize;
  uint32_t pageCount;
};

inline uint32_t getU32(const uint8_t *p) {
  uint32_t v = 0;
  memcpy(&v, p, 4);
  return v;
}

inline uint64_t getU64(const uint8_t *p) {
  uint64_t v = 0;
  memcpy(&v, p, 8);
  return v;
}

inline bool parseBundle(const uint8_t *blob, size_t blobBytes,
                        BundleHeader &hdr, TierEntry *tiers, uint32_t maxTiers) {
  if (!blob || blobBytes < kHeaderBytes || memcmp(blob, "NUWADLT1", 8) != 0)
    return false;
  hdr.version = getU32(blob + 8);
  hdr.tierCount = getU32(blob + 12);
  memcpy(hdr.baseSeedSha256, blob + 16, 32);
  if (hdr.version != kVersion || !hdr.tierCount || hdr.tierCount > kMaxTiers ||
      hdr.tierCount > maxTiers)
    return false;
  const size_t dirEnd = kHeaderBytes + size_t(hdr.tierCount) * kEntryBytes;
  if (dirEnd > blobBytes) return false;
  for (uint32_t i = 0; i < hdr.tierCount; ++i) {
    const uint8_t *e = blob + kHeaderBytes + size_t(i) * kEntryBytes;
    TierEntry &t = tiers[i];
    t.gib = getU32(e + 0);
    t.flags = getU32(e + 4);
    t.logicalBytes = getU64(e + 8);
    memcpy(t.targetSeedSha256, e + 16, 32);
    t.payloadOffset = getU32(e + 48);
    t.payloadCompressedSize = getU32(e + 52);
    t.payloadRawSize = getU32(e + 56);
    t.pageCount = getU32(e + 60);
    if (!t.gib || !t.logicalBytes || (t.logicalBytes & 4095ULL) ||
        t.logicalBytes > (1ULL << 40) ||
        t.payloadOffset < dirEnd || t.payloadOffset > blobBytes ||
        t.payloadCompressedSize > blobBytes - t.payloadOffset) {
      return false;
    }
  }
  return true;
}

inline const TierEntry *selectTier(uint64_t availBlocks, const TierEntry *tiers,
                                   uint32_t tierCount, uint32_t overrideGib = 0) {
  if (!tiers || !tierCount || !availBlocks) return nullptr;
  const TierEntry *best = nullptr;
  for (uint32_t i = 0; i < tierCount; ++i) {
    const TierEntry &t = tiers[i];
    if (overrideGib && t.gib != overrideGib) continue;
    const uint64_t pages = t.logicalBytes / 4096ULL;
    const uint64_t needed = persist::windowBlocks(pages);
    if (needed > availBlocks) continue;
    if (!best || t.gib > best->gib) best = &t;
  }
  return best;
}

struct DeltaCursor {
  const uint8_t *raw;
  size_t len;
  uint32_t expectedCount;
  size_t pos;
  uint32_t parsed;
  bool valid;
  uint64_t idx;
  uint64_t flags;
  const uint8_t *page;

  void init(const uint8_t *r, size_t l, uint32_t cnt) {
    raw = r; len = l; expectedCount = cnt;
    pos = 0; parsed = 0; valid = false; idx = 0; flags = 0; page = nullptr;
  }

  bool next(uint64_t maxPages, bool &err) {
    err = false;
    if (pos >= len) {
      valid = false;
      if (parsed != expectedCount) err = true;
      return false;
    }
    if (len - pos < 16) { err = true; return false; }
    const uint64_t nextIdx = getU64(raw + pos);
    const uint64_t nextFlags = getU64(raw + pos + 8);
    if (nextIdx >= maxPages || (parsed > 0 && nextIdx <= idx)) {
      err = true;
      return false;
    }
    pos += 16;
    const uint8_t *nextPage = nullptr;
    if (nextFlags == kRecReplace) {
      if (len - pos < 4096) { err = true; return false; }
      nextPage = raw + pos;
      pos += 4096;
    } else if (nextFlags != kRecDelete) {
      err = true;
      return false;
    }
    idx = nextIdx;
    flags = nextFlags;
    page = nextPage;
    ++parsed;
    valid = true;
    return true;
  }
};

struct BaseCursor {
  const uint8_t *blob;
  uint64_t extCount;
  uint64_t extIdx;
  uint64_t extAt;
  uint64_t extLen;
  uint64_t extCursor;
  uint64_t pageOff;
  uint64_t idx;
  const uint8_t *page;
  bool valid;

  bool init(const uint8_t *p, uint64_t n, uint64_t *logical) {
    if (!ramPackedLayout(p, n, logical)) return false;
    blob = p;
    extCount = ramU64(p + 24);
    extIdx = 0;
    extAt = 0;
    extLen = 0;
    extCursor = 32 + extCount * 16;
    pageOff = 0;
    idx = 0;
    page = nullptr;
    valid = false;
    return true;
  }

  bool next() {
    for (;;) {
      while (pageOff >= extLen) {
        if (extIdx >= extCount) { valid = false; return false; }
        extAt = ramU64(blob + 32 + extIdx * 16);
        extLen = ramU64(blob + 40 + extIdx * 16);
        if (extIdx > 0) {
          extCursor += ramU64(blob + 40 + (extIdx - 1) * 16);
        }
        ++extIdx;
        pageOff = 0;
      }
      const uint8_t *src = blob + extCursor + pageOff;
      const uint64_t curIdx = (extAt + pageOff) / 4096ULL;
      pageOff += 4096ULL;
      uint8_t any = 0;
      for (unsigned k = 0; k < 4096; ++k) any |= src[k];
      if (!any) continue;
      idx = curIdx;
      page = src;
      valid = true;
      return true;
    }
  }
};

template<class Ops>
inline void freeSeedDisk(SeedDisk &d, Ops &ops) {
  if (d.page) {
    for (uint64_t k = 0; k < d.count; ++k) {
      if (d.page[k]) ops.freePage(d.page[k]);
    }
    ops.freePagePtrs(d.page, d.capacity ? d.capacity : 1);
  }
  if (d.index) ops.freeIndex(d.index, d.capacity ? d.capacity : 1);
  d = {};
}

template<class Ops>
inline bool mergeSeedWithDelta(const uint8_t *basePacked, uint64_t baseBytes,
                               const uint8_t *deltaRaw, size_t deltaRawBytes,
                               uint32_t deltaPageCount, uint64_t targetLogicalBytes,
                               SeedDisk &out, Ops &ops) {
  out = {};
  if (!targetLogicalBytes || (targetLogicalBytes & 4095ULL)) return false;
  const uint64_t maxPages = targetLogicalBytes / 4096ULL;

  // Pass 1: validate delta and count exact merged non-zero pages.
  BaseCursor bc{};
  uint64_t baseLogical = 0;
  if (!bc.init(basePacked, baseBytes, &baseLogical) || targetLogicalBytes < baseLogical)
    return false;
  DeltaCursor dc{};
  dc.init(deltaRaw, deltaRawBytes, deltaPageCount);
  bool err = false;
  bool hasB = bc.next();
  bool hasD = dc.next(maxPages, err);
  if (err) return false;

  uint64_t total = 0;
  while (hasB || hasD) {
    if (hasB && (!hasD || bc.idx < dc.idx)) {
      ++total;
      hasB = bc.next();
    } else if (hasD && (!hasB || dc.idx < bc.idx)) {
      if (dc.flags == kRecReplace) ++total;
      hasD = dc.next(maxPages, err);
      if (err) return false;
    } else {
      if (dc.flags == kRecReplace) ++total;
      hasB = bc.next();
      hasD = dc.next(maxPages, err);
      if (err) return false;
    }
  }

  out.bytes = targetLogicalBytes;
  out.count = 0;
  out.capacity = total;
  out.resident = 0;
  out.index = ops.allocIndex(total ? total : 1);
  out.page = ops.allocPagePtrs(total ? total : 1);
  if (!out.index || !out.page) {
    freeSeedDisk(out, ops);
    return false;
  }

  // Pass 2: materialize merged sorted SeedDisk.
  bc.init(basePacked, baseBytes, &baseLogical);
  dc.init(deltaRaw, deltaRawBytes, deltaPageCount);
  hasB = bc.next();
  hasD = dc.next(maxPages, err);
  if (err) {
    freeSeedDisk(out, ops);
    return false;
  }

  while (hasB || hasD) {
    const uint8_t *src = nullptr;
    uint64_t idx = 0;
    if (hasB && (!hasD || bc.idx < dc.idx)) {
      idx = bc.idx; src = bc.page;
      hasB = bc.next();
    } else if (hasD && (!hasB || dc.idx < bc.idx)) {
      if (dc.flags == kRecReplace) { idx = dc.idx; src = dc.page; }
      hasD = dc.next(maxPages, err);
      if (err) {
        freeSeedDisk(out, ops);
        return false;
      }
    } else {
      if (dc.flags == kRecReplace) { idx = dc.idx; src = dc.page; }
      hasB = bc.next();
      hasD = dc.next(maxPages, err);
      if (err) {
        freeSeedDisk(out, ops);
        return false;
      }
    }
    if (src) {
      if (out.count >= out.capacity) {
        freeSeedDisk(out, ops);
        return false;
      }
      uint8_t *copy = ops.allocate();
      if (!copy) {
        freeSeedDisk(out, ops);
        return false;
      }
      memcpy(copy, src, 4096);
      out.index[out.count] = idx;
      out.page[out.count] = copy;
      ++out.count;
      out.resident += 4096;
    }
  }
  if (out.count != total) {
    freeSeedDisk(out, ops);
    return false;
  }
  return true;
}

}  // namespace nuwa_delta
