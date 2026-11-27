// SPDX-License-Identifier: BSD-2-Clause
// Host-only mock medium; the transaction under test is the production template.
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include <openssl/evp.h>
#include "../package/nuwa-data-write/Sb0Reset.h"
#include "../package/nuwa-data-write/Sb0R2.h"

using namespace NuwaData;
namespace Reset = NuwaData::Sb0Reset;
using Page = std::array<uint8_t, Block>;
static Sb0R2::Workspace workspace;
static Sb0R2::SeenScratch seen;

struct Mock {
  std::vector<Page> media = std::vector<Page>(Reset::Target.blocks);
  std::vector<uint64_t> reads, writes;
  EVP_MD_CTX *hash = EVP_MD_CTX_new();
  std::array<uint8_t, 32> snapshot{};
  bool evidence = false, rejectEvidence = false, badGpt = false;
  unsigned failRead = ~0U, corruptRead = ~0U, shortWrite = ~0U;

  Mock() {
    assert(hash);
    for (unsigned i = 0; i < media.size(); ++i)
      for (unsigned j = 0; j < Block; ++j) media[i][j] = uint8_t(i * 17 + j * 3 + 1);
  }
  ~Mock() { EVP_MD_CTX_free(hash); }
  bool preflight(Reset::Report &) { return !badGpt; }
  bool read(uint64_t lba, uint8_t *out) {
    assert(Reset::Target.contains(0, Block, lba, 1));
    reads.push_back(lba);
    const unsigned index = unsigned(reads.size() - 1);
    if (index == failRead) return false;
    memcpy(out, media[lba - Reset::Target.first].data(), Block);
    if (index == corruptRead) out[37] ^= 0x80;
    return true;
  }
  void hashBegin() { assert(EVP_DigestInit_ex(hash, EVP_sha256(), nullptr) == 1); }
  void hashUpdate(const uint8_t *p) { assert(EVP_DigestUpdate(hash, p, Block) == 1); }
  void hashFinish(uint8_t *out) {
    unsigned n = 0;
    assert(EVP_DigestFinal_ex(hash, out, &n) == 1 && n == 32);
  }
  bool recordDigest(const uint8_t *d) {
    memcpy(snapshot.data(), d, snapshot.size());
    evidence = true;
    return !rejectEvidence;
  }
  Reset::Result write(uint64_t lba, const uint8_t *p, bool &submitted) {
    assert(Reset::Target.contains(0, Block, lba, 1) && evidence);
    submitted = true;
    writes.push_back(lba);
    auto &dst = media[lba - Reset::Target.first];
    if (writes.size() - 1 == shortWrite) {
      memcpy(dst.data(), p, Block / 2);
      return Reset::Result::Unknown;
    }
    memcpy(dst.data(), p, Block);
    return Reset::Result::Ok; // mock models each page's FUA completion
  }
};

static void writesAre(const Mock &d, unsigned zeroCommands, bool sb0) {
  assert(d.writes.size() == zeroCommands + unsigned(sb0));
  for (unsigned i = 0; i < zeroCommands; ++i)
    assert(d.writes[i] == Reset::Target.first + i);
  if (sb0) assert(d.writes.back() == Reset::Target.first);
}

struct R2Reader {
  Mock &disk;
  bool read(uint64_t rel, uint32_t n, void *dst) {
    assert(n == 1 && rel < Reset::Target.blocks);
    memcpy(dst, disk.media[rel].data(), Block);
    return true;
  }
};

static void checkPayloadHash() {
  unsigned n = 0;
  uint8_t digest[32];
  constexpr uint8_t expected[] = {
    0xb2,0x27,0xe8,0x78,0x96,0x1d,0xf9,0xb0,0xd3,0x0c,0xcd,0xd7,0x36,0x63,0x20,0x6e,
    0x39,0x6d,0x3d,0x2a,0x04,0x66,0x14,0x13,0x77,0x43,0x9d,0x11,0xf7,0x4a,0x86,0xf5};
  assert(EVP_Digest(Sb0::Payload, Block, digest, &n, EVP_sha256(), nullptr) == 1);
  assert(n == sizeof expected && !memcmp(digest, expected, n));
}

int main() {
  checkPayloadHash();
  Page buffer{};
  {
    Mock d; Reset::Once once;
    uint8_t before[32]; unsigned n = 0;
    assert(EVP_Digest(d.media.data(), d.media.size() * Block, before, &n, EVP_sha256(), nullptr) == 1);
    auto r = Reset::run(d, once, buffer.data());
    assert(r.result == Reset::Result::Ok && r.stage == Reset::Stage::Done);
    assert(r.pages == 770 && r.writes == 771 && r.digestValid && d.evidence);
    assert(n == 32 && !memcmp(before, r.digest, 32) && !memcmp(before, d.snapshot.data(), 32));
    writesAre(d, 770, true);
    assert(!memcmp(d.media[0].data(), Sb0::Payload, Block));
    for (unsigned i = 1; i < d.media.size(); ++i) assert(zero(d.media[i].data(), Block));
    R2Reader reader{d};
    Sb0R2::Diagnosis diag;
    Sb0R2::parse(reader, Disposable::Seed, Sb0::Payload, workspace, seen, diag);
    assert(diag.anchor == Sb0R2::Anchor::Exact && diag.sb0Valid &&
           diag.fault == Sb0R2::Fault::None && diag.pages == 0);
    const auto reads = d.reads.size(), writes = d.writes.size();
    r = Reset::run(d, once, buffer.data());
    assert(r.stage == Reset::Stage::Once && r.result == Reset::Result::Failed);
    assert(reads == d.reads.size() && writes == d.writes.size());
    puts("PASS normal 771 FUA writes; R2 ANCHOR=EXACT-SB0 HDR=1 FAULT=NONE PAGES=0");
    puts("PASS repeat entry: no read or write");
  }
  {
    Mock d; Reset::Once once;
    d.shortWrite = 37;
    auto r = Reset::run(d, once, buffer.data());
    assert(r.stage == Reset::Stage::Erase && r.result == Reset::Result::Unknown);
    assert(r.lba == Reset::Target.first + 37 && r.pages == 37 && r.writes == 38);
    writesAre(d, 38, false);
    assert(d.reads.size() == 770);
    puts("PASS short write: stops at command 38, no retry");
  }
  {
    Mock d; Reset::Once once;
    d.corruptRead = 770 + 123;
    auto r = Reset::run(d, once, buffer.data());
    assert(r.stage == Reset::Stage::Verify && r.result == Reset::Result::Failed);
    assert(r.lba == Reset::Target.first + 123 && r.pages == 123 && r.writes == 770);
    writesAre(d, 770, false);
    assert(d.reads.size() == 770 + 124);
    puts("PASS zero verification mismatch: no SB0 write");
  }
  {
    Mock d; Reset::Once once;
    d.failRead = 1540 + 11;
    auto r = Reset::run(d, once, buffer.data());
    assert(r.stage == Reset::Stage::Final && r.result == Reset::Result::Unknown);
    assert(r.lba == Reset::Target.first + 11 && r.pages == 11 && r.writes == 771);
    writesAre(d, 770, true);
    assert(d.reads.size() == 1540 + 12);
    puts("PASS read failure after SB0: no further write");
  }
  for (Window w : {Window{Reset::Target.first - 1, 770}, Window{Reset::Target.first, 771},
                   Window{Reset::Target.first + 1, 770}, Window{Reset::Target.first, 0}}) {
    Mock d; Reset::Once once;
    auto r = Reset::run(d, once, buffer.data(), w);
    assert(r.stage == Reset::Stage::Preflight && r.result == Reset::Result::Failed);
    assert(d.reads.empty() && d.writes.empty());
  }
  puts("PASS out-of-window requests: no reads or writes");
  {
    Mock d; Reset::Once once;
    d.failRead = 19;
    auto r = Reset::run(d, once, buffer.data());
    assert(r.stage == Reset::Stage::Snapshot && r.result == Reset::Result::Unknown);
    assert(r.lba == Reset::Target.first + 19 && !r.digestValid);
    writesAre(d, 0, false);
    puts("PASS snapshot read failure: no write");
  }
  {
    Mock d; Reset::Once once;
    d.rejectEvidence = true;
    auto r = Reset::run(d, once, buffer.data());
    assert(r.stage == Reset::Stage::Snapshot && r.result == Reset::Result::Failed && r.digestValid);
    writesAre(d, 0, false);
    puts("PASS snapshot evidence failure: no write");
  }
  {
    Mock d; Reset::Once once;
    d.badGpt = true;
    auto r = Reset::run(d, once, buffer.data());
    assert(r.stage == Reset::Stage::Preflight && r.result == Reset::Result::Failed);
    writesAre(d, 0, false);
    puts("PASS GPT refusal: no window I/O");
  }
  {
    Mock d; Reset::Once once;
    d.corruptRead = 1540;
    auto r = Reset::run(d, once, buffer.data());
    assert(r.stage == Reset::Stage::Final && r.result == Reset::Result::Failed &&
           r.lba == Reset::Target.first && r.writes == 771);
    writesAre(d, 770, true);
    puts("PASS SB0 final mismatch: no further write");
  }
  puts("PASS SB0-RESET host fixture");
}
