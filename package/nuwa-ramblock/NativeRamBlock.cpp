// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOLib.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <IOKit/storage/IOStorageDeviceCharacteristics.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <IOKit/IOBSD.h>
#include <sys/param.h>
#include <libkern/crypto/sha2.h>
#include <mach/machine.h>
#include <machine/machine_routines.h>
#include <vm/vm_kern.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <libkern/zlib.h>
#include "SparseDisk.h"
#include "PersistOverlay.h"
#include "DirectDisk.h"
#include "PersistOpenReason.h"
#include "NuwaDataDelta.h"
#include "../nuwa-data-write/DualBankLogOverlay.h"
#if defined(NUWA_V1_NODUR)
#include "../nuwa-data-write/V1ResetMarker.h"
#endif
#if defined(NUWA_DISPOSABLE_DATA)
#include "../nuwa-data-write/DisposableData.h"
// Diagnostic experiment only: accept Force Unit Access as an ordinary request
// and accept cache flushes without a media-durability claim. Off by default;
// the production path and every ordinary build keep the FUA refusal.
#ifndef NUWA_DISPOSABLE_FUA_PERMISSIVE
#define NUWA_DISPOSABLE_FUA_PERMISSIVE 0
#endif
#endif

extern "C" {
extern unsigned long gPhysBase, gPhysSize;
int native_ram_block_volume_device(const char *, dev_t *, char *, size_t);
volatile uint32_t native_ram_block_ready = 0;
volatile uint64_t native_ram_block_bytes = 0;
volatile uint64_t native_ram_block_reads = 0;
volatile uint64_t native_ram_block_writes = 0;
volatile uint64_t native_ram_block_failures = 0;
volatile uint64_t native_ram_block_resident_bytes = 0;
volatile uint32_t native_ram_block_sparse = 0;
uint8_t native_ram_block_seed_sha256[32];
// Optional persistence of the changed pages through a board-provided store window (see PersistOverlay.h). All weak: a build
// without the provider keeps the volatile disk.
unsigned native_ufs_store_mode(void) __attribute__((weak_import));
int native_ufs_store_open(uint64_t, uint64_t *, const char **) __attribute__((weak_import));
int native_ufs_store_avail_blocks(uint64_t *, uint64_t *) __attribute__((weak_import));
int native_ufs_store_read(uint64_t, uint32_t, void *) __attribute__((weak_import));
int native_ufs_store_write(uint64_t, uint32_t, const void *) __attribute__((weak_import));
int native_ufs_store_sync(void) __attribute__((weak_import));
#if defined(NUWA_DISPOSABLE_DATA)
int native_ufs_store_order(void);
#endif
unsigned native_ufs_store_gpt_check(void) __attribute__((weak_import));
// Diagnostics. state: 0 off, 1 blank (read-only probe), 2 resumed, 3 fresh (Install and boot), 4 refused/failed, 5 degraded after an I/O
// error, 6 resumed read-only (probe), 7 kept: the store holds no Data of this seed and no reset was asked, so it is left untouched and
// this boot's Data runs from the seed alone (header: why). header: persist::checkHeader result.
volatile uint32_t native_data_persist_state = 0, native_data_persist_header = 9, native_data_persist_gpt = 0xff, native_data_persist_gpt_after = 0xff;
const char *volatile nuwa_data_persist_open_why = nullptr;
// r24 (nuwa fork of this upstream driver): why native_ram_block_volume_seed() failed, for the
// DATA row's serr field.  0 = not run or success, 1 = the disk object is not ready,
// 2 = no IOMedia matched the volume UUID, 3 = a match lacks its UUID or BSD properties,
// 4 = no NativeRamBlock in the match's provider chain, 5 = the disk has no usable seed
// (seedInfo()/available() false).
volatile uint32_t native_ram_block_seed_reason = 0;
// r25 (nuwa fork): the last NativeRamBlock::start() rejection code (0 = none yet), drawn on the
// diagnostic page next to ready/init-count.  1..9 as in the "start reject N" console lines.
volatile int32_t nuwa_ram_block_reject = 0;
volatile uint64_t native_data_persist_pages = 0, native_data_persist_loaded = 0, native_data_persist_writes = 0,
                  native_data_persist_syncs = 0, native_data_persist_errors = 0, native_data_persist_first_lba = 0,
                  native_data_persist_present = 0;
volatile uint32_t native_data_tier_gib = 0;
volatile uint32_t native_data_bitmap_us = 0;
extern const uint8_t nuwa_data_deltas_blob[] __attribute__((weak_import));
extern const uint32_t nuwa_data_deltas_size __attribute__((weak_import));
// Upstream RamBlock@847e720 data disk I/O telemetry counters (mach_absolute_time ticks).
volatile uint64_t native_data_io_reads = 0, native_data_io_read_bytes = 0, native_data_io_read_ticks = 0,
                  native_data_io_writes = 0, native_data_io_write_bytes = 0, native_data_io_write_ticks = 0,
                  native_data_io_gate_ticks = 0, native_data_io_max_ticks = 0;
volatile uint32_t native_data_write_back = 0;
#if defined(NUWA_V1_NODUR)
// High word: diagnostic source; low word: the actual IOReturn. Separate
// latches retain the first failure overall and the first after attach begins.
volatile uint64_t nuwa_v1_write_failure = 0, nuwa_v1_write_failure_attached = 0;
#endif
#if defined(NUWA_DISPOSABLE_DATA)
// Diagnostic counters for the FUA-permissive experiment: FUA requests seen at
// the RamBlock gate and successful (non-durable) cache flushes. The renderer
// reads them; no storage, boot or authentication decision reads them.
volatile uint64_t nuwa_disposable_fua_requests = 0;
volatile uint64_t nuwa_disposable_flushes = 0;
#endif
}

#if defined(NUWA_V1_NODUR)
static void nuwaV1WriteFailure(unsigned source, IOReturn status, bool attached) {
  const uint64_t value = (uint64_t(source) << 32) | uint32_t(status);
  uint64_t expected = 0;
  __atomic_compare_exchange_n(&nuwa_v1_write_failure, &expected, value, false,
                              __ATOMIC_RELAXED, __ATOMIC_RELAXED);
  if (attached) {
    expected = 0;
    __atomic_compare_exchange_n(&nuwa_v1_write_failure_attached, &expected, value, false,
                                __ATOMIC_RELAXED, __ATOMIC_RELAXED);
  }
}
#endif

class NativeRamBlock : public IOBlockStorageDevice {
  OSDeclareDefaultStructors(NativeRamBlock)
  IOLock *gate = nullptr;
  uint8_t *memory = nullptr;
  uint64_t capacity = 0;
  bool online = false;
  RamSparseDisk sparse = {};
  // A disk above 2 GiB keeps only the nonzero pages of its seed (SeedDisk.h), in memory proportional to the content, and is served by the
  // direct (store-backed) path alone: it needs the persistent store open read-write, or its requests fail.
  SeedDisk big = {};
  bool isBig = false;
  uint8_t seedHash[32] = {};
  persist::Overlay overlay;
  uint8_t *overlayBits = nullptr, *stage = nullptr;   // stage: kStagePages pages, one write or read run
  static constexpr uint32_t kStagePages = 64;
  static constexpr uint32_t kStagePool = 16, kRanges = 32;
  static constexpr uint64_t kMaxTransferBytes = 4ull << 20;
  static constexpr unsigned kReadExtra = 3;
  uint8_t *stagePool[kStagePool] = {};
  uint32_t stageFree = 0, stageCount = 0;
  IOLock *poolLock = nullptr, *rangeLock = nullptr, *bitLock = nullptr;
  struct PageRange { uint64_t first, last; bool used; } ranges[kRanges] = {};
  uint32_t inflight = 0;
  bool storeAttached = false;
  // Direct mode (the store is open read-write): changed pages live in the store window only, never in RAM; reads of them go to the
  // window. A failed store write stops further writes. In v1, directFailed also records a failed mode-2 attach.
  bool direct = false, directFailed = false;
#if defined(NUWA_DATA_CANDIDATE)
#if defined(NUWA_DISPOSABLE_DATA)
  using DataOverlay = NuwaData::Disposable::Overlay;
#else
  using DataOverlay = NuwaData::DualBankLogOverlay<>;
#endif
  DataOverlay dataOverlay;
  DataOverlay::Workspace *dataWorkspace = nullptr;
#endif
  struct StoreOps {
    // With V1-NODUR the upstream PersistOverlay.h FUA/durable-write assumption
    // does not hold: write/sync counters describe command completion, not media durability.
#if defined(NUWA_V1_NODUR)
    unsigned failedOp = 0;
    uint8_t *resetHeader = nullptr;
    bool read(uint64_t b, uint32_t n, void *d) {
      __atomic_fetch_add(&native_data_persist_loaded, n, __ATOMIC_RELAXED);
      int ok = native_ufs_store_read(b, n, d);
      if (!ok) failedOp = 1;
      return ok;
    }
    bool write(uint64_t b, uint32_t n, const void *s) {
      if (resetHeader && b == 0 && n == 1) {
        memcpy(resetHeader, s, persist::kBlock);
        NuwaData::V1ResetMarker::set(resetHeader);
        s = resetHeader;
      }
      int ok = native_ufs_store_write(b, n, s);
      if (!ok) failedOp = 2;
      return ok;
    }
    bool finishReset() {
      NuwaData::V1ResetMarker::clear(resetHeader);
      return native_ufs_store_write(0, 1, resetHeader) && native_ufs_store_sync();
    }
#else
    bool read(uint64_t b, uint32_t n, void *d) { __atomic_fetch_add(&native_data_persist_loaded, n, __ATOMIC_RELAXED); return native_ufs_store_read(b, n, d); }
    bool write(uint64_t b, uint32_t n, const void *s) { return native_ufs_store_write(b, n, s); }
#endif
    bool sync() { return native_ufs_store_sync(); }
  };
#if defined(NUWA_DISPOSABLE_DATA)
  struct DisposableOps : StoreOps {
    bool sync() { return native_ufs_store_order(); } // Internal sequencing only.
  };
#endif
  uint8_t *takeStage() {
    IOLockLock(poolLock);
    while (!stageFree) IOLockSleep(poolLock, &stageFree, THREAD_UNINT);
    const unsigned k = static_cast<unsigned>(__builtin_ctz(stageFree));
    stageFree &= ~(1u << k);
    IOLockUnlock(poolLock);
    return stagePool[k];
  }
  uint8_t *tryTakeStage() {
    IOLockLock(poolLock);
    uint8_t *buffer = nullptr;
    if (stageFree) {
      const unsigned k = static_cast<unsigned>(__builtin_ctz(stageFree));
      stageFree &= ~(1u << k);
      buffer = stagePool[k];
    }
    IOLockUnlock(poolLock);
    return buffer;
  }
  void giveStage(uint8_t *buffer) {
    IOLockLock(poolLock);
    for (unsigned k = 0; k < stageCount; ++k) if (stagePool[k] == buffer) stageFree |= 1u << k;
    IOLockWakeup(poolLock, &stageFree, true);
    IOLockUnlock(poolLock);
  }
  void takeRange(uint64_t first, uint64_t last) {
    IOLockLock(rangeLock);
    for (;;) {
      int slot = -1;
      bool busy = false;
      for (unsigned k = 0; k < kRanges; ++k) {
        if (!ranges[k].used) { if (slot < 0) slot = static_cast<int>(k); continue; }
        if (ranges[k].first <= last && first <= ranges[k].last) busy = true;
      }
      if (!busy && slot >= 0) { ranges[slot] = {first, last, true}; break; }
      IOLockSleep(rangeLock, ranges, THREAD_UNINT);
    }
    IOLockUnlock(rangeLock);
  }
  void giveRange(uint64_t first, uint64_t last) {
    IOLockLock(rangeLock);
    for (unsigned k = 0; k < kRanges; ++k)
      if (ranges[k].used && ranges[k].first == first && ranges[k].last == last) { ranges[k].used = false; break; }
    IOLockWakeup(rangeLock, ranges, false);
    IOLockUnlock(rangeLock);
  }
  struct BitCommit {
    NativeRamBlock *disk; StoreOps &store;
    bool operator()(uint64_t index, uint32_t count) {
      IOLockLock(disk->bitLock);
      const bool ok = disk->overlay.commitRun(store, index, count);
      IOLockUnlock(disk->bitLock);
      return ok;
    }
  };
  IOReturn directReadWrite(IOMemoryDescriptor *buffer, uint64_t offset, uint64_t bytes, uint64_t *actual, uint64_t *waited);
  void persistFailed() { overlay.active = false; native_data_persist_state = 5; __atomic_fetch_add(&native_data_persist_errors, 1, __ATOMIC_RELAXED); }
#if defined(NUWA_DATA_CANDIDATE)
  // Caller holds gate. Bytes in a write run are acknowledged only after its
  // single commit succeeds. A short descriptor read never submits that run.
  template<class BufferOps>
  uint64_t candidateIO(bool write, uint64_t offset, uint64_t bytes, BufferOps &buffer) {
#if defined(NUWA_DISPOSABLE_DATA)
    DisposableOps store;
#else
    StoreOps store;
#endif
    const auto load = [&](uint64_t page, uint8_t *dst) {
      if (dataOverlay.has(page)) return dataOverlay.read(store, page, dst);
      const uint8_t *seed = isBig ? big.find(page) : sparse.find(page);
      if (seed) memcpy(dst, seed, NuwaData::Block);
      else memset(dst, 0, NuwaData::Block);
      return true;
    };
    uint64_t actual = 0;
    bool storeError = false;
    while (!directFailed && actual < bytes) {
      const uint64_t at = offset + actual;
      if (!write) {
        const uint64_t skip = at % NuwaData::Block;
        uint64_t n = NuwaData::Block - skip;
        if (n > bytes - actual) n = bytes - actual;
        if (!load(at / NuwaData::Block, stage)) { storeError = true; break; }
        const uint64_t got = buffer.copy(actual, stage + skip, n);
        actual += got;
        if (got != n) break;
        continue;
      }
      const uint64_t runFirst = at / NuwaData::Block;
      uint64_t runBytes = 0;
      uint32_t runCount = 0;
      while (runCount < kStagePages && runBytes < bytes - actual) {
        const uint64_t skip = (at + runBytes) % NuwaData::Block;
        uint64_t n = NuwaData::Block - skip;
        if (n > bytes - actual - runBytes) n = bytes - actual - runBytes;
        auto *dst = stage + runCount * NuwaData::Block;
        if ((skip || n != NuwaData::Block) && !load(runFirst + runCount, dst)) {
          storeError = true;
          break;
        }
        if (buffer.read(actual + runBytes, dst + skip, n) != n) return actual;
        runBytes += n;
        ++runCount;
      }
      if (storeError || !dataOverlay.writeRun(store, runFirst, runCount, stage)) {
        storeError = true;
        break;
      }
      actual += runBytes;
      __atomic_fetch_add(&native_data_persist_writes, runCount, __ATOMIC_RELAXED);
#if !defined(NUWA_DISPOSABLE_DATA)
      __atomic_fetch_add(&native_data_persist_syncs, 1, __ATOMIC_RELAXED);
#endif
      native_data_persist_present = dataOverlay.presentCount();
    }
    if (storeError) {
      directFailed = true;
      native_data_persist_state = 5;
      __atomic_fetch_add(&native_data_persist_errors, 1, __ATOMIC_RELAXED);
    }
    return actual;
  }
#endif
public:
  // Called once, before the Data volume is mounted (native_ram_block_volume_seed): open the store window, put the pages that
  // earlier boots changed back into the sparse disk, and from then on write changed pages through. The seed identity
  // (seedHash) is not affected. A failed mode-2 attach must not be acknowledged as a successful synchronize.
  // sheng-data-reset=1 or 2 (the boot menu's Install and boot) starts the overlay over (the old pages are dropped, not applied); 2 also
  // asks for Setup (BootWatchdogPolicy.c). It is the only way the store is made anew: a store of another seed, a blank or a damaged one
  // is kept as it is on any other boot.
  static bool discardRequested() {
    uint32_t v = 0;
    if (PE_parse_boot_argn("sheng-data-reset", &v, sizeof v) && (v == 1 || v == 2)) return true;
    v = 0;
    return PE_parse_boot_argn("data-reset", &v, sizeof v) && (v == 1 || v == 2);
  }
  void attachStore() {
    if (!gate) return;
    IOLockLock(gate);
    if (storeAttached) { IOLockUnlock(gate); return; }
    storeAttached = true;
    unsigned mode = &native_ufs_store_mode ? native_ufs_store_mode() : 0;
#if !defined(NUWA_DATA_CANDIDATE)
    // A mode-2 request fails unless the v1 overlay classifies the window.
    directFailed = mode == 2;
#endif
    if (mode && (sparse.pages || isBig) && &native_ufs_store_open && &native_ufs_store_read && &native_ufs_store_write &&
        &native_ufs_store_sync && &native_ufs_store_gpt_check) {
      uint64_t pages = (isBig ? big.bytes : sparse.bytes) / 4096, first = 0;
      const char *why = "";
      native_data_persist_pages = pages;
      // The retained Data candidate exports a cached root-layout result, not
      // a diagnostic I/O. Write authorization independently validates both GPTs.
      native_data_persist_gpt = native_ufs_store_gpt_check();
      uint64_t window = persist::windowBlocks(pages);
#if defined(NUWA_DATA_CANDIDATE)
      if (mode == 2) window = DataOverlay::overlayBlocks(pages);
      int opened = native_ufs_store_open(window, &first, &why);
#else
      // Reserved size selects v3 in the retained write preflight. Never let
      // a v1 caller select that route, even if its logical size happens to fit.
      int opened = 0;
      if (mode == 2 && window == NuwaData::DualBankLogOverlay<>::Media.blocks) why = "size";
      else opened = native_ufs_store_open(window, &first, &why);
#endif
      nuwa_data_persist_open_why = nuwa_persist_open_reason(opened, why);
      if (!opened) {
#if defined(NUWA_DISPOSABLE_DATA)
        direct = directFailed = true;
#endif
        native_data_persist_state = 4;
        IOLog("NativeRamBlock: persistent store refused: %s\n", why);
      } else {
        native_data_persist_first_lba = first;
#if defined(NUWA_DATA_CANDIDATE)
        if (mode == 2) {
          // Once a window is attached, never use the seed-only path for
          // damaged, foreign, or indeterminate overlay state.
          direct = true;
          dataWorkspace = static_cast<DataOverlay::Workspace *>(IOMallocZero(sizeof(DataOverlay::Workspace)));
          auto *seenScratch = static_cast<DataOverlay::SeenScratch *>(IOMallocZero(sizeof(DataOverlay::SeenScratch)));
          stage = static_cast<uint8_t *>(IOMallocZero(kStagePages * NuwaData::Block));
#if defined(NUWA_DISPOSABLE_DATA)
          DisposableOps ops;
          auto result = stage && seenScratch && dataWorkspace &&
                        NuwaData::Disposable::seedMatches(seedHash)
                       ? dataOverlay.open(ops, seedHash, *dataWorkspace, *seenScratch, true, false)
                       : DataOverlay::Open::Failed;
#else
          StoreOps ops;
          auto result = stage && seenScratch && dataWorkspace
                       ? dataOverlay.open(ops, seedHash, *dataWorkspace, *seenScratch, true, discardRequested())
                       : DataOverlay::Open::Failed;
#endif
          if (seenScratch) IOFree(seenScratch, sizeof(DataOverlay::SeenScratch));
          directFailed = result == DataOverlay::Open::Failed;
          native_data_persist_state = directFailed ? 4 :
#if defined(NUWA_DISPOSABLE_DATA)
                                      !dataOverlay.generation() ? 3 :
#else
                                      result == DataOverlay::Open::Empty ? 1 :
#endif
                                      dataOverlay.writable() ? 2 : 6;
          native_data_persist_present = dataOverlay.presentCount();
          native_data_persist_gpt_after = native_ufs_store_gpt_check();
          IOLockUnlock(gate);
          return;
        }
#endif
        uint64_t bb = persist::bitmapBlocks(pages);
        overlayBits = static_cast<uint8_t *>(IOMallocZero(bb * persist::kBlock));
        stage = static_cast<uint8_t *>(IOMallocZero(kStagePages * persist::kBlock));
        StoreOps ops;
        const bool autoReset = why && !strncmp(why, "auto-reset-", 11);
        bool resetting = mode == 2 && (discardRequested() || autoReset);
#if defined(NUWA_V1_NODUR)
        if (resetting) ops.resetHeader = stage;
#endif
        const uint64_t bmT0 = mach_absolute_time();
        persist::Open result = overlayBits && stage ? overlay.open(ops, pages, seedHash, mode == 1, overlayBits, resetting)
                                                          : persist::Open::Failed;
        const uint64_t bmT1 = mach_absolute_time();
        uint64_t bmNs = 0;
        absolutetime_to_nanoseconds(bmT1 - bmT0, &bmNs);
        native_data_bitmap_us = static_cast<uint32_t>(bmNs / 1000ULL);
        if (!resetting && mode == 2 && result == persist::Open::Kept && overlayBits && stage) {
          resetting = true;
#if defined(NUWA_V1_NODUR)
          ops.resetHeader = stage;
#endif
          result = overlay.open(ops, pages, seedHash, false, overlayBits, true);
          why = "auto-reset-0";
        }
#if defined(NUWA_V1_NODUR)
        if (resetting && result == persist::Open::Fresh) {
          if (!ops.finishReset()) {
            nuwa_data_persist_open_why = "ok rst=commitfail";
            result = persist::Open::Failed;
          } else {
            nuwa_data_persist_open_why = nuwa_persist_reset_done_reason(why);
          }
        }
#endif
        if (mode == 2) directFailed = result == persist::Open::Failed;
        native_data_persist_header = static_cast<uint32_t>(overlay.header);
        if (result == persist::Open::Failed) {
          native_data_persist_state = 4;
          overlay.active = false;
        } else if (result == persist::Open::Blank) {
          native_data_persist_state = 1;
        } else if (result == persist::Open::Kept) {
          native_data_persist_state = 7;
          overlay.active = false;
          IOLog("NativeRamBlock: the persistent store holds no Data of this seed (header %d); kept, Data runs from the seed: "
                "use Install and boot to start it over\n", overlay.header);
        } else if (result == persist::Open::Fresh) {
          native_data_persist_state = 3;
          direct = mode == 2;
        } else if (mode == 2) {
          // Resumed read-write: nothing is copied into RAM. The window answers for every page whose bit is set.
          direct = true;
          native_data_persist_state = 2;
        } else {
          struct Loader {
            NativeRamBlock *self;
            bool operator()(uint64_t i, const uint8_t *page) {
              if (i >= self->sparse.bytes / 4096) return false;
              if (!self->sparse.pages[i]) {
                uint8_t *fresh = static_cast<uint8_t *>(IOMallocZero(4096));
                if (!fresh) return false;
                self->sparse.pages[i] = fresh;
                self->sparse.resident += 4096;
              }
              memcpy(self->sparse.pages[i], page, 4096);
              __atomic_fetch_add(&native_data_persist_loaded, 1, __ATOMIC_RELAXED);
              return true;
            }
          } load = { this };
          if (overlay.forEachPresent(ops, load, stage, kStagePages)) {
            native_data_persist_state = mode == 1 ? 6 : 2;
            native_ram_block_resident_bytes = sparse.resident;
          } else {
            // A partly restored disk would be worse than a volatile one, but the pages already copied are consistent
            // overlay content; stop writing back and let the system decide what it can mount.
            native_data_persist_state = 4;
            overlay.active = false;
          }
        }
        if (stage) {
          stagePool[0] = stage;
          stageCount = 1;
          stageFree = 1u;
          if (direct && overlay.active && !overlay.readOnly) {
            for (unsigned k = 1; k < kStagePool; ++k) {
              uint8_t *extra = static_cast<uint8_t *>(IOMallocZero(kStagePages * persist::kBlock));
              if (!extra) break;
              stagePool[stageCount] = extra;
              stageFree |= 1u << stageCount;
              ++stageCount;
            }
          }
        }
        native_data_persist_present = overlay.present;
        native_data_persist_gpt_after = native_ufs_store_gpt_check();
      }
    }
    IOLockUnlock(gate);
  }

  bool available() const { return online && (memory || sparse.pages || isBig) && capacity; }
  bool seedInfo(uint64_t *base,uint64_t *bytes,uint8_t hash[32]) {
    if(!gate || !base || !bytes || !hash)return false;
    IOLockLock(gate);bool ready=available();
    if(ready){*base=(sparse.pages||isBig)?0:reinterpret_cast<uint64_t>(memory);*bytes=capacity*512;memcpy(hash,seedHash,32);}
    IOLockUnlock(gate);return ready;
  }
  bool start(IOService *) override;
  void stop(IOService *) override;
  void free() override;
  IOReturn doEjectMedia() override { return kIOReturnUnsupported; }
  IOReturn doFormatMedia(UInt64) override { return kIOReturnUnsupported; }
  UInt32 doGetFormatCapacities(UInt64 *, UInt32) const override { return 0; }
  char *getVendorString() override { return const_cast<char *>("Native"); }
  char *getProductString() override { return const_cast<char *>("Owned RAM block storage"); }
  char *getRevisionString() override { return const_cast<char *>("1.0"); }
  char *getAdditionalDeviceInfoString() override { return const_cast<char *>("volatile storage; no persistent trust claim"); }
  IOReturn reportBlockSize(UInt64 *value) override { *value = 512; return kIOReturnSuccess; }
  IOReturn reportEjectability(bool *value) override { *value = false; return kIOReturnSuccess; }
  IOReturn reportMaxValidBlock(UInt64 *value) override { *value = capacity - 1; return kIOReturnSuccess; }
  IOReturn reportMediaState(bool *present, bool *changed) override {
    *present = online; if (changed) *changed = false; return kIOReturnSuccess;
  }
  IOReturn reportRemovability(bool *value) override { *value = false; return kIOReturnSuccess; }
  IOReturn reportWriteProtection(bool *value) override { *value = false; return kIOReturnSuccess; }
  IOReturn doSynchronizeCache() override {
    if (!gate) return kIOReturnNotReady;
    IOLockLock(gate);
    IOReturn status;
#if defined(NUWA_DATA_CANDIDATE)
#if defined(NUWA_DISPOSABLE_DATA) && NUWA_DISPOSABLE_FUA_PERMISSIVE
    // Diagnostic experiment only. Every overlay run is committed by writeRun()
    // (data pages, order, log page, order) before its write is acknowledged, so
    // no log is left staged here; native_ufs_store_order() rechecks the existing
    // session after all earlier commands. This is not a media flush and makes
    // no durability claim; a failed commit has already set directFailed.
    if (!online) status = kIOReturnNotReady;
    else if (directFailed) status = kIOReturnIOError;
    else if (!direct) status = kIOReturnUnsupported;
    else if (!native_ufs_store_order()) status = kIOReturnIOError;
    else {
      __atomic_fetch_add(&nuwa_disposable_flushes, 1, __ATOMIC_RELAXED);
      status = kIOReturnSuccess;
    }
#else
    status = !online ? kIOReturnNotReady :
#if defined(NUWA_DISPOSABLE_DATA)
             directFailed ? kIOReturnIOError : kIOReturnUnsupported;
#else
             directFailed ? kIOReturnIOError : kIOReturnSuccess;
#endif
#endif
#else
    // A failed mode-2 attach is an error even without an active direct store.
    // A kept overlay or a disk not using persistence has nothing to flush.
    StoreOps store;
    status = !online ? kIOReturnNotReady :
             (directFailed || (direct && !store.sync())) ? kIOReturnIOError : kIOReturnSuccess;
#endif
    IOLockUnlock(gate);
    return status;
  }
  IOReturn doSynchronize(UInt64, UInt64, IOOptionBits) override { return doSynchronizeCache(); }
#if defined(NUWA_DISPOSABLE_DATA) || defined(NUWA_V1_NODUR)
  IOReturn getWriteCacheState(bool *) override { return kIOReturnUnsupported; }
#else
  IOReturn getWriteCacheState(bool *value) override { *value = false; return kIOReturnSuccess; }
#endif
  IOReturn setWriteCacheState(bool) override { return kIOReturnUnsupported; }
  IOReturn doAsyncReadWrite(IOMemoryDescriptor *, UInt64, UInt64, IOStorageAttributes *, IOStorageCompletion *) override;
};
OSDefineMetaClassAndStructors(NativeRamBlock, IOBlockStorageDevice)

// r26 (nuwa fork): the port now creates and starts one instance itself (see
// native_ram_block_start_service below); the IOResources persona may still fire later, and a
// second disk over the same boot memory would duplicate the seed and make the volume UUID
// ambiguous.  Whoever claims this first owns the disk; the loser reports 14 and releases.
static voidpf nuwaDeltaZalloc(voidpf, uInt items, uInt size) {
  const size_t bytes = size_t(items) * size + 16;
  uint8_t *block = static_cast<uint8_t *>(IOMallocZero(bytes));
  if (!block) return Z_NULL;
  memcpy(block, &bytes, sizeof(bytes));
  return block + 16;
}
static void nuwaDeltaZfree(voidpf, voidpf address) {
  if (!address) return;
  uint8_t *block = static_cast<uint8_t *>(address) - 16;
  size_t bytes = 0;
  memcpy(&bytes, block, sizeof(bytes));
  IOFree(block, bytes);
}
static bool nuwaDeltaInflate(const uint8_t *packed, uint32_t packedSize, uint8_t *out, uint32_t outSize) {
  z_stream s{};
  s.zalloc = nuwaDeltaZalloc;
  s.zfree = nuwaDeltaZfree;
  s.next_in = const_cast<Bytef *>(packed);
  s.avail_in = packedSize;
  s.next_out = out;
  s.avail_out = outSize;
  if (inflateInit(&s) != Z_OK) return false;
  const int rc = inflate(&s, Z_FINISH);
  inflateEnd(&s);
  return rc == Z_STREAM_END && s.total_out == outSize && s.avail_in == 0;
}
static bool nuwaBaseSeedIdentity(const uint8_t *packed, uint64_t bytes, uint64_t logical, uint8_t out[32]) {
  SHA256_CTX ctx;
  SHA256_Init(&ctx);
  if (logical > 0x80000000ULL) {
    uint8_t head[17] = {'S','H','N','G','S','E','E','D','2'};
    for (unsigned i = 0; i < 8; ++i) head[9 + i] = uint8_t(logical >> (8 * i));
    SHA256_Update(&ctx, head, 17);
    nuwa_delta::BaseCursor bc{};
    uint64_t dummy = 0;
    if (!bc.init(packed, bytes, &dummy)) return false;
    while (bc.next()) {
      uint8_t idx[8];
      for (unsigned i = 0; i < 8; ++i) idx[i] = uint8_t(bc.idx >> (8 * i));
      SHA256_Update(&ctx, idx, 8);
      SHA256_Update(&ctx, bc.page, 4096);
    }
  } else {
    nuwa_delta::BaseCursor bc{};
    uint64_t dummy = 0;
    if (!bc.init(packed, bytes, &dummy)) return false;
    static const uint8_t zero[4096] = {};
    uint64_t next = 0;
    while (bc.next()) {
      for (; next < bc.idx; ++next) SHA256_Update(&ctx, zero, 4096);
      SHA256_Update(&ctx, bc.page, 4096);
      ++next;
    }
    for (; next < logical / 4096ULL; ++next) SHA256_Update(&ctx, zero, 4096);
  }
  SHA256_Final(out, &ctx);
  return true;
}

static volatile int s_start_claimed = 0;

bool NativeRamBlock::start(IOService *provider)
{
  if (__atomic_exchange_n(&s_start_claimed, 1, __ATOMIC_ACQ_REL) != 0) {
    nuwa_ram_block_reject = 14;
    IOLog("NativeRamBlock: start reject 14: another instance already owns the disk\n");
    return false;
  }
  nuwa_ram_block_reject = 0;
  if (!IOBlockStorageDevice::start(provider)) {
    nuwa_ram_block_reject = 1;
    IOLog("NativeRamBlock: start reject 1: IOBlockStorageDevice::start\n");
    return false;
  }
  IORegistryEntry *map = IORegistryEntry::fromPath("/chosen/memory-map", gIODTPlane);
  if (!map) {
    nuwa_ram_block_reject = 2; IOLog("NativeRamBlock: start reject 2: no /chosen/memory-map\n");
    return false;
  }
  OSData *packed = OSDynamicCast(OSData, map->getProperty("PackedRAMDisk"));
  OSData *range = OSDynamicCast(OSData, map->getProperty("RAMDisk"));
  if(packed && range){nuwa_ram_block_reject = 3;IOLog("NativeRamBlock: start reject 3: both RAMDisk and PackedRAMDisk\n");map->release();return false;}
  if(packed)range=packed;
  bool packedInput=packed!=nullptr;
  uint64_t physical = 0, bytes = 0;
  if (range && range->getLength() == 16) {
    memcpy(&physical, range->getBytesNoCopy(), 8);
    memcpy(&bytes, static_cast<const uint8_t *>(range->getBytesNoCopy()) + 8, 8);
  }
  map->release();
  // r24 (nuwa fork): the one line that says what the kernel was handed.  pa == 0 && bytes == 0
  // means the loader never filled the placeholder; a range outside gphys is rejected below.
  IOLog("NativeRamBlock: start packed=%d pa=%#llx bytes=%#llx gphys=%#llx+%#llx\n",
      packedInput ? 1 : 0, physical, bytes, (uint64_t)gPhysBase, (uint64_t)gPhysSize);
  // Boot memory belongs to the loader/kernel; never allocate or free it here.
  if (!bytes || bytes > 0x80000000 || (physical & 4095) || (!packedInput && (bytes & 4095)) ||
      physical < gPhysBase || bytes > gPhysSize || physical - gPhysBase > gPhysSize - bytes) {
    nuwa_ram_block_reject = 4;
    IOLog("NativeRamBlock: start reject 4: range pa=%#llx bytes=%#llx gphys=%#llx+%#llx\n",
        physical, bytes, (uint64_t)gPhysBase, (uint64_t)gPhysSize);
    return false;
  }
  memory = reinterpret_cast<uint8_t *>(ml_static_ptovirt(physical));
  if (!memory || !(gate = IOLockAlloc()) || !(poolLock = IOLockAlloc()) ||
      !(rangeLock = IOLockAlloc()) || !(bitLock = IOLockAlloc())) {
    nuwa_ram_block_reject = 5; IOLog("NativeRamBlock: start reject 5: ptovirt/IOLockAlloc\n");
    return false;
  }
  uint64_t logical=bytes;
  bool deltaApplied = false;
  if(packedInput){
    if(!ramPackedLayout(memory,bytes,&logical)){nuwa_ram_block_reject = 6; IOLog("NativeRamBlock: start reject 6: packed layout bytes=%#llx\n",bytes);return false;}
    if(&nuwa_data_deltas_blob && &nuwa_data_deltas_size && nuwa_data_deltas_size > 0 && &native_ufs_store_avail_blocks) {
      nuwa_delta::BundleHeader hdr{};
      nuwa_delta::TierEntry tiers[nuwa_delta::kMaxTiers]{};
      uint8_t baseHash[32]{};
      if (!nuwa_delta::parseBundle(nuwa_data_deltas_blob, nuwa_data_deltas_size, hdr, tiers, nuwa_delta::kMaxTiers) ||
          !nuwaBaseSeedIdentity(memory, bytes, logical, baseHash) ||
          memcmp(baseHash, hdr.baseSeedSha256, 32) != 0) {
        nuwa_ram_block_reject = 17;
        IOLog("NativeRamBlock: start reject 17: delta bundle or base seed mismatch\n");
        return false;
      }
      uint64_t availBlocks = 0, userdataBlocks = 0;
      if (!native_ufs_store_avail_blocks(&availBlocks, &userdataBlocks)) {
        nuwa_ram_block_reject = 16;
        IOLog("NativeRamBlock: start reject 16: native_ufs_store_avail_blocks failed\n");
        return false;
      }
      uint32_t overrideGib = 0;
      (void)PE_parse_boot_argn("nuwa-data-gib", &overrideGib, sizeof(overrideGib));
      const nuwa_delta::TierEntry *tier = nuwa_delta::selectTier(availBlocks, tiers, hdr.tierCount, overrideGib);
      if (!tier) {
        nuwa_ram_block_reject = 16;
        IOLog("NativeRamBlock: start reject 16: no tier fits avail=%llu override=%u\n", availBlocks, overrideGib);
        return false;
      }
      const uint8_t *rawDelta = nuwa_data_deltas_blob + tier->payloadOffset;
      uint32_t rawSize = tier->payloadCompressedSize;
      uint8_t *inflated = nullptr;
      if (tier->flags & nuwa_delta::kFlagZlib) {
        if (!tier->payloadRawSize || tier->payloadRawSize > (16u << 20)) {
          nuwa_ram_block_reject = 17;
          IOLog("NativeRamBlock: start reject 17: bad delta raw size %u\n", tier->payloadRawSize);
          return false;
        }
        inflated = static_cast<uint8_t *>(IOMallocZero(tier->payloadRawSize));
        if (!inflated || !nuwaDeltaInflate(rawDelta, tier->payloadCompressedSize, inflated, tier->payloadRawSize)) {
          if (inflated) IOFree(inflated, tier->payloadRawSize);
          nuwa_ram_block_reject = 17;
          IOLog("NativeRamBlock: start reject 17: delta inflate failed\n");
          return false;
        }
        rawDelta = inflated;
        rawSize = tier->payloadRawSize;
      }
      struct DeltaOps {
        uint64_t *allocIndex(uint64_t n) { return static_cast<uint64_t *>(IOMallocZero(n * sizeof(uint64_t))); }
        uint8_t **allocPagePtrs(uint64_t n) { return static_cast<uint8_t **>(IOMallocZero(n * sizeof(uint8_t *))); }
        uint8_t *allocate() { return static_cast<uint8_t *>(IOMallocZero(4096)); }
        void freePage(uint8_t *p) { IOFree(p, 4096); }
        void freePagePtrs(uint8_t **p, uint64_t n) { IOFree(p, n * sizeof(uint8_t *)); }
        void freeIndex(uint64_t *p, uint64_t n) { IOFree(p, n * sizeof(uint64_t)); }
      } dops;
      const bool merged = nuwa_delta::mergeSeedWithDelta(
          memory, bytes, rawDelta, rawSize, tier->pageCount, tier->logicalBytes, big, dops);
      if (inflated) IOFree(inflated, tier->payloadRawSize);
      if (!merged) {
        nuwa_ram_block_reject = 17;
        IOLog("NativeRamBlock: start reject 17: delta merge failed\n");
        return false;
      }
      isBig = true;
      logical = tier->logicalBytes;
      sparse.bytes = logical;
      SHA256_CTX dctx;
      seedIdentity(big, dctx, [](SHA256_CTX &c){SHA256_Init(&c);},
                   [](SHA256_CTX &c, const void *p, size_t n){SHA256_Update(&c, p, n);},
                   [](SHA256_CTX &c, uint8_t *out){SHA256_Final(out, &c);}, seedHash);
      if (memcmp(seedHash, tier->targetSeedSha256, 32) != 0) {
        nuwa_ram_block_reject = 17;
        IOLog("NativeRamBlock: start reject 17: target seed digest mismatch\n");
        return false;
      }
      native_data_tier_gib = tier->gib;
      deltaApplied = true;
      IOLog("NativeRamBlock: auto-tier gib=%u avail=%llu userdata=%llu logical=%llu nonzero=%llu\n",
            tier->gib, availBlocks, userdataBlocks, logical, big.count);
    }
    if (!deltaApplied) {
    struct ImportOps {uint8_t *allocate(){return static_cast<uint8_t *>(IOMallocZero(4096));}} ops;
    if(logical>0x80000000ULL){
      uint64_t nonzero=0;
      if(!seedCountNonzero(memory,bytes,&nonzero)){nuwa_ram_block_reject = 7; IOLog("NativeRamBlock: start reject 7: seedCountNonzero\n");return false;}
      big.bytes=logical;big.capacity=nonzero;
      big.index=static_cast<uint64_t *>(IOMallocZero((nonzero?nonzero:1)*sizeof(uint64_t)));
      big.page=static_cast<uint8_t **>(IOMallocZero((nonzero?nonzero:1)*sizeof(uint8_t *)));
      if(!big.index||!big.page||!seedImportSparse(big,memory,bytes,ops)){nuwa_ram_block_reject = 8; IOLog("NativeRamBlock: start reject 8: big sparse import\n");return false;}
      isBig=true;sparse.bytes=logical;
    }else{
      sparse.bytes=logical;
      sparse.pages=static_cast<uint8_t **>(IOMallocZero((logical/4096)*sizeof(uint8_t *)));
      if(!ramSparseImport(sparse,memory,bytes,ops)){nuwa_ram_block_reject = 9; IOLog("NativeRamBlock: start reject 9: sparse import\n");return false;}
    }
    }
  }
  capacity = logical / 512;
  SHA256_CTX context;
  SHA256_Init(&context);
  if(deltaApplied){
    memory=nullptr;
  }else if(isBig){
    seedIdentity(big,context,[](SHA256_CTX &c){SHA256_Init(&c);},[](SHA256_CTX &c,const void *p,size_t n){SHA256_Update(&c,p,n);},
                 [](SHA256_CTX &c,uint8_t *out){SHA256_Final(out,&c);},seedHash);
    memory=nullptr;
  }else{
  if(sparse.pages){
    static const uint8_t zero[4096]={};
    for(uint64_t i=0;i<logical/4096;++i)SHA256_Update(&context,sparse.pages[i]?sparse.pages[i]:zero,4096);
    memory=nullptr;
  }else SHA256_Update(&context, memory, bytes);
  SHA256_Final(seedHash, &context);
  }
  memcpy(native_ram_block_seed_sha256,seedHash,32);
  native_ram_block_bytes = logical;
  native_ram_block_sparse=(sparse.pages||isBig)?1:0;
  native_ram_block_resident_bytes=isBig?big.resident:sparse.pages?sparse.resident:logical;
  OSDictionary *characteristics = OSDictionary::withCapacity(1);
  OSString *medium = OSString::withCString(kIOPropertyMediumTypeSolidStateKey);
  if (characteristics && medium && characteristics->setObject(kIOPropertyMediumTypeKey, medium)) {
    setProperty(kIOPropertyDeviceCharacteristicsKey, characteristics);
  }
  OSSafeReleaseNULL(medium);
  OSSafeReleaseNULL(characteristics);
  static const struct { const char *key; uint64_t value; } kLimits[] = {
    {kIOMaximumBlockCountReadKey, kMaxTransferBytes / 512}, {kIOMaximumBlockCountWriteKey, kMaxTransferBytes / 512},
    {kIOMaximumByteCountReadKey, kMaxTransferBytes}, {kIOMaximumByteCountWriteKey, kMaxTransferBytes},
    {kIOMaximumSegmentCountReadKey, kMaxTransferBytes / 4096}, {kIOMaximumSegmentCountWriteKey, kMaxTransferBytes / 4096},
  };
  for (const auto &limit : kLimits) {
    if (OSNumber *number = OSNumber::withNumber(limit.value, 64)) { setProperty(limit.key, number); number->release(); }
  }
  online = true;
  native_ram_block_ready = 1;
  IOLog("NativeRamBlock: ready logical=%llu packed=%d resident=%llu ssd=1 maxXfer=%llu\n",
      logical, packedInput ? 1 : 0, native_ram_block_resident_bytes, kMaxTransferBytes);
  registerService();
  return true;
}

IOReturn NativeRamBlock::doAsyncReadWrite(IOMemoryDescriptor *buffer, UInt64 block, UInt64 count,
    IOStorageAttributes *attributes __attribute__((unused)), IOStorageCompletion *completion)
{
  if (!buffer || !completion || !completion->action || !count || block >= capacity ||
      count > capacity - block || buffer->getLength() < count * 512 ||
      (buffer->getDirection() != kIODirectionIn && buffer->getDirection() != kIODirectionOut)) {
#if defined(NUWA_V1_NODUR)
    if (buffer && buffer->getDirection() == kIODirectionOut)
      nuwaV1WriteFailure(1, kIOReturnBadArgument, false);
#endif
    return kIOReturnBadArgument;
  }
#if defined(NUWA_DISPOSABLE_DATA)
  // IOBlockStorageDriver propagates a dispatch error to the completion chain.
  // Reject before copying, staging DMA, or acknowledging any bytes. The
  // FUA-permissive experiment instead falls through to the ordinary path and
  // counts the request; it does not turn FUA into a durability claim.
  if (attributes && (attributes->options & kIOStorageOptionForceUnitAccess)) {
#if NUWA_DISPOSABLE_FUA_PERMISSIVE
    __atomic_fetch_add(&nuwa_disposable_fua_requests, 1, __ATOMIC_RELAXED);
#else
    return kIOReturnUnsupported;
#endif
  }
#endif
  if (!gate) {
#if defined(NUWA_V1_NODUR)
    if (buffer->getDirection() == kIODirectionOut) nuwaV1WriteFailure(2, kIOReturnNotReady, false);
#endif
    return kIOReturnNotReady;
  }
  const uint64_t bytes = count * 512;
  const uint64_t entered = mach_absolute_time();
  IOLockLock(gate);
  const uint64_t gated = mach_absolute_time();
  if (!online) {
#if defined(NUWA_V1_NODUR)
    if (buffer->getDirection() == kIODirectionOut) nuwaV1WriteFailure(3, kIOReturnNotReady, storeAttached);
#endif
    IOLockUnlock(gate); return kIOReturnNotReady;
  }
#if !defined(NUWA_DATA_CANDIDATE)
  if (direct && stageCount > 0) {
    ++inflight;
    IOLockUnlock(gate);
    uint64_t done = 0, waited = gated - entered;
    const IOReturn result = directReadWrite(buffer, block * 512, bytes, &done, &waited);
    const uint64_t spent = mach_absolute_time() - entered;
    const bool out = buffer->getDirection() == kIODirectionOut;
    __atomic_fetch_add(out ? &native_data_io_writes : &native_data_io_reads, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(out ? &native_data_io_write_bytes : &native_data_io_read_bytes, bytes, __ATOMIC_RELAXED);
    __atomic_fetch_add(out ? &native_data_io_write_ticks : &native_data_io_read_ticks, spent, __ATOMIC_RELAXED);
    __atomic_fetch_add(out ? &native_ram_block_writes : &native_ram_block_reads, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&native_data_io_gate_ticks, waited, __ATOMIC_RELAXED);
    for (uint64_t seen = __atomic_load_n(&native_data_io_max_ticks, __ATOMIC_RELAXED); spent > seen &&
         !__atomic_compare_exchange_n(&native_data_io_max_ticks, &seen, spent, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED);) {}
    if (result) __atomic_fetch_add(&native_ram_block_failures, 1, __ATOMIC_RELAXED);
    IOLockLock(gate);
    if (!--inflight && !online) IOLockWakeup(gate, &inflight, false);
    IOLockUnlock(gate);
    completion->action(completion->target, completion->parameter, result, done);
    return kIOReturnSuccess;
  }
#endif
#if defined(NUWA_V1_NODUR)
  unsigned writeFailureSource = 8; // descriptor short copy unless a more specific failure is seen
#endif
  uint64_t actual;bool noMemory=false;
  if(isBig && !direct) {
    // Before the store is attached (APFS probes the disk for its volume UUID long before the kernel asks for the Data volume, which is what
    // attaches the store) a disk this size is read from its seed alone; it has no volatile mode, so writes wait.
    if(buffer->getDirection()==kIODirectionIn) {
      struct SeedReadOps {
        IOMemoryDescriptor *buffer;
        uint64_t copy(uint64_t at,const void *p,uint64_t n){return buffer->writeBytes(at,p,n);}
      } rops={buffer};
      static const uint8_t zero[4096]={};
      uint64_t done=0,offset=block*512;
      while(done<bytes) {
        uint64_t at=offset+done,index=at/4096,skip=at&4095,n=4096-skip;
        if(n>bytes-done)n=bytes-done;
        const uint8_t *page=big.find(index);
        uint64_t got=rops.copy(done,(page?page:zero)+skip,n);
        done+=got;if(got!=n)break;
      }
      __atomic_fetch_add(&native_ram_block_reads,1,__ATOMIC_RELAXED);
      IOReturn early=done==bytes?kIOReturnSuccess:kIOReturnIOError;
      if(early)__atomic_fetch_add(&native_ram_block_failures,1,__ATOMIC_RELAXED);
      IOLockUnlock(gate);
      completion->action(completion->target,completion->parameter,early,done);
      return kIOReturnSuccess;
    }
#if defined(NUWA_V1_NODUR)
    nuwaV1WriteFailure(4, kIOReturnNotReady, storeAttached);
#endif
    IOLockUnlock(gate);return kIOReturnNotReady;
  }
  if(sparse.pages||isBig){
    struct Operations {
      IOMemoryDescriptor *buffer;
      uint8_t *allocate(){return static_cast<uint8_t *>(IOMallocZero(4096));}
      uint64_t read(uint64_t at,void *p,uint64_t n){return buffer->readBytes(at,p,n);}
      uint64_t copy(uint64_t at,const void *p,uint64_t n){return buffer->writeBytes(at,p,n);}
    } ops={buffer};
    bool write=buffer->getDirection()==kIODirectionOut;
    if(direct){
      struct BufferOps {
        IOMemoryDescriptor *buffer;
        uint64_t read(uint64_t at,void *p,uint64_t n){return buffer->readBytes(at,p,n);}
        uint64_t copy(uint64_t at,const void *p,uint64_t n){return buffer->writeBytes(at,p,n);}
      } bops={buffer};
      #if defined(NUWA_DATA_CANDIDATE)
      actual = candidateIO(write, block * 512, bytes, bops);
      #else
      StoreOps store;bool storeError=false;
#if defined(NUWA_V1_NODUR)
      if (write && directFailed) writeFailureSource = 5;
      else if (write && (!overlay.active || overlay.readOnly)) writeFailureSource = 4;
#endif
      if(write && directFailed)actual=0;
      else actual=isBig?directDiskIO(big,overlay,store,stage,kStagePages,write,block*512,bytes,bops,&storeError)
                        :directDiskIO(sparse,overlay,store,stage,kStagePages,write,block*512,bytes,bops,&storeError);
      if(storeError){
#if defined(NUWA_V1_NODUR)
        if (write) writeFailureSource = store.failedOp == 1 ? 6 : store.failedOp == 2 ? 7 : 9;
#endif
        if(write)directFailed=true;
        native_data_persist_state=5;__atomic_fetch_add(&native_data_persist_errors,1,__ATOMIC_RELAXED);
      }
      if(write && actual){__atomic_fetch_add(&native_data_persist_writes,(actual+4095)/4096,__ATOMIC_RELAXED);__atomic_fetch_add(&native_data_persist_syncs,1,__ATOMIC_RELAXED);native_data_persist_present=overlay.present;}
      #endif
    } else {
    actual=ramSparseIO(sparse,write,block*512,bytes,ops,noMemory);
    }
    if(!direct && write && actual==bytes && overlay.active && !overlay.readOnly){
      StoreOps store;
      uint64_t firstPage=block*512/4096,lastPage=(block*512+bytes-1)/4096;
      for(uint64_t i=firstPage;i<=lastPage && overlay.active;){
        uint32_t n=0;
        while(n<kStagePages && i+n<=lastPage && sparse.pages[i+n]){memcpy(stage+(uint64_t)n*persist::kBlock,sparse.pages[i+n],persist::kBlock);++n;}
        if(!n || !overlay.writeRun(store,i,n,stage)){persistFailed();break;}
        __atomic_fetch_add(&native_data_persist_writes,n,__ATOMIC_RELAXED);
        __atomic_fetch_add(&native_data_persist_syncs,1,__ATOMIC_RELAXED);   // one run = one durable commit
        native_data_persist_present=overlay.present;
        i+=n;
      }
    }
    if(write)__atomic_fetch_add(&native_ram_block_writes,1,__ATOMIC_RELAXED);
    else __atomic_fetch_add(&native_ram_block_reads,1,__ATOMIC_RELAXED);
    native_ram_block_resident_bytes=isBig?big.resident:sparse.resident;
  }else if (buffer->getDirection() == kIODirectionIn) {
    actual = buffer->writeBytes(0, memory + block * 512, bytes);
    __atomic_fetch_add(&native_ram_block_reads, 1, __ATOMIC_RELAXED);
  } else {
    actual = buffer->readBytes(0, memory + block * 512, bytes);
    __atomic_fetch_add(&native_ram_block_writes, 1, __ATOMIC_RELAXED);
  }
  IOReturn status = actual == bytes ? kIOReturnSuccess : noMemory ? kIOReturnNoMemory : kIOReturnIOError;
#if defined(NUWA_V1_NODUR)
  if (status && buffer->getDirection() == kIODirectionOut)
    nuwaV1WriteFailure(noMemory ? 10 : writeFailureSource, status, storeAttached);
#endif
  if (status) __atomic_fetch_add(&native_ram_block_failures, 1, __ATOMIC_RELAXED);
  IOLockUnlock(gate);
  completion->action(completion->target, completion->parameter, status, actual);
  return kIOReturnSuccess;
}

IOReturn NativeRamBlock::directReadWrite(IOMemoryDescriptor *buffer, uint64_t offset, uint64_t bytes,
                                         uint64_t *actual, uint64_t *waited)
{
  struct BufferOps {
    IOMemoryDescriptor *buffer;
    uint64_t read(uint64_t at, void *p, uint64_t n) { return buffer->readBytes(at, p, n); }
    uint64_t copy(uint64_t at, const void *p, uint64_t n) { return buffer->writeBytes(at, p, n); }
  } bops = {buffer};
  const bool write = buffer->getDirection() == kIODirectionOut;
  const uint64_t first = offset / 4096, last = (offset + bytes - 1) / 4096;
  *actual = 0;
  if (write && __atomic_load_n(&directFailed, __ATOMIC_ACQUIRE)) {
#if defined(NUWA_V1_NODUR)
    nuwaV1WriteFailure(5, kIOReturnIOError, storeAttached);
#endif
    return kIOReturnIOError;
  }
  if (write && (!overlay.active || overlay.readOnly)) {
#if defined(NUWA_V1_NODUR)
    nuwaV1WriteFailure(4, kIOReturnIOError, storeAttached);
#endif
    return kIOReturnIOError;
  }
  const uint64_t t0 = mach_absolute_time();
  uint8_t *buf = takeStage();
  if (write) takeRange(first, last);
  *waited += mach_absolute_time() - t0;
  StoreOps store;
  BitCommit commit = {this, store};
  bool storeError = false;
  uint8_t *extra[kReadExtra] = {};
  unsigned extraCount = 0;
  if (!write && bytes > (uint64_t) kStagePages * 4096) {
    while (extraCount < kReadExtra && (uint64_t) (extraCount + 1) * kStagePages * 4096 < bytes) {
      uint8_t *more = tryTakeStage();
      if (!more) break;
      extra[extraCount++] = more;
    }
  }
  *actual = isBig ? directDiskIO(big, overlay, store, buf, kStagePages, extra, extraCount, write, offset, bytes, bops, &storeError, commit)
                  : directDiskIO(sparse, overlay, store, buf, kStagePages, extra, extraCount, write, offset, bytes, bops, &storeError, commit);
  for (unsigned k = 0; k < extraCount; ++k) giveStage(extra[k]);
  if (storeError) {
    if (write) __atomic_store_n(&directFailed, true, __ATOMIC_RELEASE);
    native_data_persist_state = 5;
    __atomic_fetch_add(&native_data_persist_errors, 1, __ATOMIC_RELAXED);
  }
  if (write && *actual) {
    __atomic_fetch_add(&native_data_persist_writes, (*actual + 4095) / 4096, __ATOMIC_RELAXED);
    __atomic_fetch_add(&native_data_persist_syncs, 1, __ATOMIC_RELAXED);
    native_data_persist_present = overlay.present;
  }
  if (write) giveRange(first, last);
  giveStage(buf);
  const IOReturn status = *actual == bytes ? kIOReturnSuccess : kIOReturnIOError;
#if defined(NUWA_V1_NODUR)
  if (status && write) {
    const unsigned src = storeError ? (store.failedOp == 1 ? 6 : store.failedOp == 2 ? 7 : 9) : 8;
    nuwaV1WriteFailure(src, status, storeAttached);
  }
#endif
  return status;
}

void NativeRamBlock::stop(IOService *provider)
{
  if (gate) {
    IOLockLock(gate);
    online = false;
    while (inflight) IOLockSleep(gate, &inflight, THREAD_UNINT);
    IOLockUnlock(gate);
  }
  IOBlockStorageDevice::stop(provider);
}

void NativeRamBlock::free()
{
#if defined(NUWA_DATA_CANDIDATE)
  if (dataWorkspace) { IOFree(dataWorkspace, sizeof(DataOverlay::Workspace)); dataWorkspace = nullptr; }
#endif
  if (overlayBits) { IOFree(overlayBits, persist::bitmapBlocks(sparse.bytes / 4096) * persist::kBlock); overlayBits = nullptr; }
  for (unsigned k = 1; k < stageCount; ++k) { IOFree(stagePool[k], kStagePages * persist::kBlock); stagePool[k] = nullptr; }
  stageCount = 0;
  if (stage) { IOFree(stage, kStagePages * persist::kBlock); stage = nullptr; }
  if (isBig || big.page || big.index) {
    if (big.page) {
      for (uint64_t k = 0; k < big.count; ++k) if (big.page[k]) IOFree(big.page[k], 4096);
      IOFree(big.page, (big.capacity ? big.capacity : 1) * sizeof(uint8_t *));
    }
    if (big.index) IOFree(big.index, (big.capacity ? big.capacity : 1) * sizeof(uint64_t));
    big = {}; isBig = false;
  }
  if (gate) { IOLockFree(gate); gate = nullptr; }
  if (poolLock) { IOLockFree(poolLock); poolLock = nullptr; }
  if (rangeLock) { IOLockFree(rangeLock); rangeLock = nullptr; }
  if (bitLock) { IOLockFree(bitLock); bitLock = nullptr; }
  if(sparse.pages){
    for(uint64_t i=0;i<sparse.bytes/4096;++i)if(sparse.pages[i])IOFree(sparse.pages[i],4096);
    IOFree(sparse.pages,(sparse.bytes/4096)*sizeof(uint8_t *));sparse={};
  }
  // Dense boot allocation and packed input remain owned until reboot.
  IOBlockStorageDevice::free();
}

static int selectVolumeSeed(const char *uuid, dev_t *device, char *path, size_t size,
    uint64_t *seedBase,uint64_t *seedBytes,uint8_t seedDigest[32])
{
  native_ram_block_seed_reason = 0;
  if (!uuid || strlen(uuid) != 36 || !device || !path || size < 6) return 0;
  *device = NODEV;
  path[0] = 0;
  if (!native_ram_block_ready) {
    // r24 (nuwa fork): the disk object never came up (see start()'s reject line).
    native_ram_block_seed_reason = 1;
    IOLog("NativeRamBlock: seed: driver not ready\n");
  }
  OSDictionary *matching = IOService::serviceMatching("IOMedia");
  OSDictionary *properties = OSDictionary::withCapacity(1);
  OSString *wanted = OSString::withCString(uuid);
  if (!matching || !properties || !wanted) {
    native_ram_block_seed_reason = 2;
    IOLog("NativeRamBlock: seed: cannot build the IOMedia match\n");
    OSSafeReleaseNULL(wanted); OSSafeReleaseNULL(properties); OSSafeReleaseNULL(matching);
    return 0;
  }
  bool ready = properties->setObject("UUID", wanted) && matching->setObject("IOPropertyMatch", properties);
  wanted->release(); properties->release();
  OSIterator *iterator = ready ? IOService::getMatchingServices(matching) : nullptr;
  matching->release();
  if (!iterator) {
    native_ram_block_seed_reason = 2;
    IOLog("NativeRamBlock: seed: no IOMedia service matched\n");
    return 0;
  }
  bool selected = false;
  unsigned matches = 0;
  dev_t candidate = NODEV;
  char candidatePath[64] = {};
  uint64_t base=0,bytes=0;uint8_t hash[32]={};
  while (OSObject *object = iterator->getNextObject()) {
    IOService *media = OSDynamicCast(IOService, object);
    if (!media) continue;
    if (++matches != 1) { selected = false; break; }
    OSString *identity = OSDynamicCast(OSString, media->getProperty("UUID"));
    OSString *name = OSDynamicCast(OSString, media->getProperty(kIOBSDNameKey));
    OSNumber *mjr = OSDynamicCast(OSNumber, media->getProperty(kIOBSDMajorKey));
    OSNumber *mnr = OSDynamicCast(OSNumber, media->getProperty(kIOBSDMinorKey));
    if (!identity || strcmp(identity->getCStringNoCopy(), uuid) || !name || !mjr || !mnr ||
        !name->getLength() || name->getLength() >= sizeof(candidatePath) - 6 || name->getLength() >= size - 6 ||
        mjr->unsigned64BitValue() > 255 || mnr->unsigned64BitValue() > 0xffffff) {
      if (matches <= 5) {
        IOLog("NativeRamBlock: seed: match %u rejected (identity=%d name=%d maj=%d min=%d)\n",
            matches, identity ? 1 : 0, name ? 1 : 0, mjr ? 1 : 0, mnr ? 1 : 0);
      }
      native_ram_block_seed_reason = 3;
      continue;
    }
    unsigned depth = 0;
    for (IOService *provider = media; provider && depth++ < 64; provider = provider->getProvider()) {
      NativeRamBlock *ram = OSDynamicCast(NativeRamBlock, provider);
      if (!ram) continue;
      ram->attachStore();
      if (!ram->seedInfo(&base,&bytes,hash)) {
        native_ram_block_seed_reason = 5;
        if (matches <= 5) IOLog("NativeRamBlock: seed: match %u has no usable seed\n", matches);
        continue;
      }
      candidate = static_cast<dev_t>(makedev(mjr->unsigned32BitValue(), mnr->unsigned32BitValue()));
      snprintf(candidatePath, sizeof(candidatePath), "/dev/%s", name->getCStringNoCopy());
      selected = true;
      break;
    }
  }
  iterator->release();
  if (!selected || matches != 1) {
    if (!native_ram_block_seed_reason) native_ram_block_seed_reason = matches == 0 ? 2 : 4;
    IOLog("NativeRamBlock: seed: matches=%u selected=%d reason=%u\n",
        matches, selected ? 1 : 0, native_ram_block_seed_reason);
    return 0;
  }
  IOLog("NativeRamBlock: seed: matches=%u selected=%d base=%#llx bytes=%#llx\n",
      matches, selected ? 1 : 0, base, bytes);
  *device = candidate;
  strlcpy(path, candidatePath, size);
  if(seedBase)*seedBase=base;
  if(seedBytes)*seedBytes=bytes;
  if(seedDigest)memcpy(seedDigest,hash,32);
  return 1;
}

extern "C" int native_ram_block_volume_device(const char *uuid,dev_t *device,char *path,size_t size) {
  return selectVolumeSeed(uuid,device,path,size,nullptr,nullptr,nullptr);
}
// The GPU addon the loader placed after the trust caches (/chosen/memory-map/GpuAddon, scripts/make-gpu-addon.py), for the kernel's
// boot-time addon install (kern_exec.c). Boot memory, like the seed: never freed here. Returns 0 without one.
extern "C" int native_ram_block_gpu_addon(const uint8_t **data,uint64_t *bytes) {
  if(!data || !bytes)return 0;
  *data=nullptr;*bytes=0;
  IORegistryEntry *map=IORegistryEntry::fromPath("/chosen/memory-map",gIODTPlane);
  if(!map)return 0;
  OSData *range=OSDynamicCast(OSData,map->getProperty("GpuAddon"));
  uint64_t physical=0,size=0;
  if(range && range->getLength()==16){
    memcpy(&physical,range->getBytesNoCopy(),8);
    memcpy(&size,static_cast<const uint8_t *>(range->getBytesNoCopy())+8,8);
  }
  map->release();
  if(!size || size>(UINT64_C(64)<<20) || (physical&4095) || physical<gPhysBase || size>gPhysSize || physical-gPhysBase>gPhysSize-size)return 0;
  *data=reinterpret_cast<const uint8_t *>(ml_static_ptovirt(physical));
  if(!*data)return 0;
  *bytes=size;
  return 1;
}

// r26 (nuwa fork): create the disk explicitly instead of waiting for the IOResources persona.
// On this port the persona is present in the built-in table (IOClass=NativeRamBlock,
// IOProviderClass=IOResources, IOResourceMatch=IOBSD) and the class is registered at boot, yet
// no instance was ever started (the diagnostic page showed ready=0, start() never entered) -
// the platform's asynchronous IOResources matching never reaches this class.  Doing what
// IOService::startCandidate() would do (alloc, init with no personality, attach to
// IOResources, start) removes that dependency; the resource gating startCandidate applies is
// skipped for gIOResources anyway, so nothing is bypassed that would have gated the disk.
// Returns 1 when the disk is started (start() sets native_ram_block_ready and registers the
// service, so IOStorageFamily can publish the media).  Failure codes go to
// nuwa_ram_block_reject: 10 alloc/init, 11 attach, 12 start() refused (its own code 1..9/14 is
// kept when it set one), 13 no IOResources.
// r28 (nuwa fork): the class registration has to happen between OSMetaClass::preModLoad() and
// OSMetaClass::postModLoad().  OSMetaClass::OSMetaClass() only stores the raw class-name
// string ("className = (const OSSymbol *)inClassName", OSMetaClass.cpp) and queues the
// metaclass; postModLoad() is what converts the name to a registered OSSymbol and records the
// class under the kext.  Calling __GLOBAL__sub_I_NativeRamBlock.cpp bare left className a
// plain char*, so OSMetaClass::getClassName() dereferenced the string as an object - the
// r26/r27 "Kernel data abort" (far inside the "NativeRamBlock" literal).  "__kernel__" is
// kOSKextKernelIdentifier (libkern/libkern/OSKextLib.h), the identifier the kernel's own
// OSRuntimeInitializeCPP() uses; OSKext::initialize() registers that kext object in
// sKextsByID, so postModLoad() can record the class under it.
extern "C" void nuwa_ram_block_ctor(void) __asm__("__GLOBAL__sub_I_NativeRamBlock.cpp");

extern "C" int native_ram_block_register_class(void)
{
  void *handle = OSMetaClass::preModLoad("__kernel__");
  OSReturn result;

  if (!handle) {
    IOLog("NativeRamBlock: register: preModLoad failed\n");
    return 0;
  }
  nuwa_ram_block_ctor();
  result = OSMetaClass::postModLoad(handle);
  IOLog("NativeRamBlock: register: postModLoad=%d\n", (int)result);
  return result == kOSReturnSuccess ? 1 : 0;
}

extern "C" int native_ram_block_start_service(void)
{
  IOService *resources = IOService::getResourceService();
  NativeRamBlock *ram;

  if (!resources) {
    nuwa_ram_block_reject = 13;
    IOLog("NativeRamBlock: create reject 13: no IOResources service\n");
    return 0;
  }
  ram = new NativeRamBlock;
  if (!ram || !ram->init(NULL)) {
    nuwa_ram_block_reject = 10;
    IOLog("NativeRamBlock: create reject 10: instance init failed\n");
    if (ram) ram->release();
    return 0;
  }
  if (!ram->attach(resources)) {
    nuwa_ram_block_reject = 11;
    IOLog("NativeRamBlock: create reject 11: attach(IOResources) failed\n");
    ram->release();
    return 0;
  }
  if (!ram->start(resources)) {
    if (!nuwa_ram_block_reject) nuwa_ram_block_reject = 12;
    IOLog("NativeRamBlock: create reject 12: start(IOResources) returned false (code %d)\n",
        nuwa_ram_block_reject);
    ram->detach(resources);
    ram->release();
    return 0;
  }
  // attach() keeps the provider's reference, as in IOService::probeCandidates(); the creator
  // drops its own reference here and the instance stays published under IOResources.
  ram->release();
  IOLog("NativeRamBlock: create ok: attached to IOResources and started\n");
  return 1;
}

extern "C" int native_ram_block_volume_seed(const char *uuid,dev_t *device,char *path,size_t size,
    uint64_t *base,uint64_t *bytes,uint8_t digest[32]) {
  if(!base || !bytes || !digest)return 0;
  *base=0;*bytes=0;memset(digest,0,32);
  return selectVolumeSeed(uuid,device,path,size,base,bytes,digest);
}
