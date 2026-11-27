// SPDX-License-Identifier: BSD-2-Clause
// RESET only. Uses the existing retained queue and its existing host lock.
#include "Sb0Reset.h"
#include "RetainedWrite.inc"

namespace {
namespace Reset = NuwaData::Sb0Reset;

struct Sb0ResetPort {
  NuwaData::GptBuffers &g;
  Sb0Port reader;
  RetainedWritePort writer;
  SHA256_CTX hash;

  bool preflight(Reset::Report &r) {
    using namespace NuwaData;
    const auto cap = nuwaDataIdentity.capacity;
    if (combined_state.blocks != cap || combined_state.block != Block ||
        !placement(nuwaDataIdentity, Disposable::RootBytes, Disposable::Reserve,
                   Disposable::Overlay::Media) ||
        !Disposable::Overlay::Media.contains(0, Block, Reset::Target.first,
                                             Reset::Target.blocks)) return false;
    r.result = Reset::Result::Unknown;
    r.lba = 1;
    if (!reader.read(r.lba, g.ph)) return false;
    r.lba = 2;
    if (!reader.read(r.lba, g.pe)) return false;
    r.lba = cap - 1;
    if (!reader.read(r.lba, g.bh)) return false;
    const auto backup = le64(g.bh + 72);
    r.result = Reset::Result::Failed;
    if (backup <= nuwaDataIdentity.lastUsable || backup >= cap - 1) return false;
    r.lba = backup;
    r.result = Reset::Result::Unknown;
    if (!reader.read(r.lba, g.be)) return false;
    r.result = Reset::Result::Failed;
    if (!gpt(0, Block, nuwaDataIdentity, {1, 2, g.ph, g.pe},
             {cap - 1, backup, g.bh, g.be})) return false;
    r.lba = Reset::Target.first;
    return true;
  }

  bool read(uint64_t lba, uint8_t *page) {
    return Reset::Target.contains(0, NuwaData::Block, lba, 1) && reader.read(lba, page);
  }
  void hashBegin() { SHA256_Init(&hash); }
  void hashUpdate(const uint8_t *page) { SHA256_Update(&hash, page, NuwaData::Block); }
  void hashFinish(uint8_t *digest) { SHA256_Final(digest, &hash); }
  static uint32_t word(const uint8_t *p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  }
  bool recordDigest(const uint8_t *digest) {
    for (unsigned i = 0; i < 2; ++i) {
      const auto *p = digest + i * 16;
      if (!nuwa_ufs_marker(14 + i, word(p), word(p + 4),
                           uint64_t(word(p + 8)) << 32 | word(p + 12), 0)) return false;
    }
    return true;
  }
  Reset::Result write(uint64_t lba, const uint8_t *page, bool &submitted) {
    using NuwaData::Evidence;
    submitted = false;
    if (!Reset::Target.contains(0, NuwaData::Block, lba, 1) ||
        !retainedReadyLocked() || !retainedSlot.submit(true, retainedOwnershipLocked()))
      return Reset::Result::Failed;
    const unsigned before = combined_state.count;
    const auto evidence = writer.writePageLocked(0, Reset::Target, lba, 1, page);
    submitted = combined_state.count != before;
    const bool complete = retainedSlot.complete(evidence);
    if (evidence == Evidence::FullFua && complete) return Reset::Result::Ok;
    retainQuarantineLocked();
    return submitted ? Reset::Result::Unknown : Reset::Result::Failed;
  }
};

__attribute__((noinline, noreturn)) static void sb0ResetStop(const Reset::Report &r) {
  // A failed marker never causes a retry or another media command.
  const unsigned code = unsigned(r.stage) | (unsigned(r.result) << 8);
  (void)nuwa_ufs_marker(13, code, r.pages, r.lba, r.writes);
  printf("NUWA SB0-RESET PHASE=%s LBA=%llx PAGES=%u WRITES=%u RESULT=%s AT=%u\n",
         r.result == Reset::Result::Ok ? "DONE" : "FAIL",
         (unsigned long long)r.lba, r.pages, r.writes,
         r.result == Reset::Result::Ok ? "OK" :
         r.result == Reset::Result::Unknown ? "UNKNOWN" : "FAILED",
         unsigned(r.stage));
  asm volatile("msr daifset, #0xf\n\tdsb sy" ::: "memory");
  for (;;) asm volatile("wfe" ::: "memory");
}

__attribute__((noinline, noreturn)) static void sb0ResetRun() {
  static Reset::Once once;
  Reset::Report r;
  if (!sb0Seed()) sb0ResetStop(r);
  auto *g = static_cast<NuwaData::GptBuffers *>(IOMallocZero(sizeof(NuwaData::GptBuffers)));
  auto *page = static_cast<uint8_t *>(IOMallocZero(NuwaData::Block));
  if (!g || !page) sb0ResetStop(r);
  const char *why = nullptr;
  if (!hostBringUp(&why)) sb0ResetStop(r);
  {
    Sb0HostLock lock;
    Sb0ResetPort port{*g};
    r = Reset::run(port, once, page);
  }
  sb0ResetStop(r);
}
} // namespace
