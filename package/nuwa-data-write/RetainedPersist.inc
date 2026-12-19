// SPDX-License-Identifier: BSD-2-Clause
// Included after StoreGeometry. The root path and this adapter use the same
// retained slot, host lock, command buffer and completion/ownership rules.
#include "DisposableData.h" // Pinned seed identity and legacy format markers only.
#include "V1ResetMarker.h"
extern "C" uint8_t native_ram_block_seed_sha256[32];
extern "C" const char *volatile nuwa_data_persist_open_why;
// Diagnostic only: high word is the first failed store-write reason, low
// word is SCSI status/sense for an attributed CHECK CONDITION.
extern "C" {
volatile uint64_t nuwa_v1_ufs_write_failure = 0;
}

namespace {
using namespace NuwaData;
static Window persistWindow{};
static unsigned persistGptStatus;
static bool persistIdentityDiscovered = false;
static void persistWriteFailure(unsigned code, unsigned status = 0, unsigned sense = 0) {
  uint64_t expected = 0;
  const uint64_t value = (uint64_t(code) << 32) | (uint64_t(status & 0xff) << 24) |
                         (sense & 0xffffff);
  __atomic_compare_exchange_n(&nuwa_v1_ufs_write_failure, &expected, value, false,
                              __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}
static LiveGpt cachedLiveGpt() {
  return static_cast<LiveGpt>(__atomic_load_n(&persistGptStatus, __ATOMIC_RELAXED));
}
struct PersistHostLock {
  PersistHostLock() { IOLockLock(gHost.lock); }
  ~PersistHostLock() { IOLockUnlock(gHost.lock); }
};

static bool persistReadLocked(uint64_t lba, unsigned n, void *dst) {
  if (retainedReadLocked(lba, n) != CombinedRead::End::Success) return false;
  memcpy(dst, combined_hardware.virt + CombinedRead::Data, n * Block);
  return true;
}

static bool persistClearLegacyAnchorLocked(uint64_t lba, const uint8_t *zeroBlock);
static bool persistWriteLocked(uint64_t lba, unsigned n, const uint8_t *src);

static bool persistEnsureIdentityLocked(uint8_t (&ph)[Block], uint8_t (&pe)[Block]) {
  if (persistIdentityDiscovered) return true;
  const uint64_t cap = combined_state.blocks;
  if (!retainedReadyLocked() || cap < 64 ||
      !RootReadSession::media(combined_state, 0) ||
      !persistReadLocked(1, 1, ph) || !persistReadLocked(2, 1, pe)) {
    return false;
  }
  GptIdentity liveId{};
  if (!discoverIdentity(cap, ph, pe, liveId)) {
    __atomic_store_n(&persistGptStatus, unsigned(LiveGpt::Bad), __ATOMIC_RELAXED);
    return false;
  }
  nuwaDataIdentity = liveId;
  persistIdentityDiscovered = true;
  return true;
}

static bool persistCheckMediaLocked(Window window, uint64_t reserve, bool &reset,
                                    bool &autoReset, GptBuffers &g, unsigned &cleared, const char **why) {
  const uint64_t cap = combined_state.blocks;
  if (!retainedReadyLocked() || cap < 64 ||
      !RootReadSession::media(combined_state, 0) ||
      !persistReadLocked(1, 1, g.ph) || !persistReadLocked(2, 1, g.pe) ||
      !persistReadLocked(cap - 1, 1, g.bh)) return false;
  GptIdentity liveId{};
  if (!discoverIdentity(cap, g.ph, g.pe, liveId)) {
    __atomic_store_n(&persistGptStatus, unsigned(LiveGpt::Bad), __ATOMIC_RELAXED);
    return false;
  }
  nuwaDataIdentity = liveId;
  persistIdentityDiscovered = true;
  const auto &id = nuwaDataIdentity;
  const auto backup = le64(g.bh + 72);
  const bool valid = backup > id.lastUsable && backup < cap - 1 &&
      persistReadLocked(backup, 1, g.be) &&
      gpt(0, Block, id, {1, 2, g.ph, g.pe}, {cap - 1, backup, g.bh, g.be});
  __atomic_store_n(&persistGptStatus, unsigned(valid ? LiveGpt::Ok : LiveGpt::Bad), __ATOMIC_RELAXED);
  if (!valid) return false;

  // A v3 window can start below the v1 window but extend into it.
  using Legacy = DualBankLogOverlay<>;
  constexpr auto legacy = Legacy::Media;
  constexpr uint64_t v1Blocks = 1 + Legacy::Pages +
      (Legacy::Pages + 8ULL * Block - 1) / (8ULL * Block);
  static_assert(Disposable::Overlay::Media.first == legacy.first &&
                Disposable::Overlay::Media.blocks == legacy.blocks);
  bool disposable[2]{};
  if (window.first < legacy.first + legacy.blocks && legacy.first < window.first + window.blocks) {
    for (uint32_t i = 0; i < 2; ++i) {
      if (!persistReadLocked(legacy.first + i, 1, g.ph)) {
        if (reset) *why = "legacy-reset-read";
        return false;
      }
      if (Legacy::hasSuperblockMarker(g.ph, i)) { *why = "legacy-v3"; return false; }
      // Disposable initialization permits only SB0; SB1 must be entirely
      // empty even if it resembles a well-formed slot-1 superblock.
      if (reset && i == 1 && !zero(g.ph, Block)) {
        *why = "legacy-reset-sb1";
        return false;
      }
      disposable[i] = Disposable::Overlay::hasSuperblockMarker(g.ph, i);
      if (disposable[i] && !Disposable::Overlay::validSuperblockForSeed(g.ph, i, Disposable::Seed)) {
        *why = "legacy-reset-invalid";
        return false;
      }
      if (i == 1 && disposable[1]) {
        *why = "legacy-reset-sb1";
        return false;
      }
      if (i == 0 && disposable[0] && !reset) {
        reset = true;
        autoReset = true;
      }
    }
    if (disposable[0]) {
      // Independently qualify the entire old disposable window against the same
      // root-image guard and reserve before clearing its anchor.
      if (!reset ||
          !placement(id, gStoreGeometry.imageBytes, reserve, legacy) ||
          !retainedSlot.dataAllowed(retainedReadyLocked()) || !retainedOwnershipLocked()) {
        *why = "legacy-reset-guard";
        return false;
      }
    }
  }
  // Read the v1 header before the first reset write.
  if (!persistReadLocked(window.first, 1, g.bh)) {
    if (reset) *why = "legacy-reset-read";
    return false;
  }
  if (!reset && (V1ResetMarker::present(g.bh) || memcmp(g.bh, "SHNGDATA", 8) != 0)) {
    reset = true;
    autoReset = true;
  }
  if (reset) {
    if (!retainedSlot.dataAllowed(retainedReadyLocked()) || !retainedOwnershipLocked()) {
      *why = "legacy-reset-guard";
      return false;
    }
    nuwa_data_persist_open_why = "- rst=ready";
    V1ResetMarker::set(g.bh);
    if (!persistWriteLocked(window.first, 1, g.bh)) {
      *why = "legacy-reset-marker-write";
      return false;
    }
    nuwa_data_persist_open_why = "- rst=progress";
    memset(g.ph, 0, Block);
    if (disposable[0]) {
      if (!persistClearLegacyAnchorLocked(legacy.first, g.ph)) {
        *why = "legacy-reset-write-1";
        return false;
      }
      cleared = 1;
      nuwa_data_persist_open_why = "- rst=clean1";
    }
  }
  return retainedSlot.dataAllowed(retainedReadyLocked());
}

static bool persistWriteLocked(uint64_t lba, unsigned n, const uint8_t *src) {
  if (!retainedSlot.dataAllowed(retainedReadyLocked()) ||
      !RootReadSession::span(combined_state, 0, lba, n) ||
      !retainedSlot.submit(true, retainedOwnershipLocked())) {
    persistWriteFailure(0x100); // admission, span, or ownership refusal
    return false;
  }
  combined_state.readLba = lba;
  combined_state.readBlocks = n;
  const auto end = CombinedRead::issue(combined_hardware, combined_state,
                                       CombinedRead::Command::WriteVolatile, src);
  const auto evidence = end == CombinedRead::End::Success
      ? (combined_state.returned == n * Block ? Evidence::FullWrite : Evidence::Unowned)
      : retainedCompletion(end, false);
  if (retainedSlot.complete(evidence)) return true;
  persistWriteFailure(end == CombinedRead::End::Success ?
      (combined_state.returned == n * Block ? 0x103 : 0x102) : unsigned(end),
      end == CombinedRead::End::Scsi ? combined_state.status : 0,
      end == CombinedRead::End::Scsi ? combined_state.sense : 0);
  retainQuarantineLocked();
  return false;
}

static bool persistClearLegacyAnchorLocked(uint64_t lba, const uint8_t *zeroBlock) {
  constexpr Window anchors{DualBankLogOverlay<>::Media.first, 1};
  return anchors.contains(0, Block, lba, 1) && persistWriteLocked(lba, 1, zeroBlock);
}

static constexpr unsigned persistMax = CombinedRead::Max / Block;
static_assert(persistMax == 128);
}

extern "C" unsigned native_ufs_store_mode (void)
{
  uint32_t mode = 0, conflict = 0;
  return PE_parse_boot_argn("sheng-data-persist", &mode, sizeof mode) && mode == 2 &&
         !PE_parse_boot_argn("sheng-log", &conflict, sizeof conflict) ? 2 : 0;
}

extern "C" int native_ufs_store_avail_blocks (uint64_t *availBlocks, uint64_t *userdataBlocks)
{
  if (!availBlocks || !gHost.lock) return 0;
  *availBlocks = 0;
  if (userdataBlocks) *userdataBlocks = 0;
  auto *g = static_cast<GptBuffers *>(IOMallocZero(sizeof(GptBuffers)));
  if (!g) return 0;
  uint32_t mib = kDefaultReserveMiB;
  if (!PE_parse_boot_argn("sheng-log-reserve", &mib, sizeof mib) || mib > 16384)
    mib = kDefaultReserveMiB;
  const uint64_t reserve = uint64_t(mib) * 256;
  bool ok = false;
  {
    PersistHostLock lock;
    if (persistEnsureIdentityLocked(g->ph, g->pe) && gStoreGeometry.valid) {
      const auto &id = nuwaDataIdentity;
      const uint64_t end = id.userdataLast + 1;
      const uint64_t partition = end - id.userdataFirst;
      const uint64_t image = gStoreGeometry.imageBytes / Block +
                             (gStoreGeometry.imageBytes % Block != 0);
      if (gStoreGeometry.first == id.userdataFirst &&
          gStoreGeometry.last == id.userdataLast &&
          gStoreGeometry.imageBytes &&
          reserve >= kLogReserveBlocks + kExportBlocks &&
          reserve < partition &&
          image <= partition - reserve &&
          Guard < (partition - reserve) - image) {
        *availBlocks = (partition - reserve) - image - Guard;
        if (userdataBlocks) *userdataBlocks = partition;
        ok = true;
      }
    }
  }
  IOFree(g, sizeof(GptBuffers));
  return ok ? 1 : 0;
}

extern "C" int native_ufs_store_open (uint64_t blocks, uint64_t *firstLba, const char **why)
{
  if (why) *why = "retained persistence window refused";
  if (!native_ufs_store_mode() || !gHost.lock) return 0;
  uint32_t mib = kDefaultReserveMiB;
  if (!PE_parse_boot_argn("sheng-log-reserve", &mib, sizeof mib) || mib > 16384)
    mib = kDefaultReserveMiB;
  const uint64_t reserve = uint64_t(mib) * 256;
  uint32_t resetValue = 0;
  bool reset = PE_parse_boot_argn("sheng-data-reset", &resetValue, sizeof resetValue) &&
               (resetValue == 1 || resetValue == 2);
  bool autoReset = false;
  auto *g = static_cast<GptBuffers *>(IOMallocZero(sizeof(GptBuffers)));
  if (!g) return 0;
  bool ok = false;
  unsigned cleared = 0;
  Window window{};
  const char *failure = "retained persistence window refused";
  {
    PersistHostLock lock;
    if (persistEnsureIdentityLocked(g->ph, g->pe)) {
      const auto &id = nuwaDataIdentity;
      const auto end = id.userdataLast + 1;
      const auto partition = end - id.userdataFirst;
      if (reserve >= kLogReserveBlocks + kExportBlocks && reserve < partition &&
          blocks && blocks <= partition - reserve) {
        window = Window{end - reserve - blocks, blocks};
        ok = !persistWindow.blocks && gStoreGeometry.valid &&
             gStoreGeometry.first == id.userdataFirst && gStoreGeometry.last == id.userdataLast &&
             !zero(native_ram_block_seed_sha256, 32) &&
             placement(id, gStoreGeometry.imageBytes, reserve, window) &&
             persistCheckMediaLocked(window, reserve, reset, autoReset, *g, cleared, &failure);
        if (ok) persistWindow = window;
      }
    }
  }
  IOFree(g, sizeof(GptBuffers));
  if (!ok) { if (why) *why = failure; return 0; }
  if (firstLba) *firstLba = window.first;
  if (why) *why = autoReset ? (cleared == 3 ? "auto-reset-3" :
                               cleared == 2 ? "auto-reset-2" :
                               cleared == 1 ? "auto-reset-1" : "auto-reset-0")
                            : (reset ? (cleared == 3 ? "legacy-reset-3" :
                                        cleared == 2 ? "legacy-reset-2" :
                                        cleared == 1 ? "legacy-reset-1" : "legacy-reset-0") : "");
  return 1;
}

extern "C" int native_ufs_store_read (uint64_t rel, uint32_t blocks, void *dst)
{
  if (!gHost.lock || !dst) return 0;
  PersistHostLock lock;
  if (rel >= persistWindow.blocks ||
      !persistWindow.contains(0, Block, persistWindow.first + rel, blocks)) return 0;
  auto *p = static_cast<uint8_t *>(dst);
  for (uint32_t done = 0; done < blocks;) {
    const auto n = blocks - done > persistMax ? persistMax : blocks - done;
    if (!persistReadLocked(persistWindow.first + rel + done, n, p + uint64_t(done) * Block)) return 0;
    done += n;
  }
  return 1;
}

extern "C" int native_ufs_store_write (uint64_t rel, uint32_t blocks, const void *src)
{
  if (!gHost.lock || !src) { persistWriteFailure(0x101); return 0; }
  PersistHostLock lock;
  if (rel >= persistWindow.blocks ||
      !persistWindow.contains(0, Block, persistWindow.first + rel, blocks)) {
    persistWriteFailure(0x101); return 0;
  }
  const auto *p = static_cast<const uint8_t *>(src);
  for (uint32_t done = 0; done < blocks;) {
    const auto n = blocks - done > persistMax ? persistMax : blocks - done;
    if (!persistWriteLocked(persistWindow.first + rel + done, n, p + uint64_t(done) * Block)) return 0;
    done += n;
  }
  return 1;
}

extern "C" int native_ufs_store_sync (void)
{
  if (!gHost.lock) return 0;
  PersistHostLock lock;
  // V1-NODUR: prior commands completed under this lock. This orders host
  // operations and rechecks ownership; it does not flush the device cache.
  return persistWindow.blocks && retainedSlot.dataAllowed(retainedReadyLocked()) &&
         retainedOwnershipLocked();
}

// Stage 3: Multi-slot (up to 4 concurrent UTRD slots) vectored store read for RamBlock.
// Submits up to 4 independent reads (<= 64 KiB each) in a single UTRLDBR doorbell write.
// Falls back cleanly to single-slot persistReadLocked() for single or >64 KiB entries.
extern "C" int native_ufs_store_readv (const uint64_t *rels, const uint32_t *counts,
                                       void *const *dsts, uint32_t n)
{
  if (!gHost.lock || !rels || !counts || !dsts || n == 0) return 0;
  PersistHostLock lock;
  if (!persistWindow.blocks || !retainedReadyLocked()) return 0;
  for (uint32_t i = 0; i < n; ++i) {
    if (!counts[i] || !dsts[i] || rels[i] >= persistWindow.blocks ||
        !persistWindow.contains(0, Block, persistWindow.first + rels[i], counts[i])) {
      return 0;
    }
  }
  uint32_t idx = 0;
  while (idx < n) {
    // Check if we can batch 2..4 slots (each <= 16 blocks = 64 KiB, fits inside kDataMax=512 KiB)
    uint32_t batch = 0;
    while (idx + batch < n && batch < 4u && counts[idx + batch] <= 16u) {
      ++batch;
    }
    if (batch <= 1u || !CombinedRead::fastGuard(combined_hardware, combined_state)) {
      const uint32_t total = counts[idx];
      auto *p = static_cast<uint8_t *>(dsts[idx]);
      for (uint32_t done = 0; done < total;) {
        const uint32_t c = total - done > persistMax ? persistMax : total - done;
        if (!persistReadLocked(persistWindow.first + rels[idx] + done, c, p + uint64_t(done) * Block)) {
          return 0;
        }
        done += c;
      }
      ++idx;
      continue;
    }
    // Encode `batch` slots (0..batch-1) into UTRD[slot], UCD[slot] (1 KiB stride), Data[slot] (64 KiB stride)
    uint32_t mask = 0;
    for (uint32_t s = 0; s < batch; ++s) {
      combined_state.tag = combined_state.tag == 255 ? 1 : uint8_t(combined_state.tag + 1);
      const uint32_t nBytes = counts[idx + s] * Block;
      const uint64_t lba = persistWindow.first + rels[idx + s];
      uint32_t *utrd = reinterpret_cast<uint32_t *>(combined_hardware.virt + s * 32u);
      const uint32_t ucdOff = kUcdOffset + s * 2048u;
      const uint32_t dataOff = CombinedRead::Data + s * 65536u;
      uint8_t *ucd = combined_hardware.virt + ucdOff;
      memset(utrd, 0, 32u);
      memset(ucd, 0, kPrdtOffset + 32u);
      const uint64_t ucdPhys = combined_hardware.phys + ucdOff;
      utrd[0] = 0x10000000U | (2U << 25);
      utrd[2] = 0x0fU;
      utrd[4] = uint32_t(ucdPhys);
      utrd[5] = uint32_t(ucdPhys >> 32);
      utrd[6] = (512U >> 2) | ((kRspOffset >> 2) << 16);
      utrd[7] = 1U | ((kPrdtOffset >> 2) << 16);
      uint32_t *prd = reinterpret_cast<uint32_t *>(ucd + kPrdtOffset);
      const uint64_t dataPhys = combined_hardware.phys + dataOff;
      prd[0] = uint32_t(dataPhys);
      prd[1] = uint32_t(dataPhys >> 32);
      prd[2] = 0;
      prd[3] = nBytes - 1U;
      ucd[0] = 0x01;
      ucd[1] = 0x40;
      ucd[2] = 0;
      ucd[3] = combined_state.tag;
      CombinedRead::put32(ucd + 12, nBytes);
      ucd[16] = 0x28;
      CombinedRead::put32(ucd + 18, uint32_t(lba));
      ucd[23] = uint8_t(counts[idx + s] >> 8);
      ucd[24] = uint8_t(counts[idx + s]);
      cacheCivac(ucd, 64);
      cacheCivac(ucd + kPrdtOffset, 64);
      cacheInvalidate(ucd + kRspOffset, 512);
      mask |= (1u << s);
    }
    cacheCivac(combined_hardware.virt, batch * 32u);
    hostWrite(0x20, 1);
    uint64_t deadline = 0;
    clock_interval_to_deadline(1000000U, kMicrosecondScale, &deadline);
    hostWrite(0x58, mask);
    uint32_t polls = 0;
    while ((read32(combined_hardware.hc, 0x58) & mask) != 0) {
      if (read32(combined_hardware.hc, 0x20) & kUfsFatalStatus) {
        retainQuarantineLocked();
        return 0;
      }
      if (mach_absolute_time() >= deadline) {
        retainQuarantineLocked();
        return 0;
      }
      if (++polls < 32u) __asm__ volatile("yield" ::: "memory");
      else if (polls < 80u) IODelay(1);
      else IODelay(5);
    }
    cacheInvalidate(combined_hardware.virt, batch * 32u);
    for (uint32_t s = 0; s < batch; ++s) {
      const uint32_t ocs = *reinterpret_cast<volatile uint32_t *>(combined_hardware.virt + s * 32u + 8u) & 0xffU;
      const uint32_t ucdOff = kUcdOffset + s * 2048u;
      const uint32_t dataOff = CombinedRead::Data + s * 65536u;
      const uint32_t nBytes = counts[idx + s] * Block;
      cacheInvalidate(combined_hardware.virt + ucdOff + kRspOffset, 512);
      const volatile uint8_t *rsp = combined_hardware.virt + ucdOff + kRspOffset;
      if (ocs != 0 || rsp[0] != 0x21 || rsp[6] != 0 || rsp[7] != 0) {
        retainQuarantineLocked();
        return 0;
      }
      cacheInvalidate(combined_hardware.virt + dataOff, nBytes);
      memcpy(dsts[idx + s], combined_hardware.virt + dataOff, nBytes);
    }
    idx += batch;
  }
  return 1;
}

// Read-only helper for non-root LUNs (e.g. LUN 4 sde / modem_a firmware).
// Serialized under gHost.lock; never touches WriteVolatile or retainedSlot.writeError_.
extern "C" int native_ufs_read_lun_blocks (uint8_t lun, uint64_t lba, uint32_t blocks, void *dst)
{
  if (!gHost.lock || lun == 0 || lun > 7 || !blocks || !dst) return 0;
  static uint64_t sLunBlocks[8] = {};
  PersistHostLock lock;
  if (!retainedReadyLocked() || !retainedOwnershipLocked()) return 0;
  struct RestoreLun {
    ~RestoreLun() { combined_state.readLun = 0; }
  } restoreLun;
  combined_state.readLun = lun;
  if (!sLunBlocks[lun]) {
    CombinedRead::End end = CombinedRead::End::Scsi;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
      end = CombinedRead::issue(combined_hardware, combined_state, CombinedRead::Command::Capacity);
      if (end == CombinedRead::End::Success) break;
      if (end != CombinedRead::End::Scsi) { retainQuarantineLocked(); return 0; }
    }
    if (end != CombinedRead::End::Success) return 0;
    const uint32_t lastLba = CombinedRead::be32(combined_hardware.virt + CombinedRead::Data);
    const uint32_t blkLen  = CombinedRead::be32(combined_hardware.virt + CombinedRead::Data + 4);
    if (blkLen != Block || lastLba == 0 || lastLba == UINT32_MAX) return 0;
    sLunBlocks[lun] = uint64_t(lastLba) + 1ULL;
  }
  if (lba >= sLunBlocks[lun] || blocks > sLunBlocks[lun] - lba ||
      lba > UINT32_MAX || blocks - 1 > UINT32_MAX - lba) return 0;
  auto *out = static_cast<uint8_t *>(dst);
  for (uint32_t done = 0; done < blocks;) {
    const uint32_t n = blocks - done > persistMax ? persistMax : blocks - done;
    combined_state.readLba = lba + done;
    combined_state.readBlocks = n;
    const auto end = CombinedRead::issue(combined_hardware, combined_state, CombinedRead::Command::Read);
    if (end != CombinedRead::End::Success) {
      if (end != CombinedRead::End::Scsi) retainQuarantineLocked();
      return 0;
    }
    memcpy(out + uint64_t(done) * Block, combined_hardware.virt + CombinedRead::Data, uint64_t(n) * Block);
    done += n;
  }
  return 1;
}
