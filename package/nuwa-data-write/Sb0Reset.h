// SPDX-License-Identifier: BSD-2-Clause
// Exclusive reset transaction; it does not change overlay open/write/replay.
#pragma once
#include "Sb0Candidate.h"

namespace NuwaData::Sb0Reset {
constexpr Window Target{Sb0::First, Sb0::Pages};
static_assert(Target.first == 57393401 && Target.blocks == 770 &&
              Target.first + Target.blocks == 57394171);

enum class Stage : unsigned { Preflight, Snapshot, Erase, Verify, Sb0, Final, Done, Once };
enum class Result : unsigned { Ok, Failed, Unknown };

struct Report {
  Stage stage = Stage::Preflight;
  Result result = Result::Failed;
  uint64_t lba = Target.first;
  unsigned pages = 0, writes = 0;
  uint8_t digest[32]{};
  bool digestValid = false;
};

// The caller is already inside the existing exclusive boot-entry claim.
class Once {
  bool used_ = false;
public:
  bool begin() {
    if (used_) return false;
    used_ = true;
    return true;
  }
};

// Port is the production retained adapter, or its host mock. Each successful
// write is one fully attributed FUA command, i.e. a one-page protocol barrier.
// Actual media honoring FUA is a hardware assumption, not a host test result.
template<class Port>
Report run(Port &p, Once &once, uint8_t *page, Window request = Target) {
  Report r;
  if (!once.begin()) { r.stage = Stage::Once; return r; }
  if (request.first != Target.first || request.blocks != Target.blocks ||
      !Target.contains(0, Block, request.first, request.blocks)) return r;
  if (!p.preflight(r)) return r;

  r.stage = Stage::Snapshot;
  r.pages = 0;
  p.hashBegin();
  for (unsigned i = 0; i < Target.blocks; ++i) {
    r.lba = Target.first + i;
    if (!p.read(r.lba, page)) { r.result = Result::Unknown; return r; }
    p.hashUpdate(page);
    ++r.pages;
  }
  p.hashFinish(r.digest);
  r.digestValid = true;
  // Evidence must be recorded before the first destructive command.
  if (!p.recordDigest(r.digest)) return r;

  memset(page, 0, Block);
  r.stage = Stage::Erase;
  r.pages = 0;
  for (unsigned i = 0; i < Target.blocks; ++i) {
    r.lba = Target.first + i;
    bool submitted = false;
    const Result status = p.write(r.lba, page, submitted);
    r.writes += unsigned(submitted);
    if (status != Result::Ok) { r.result = status; return r; }
    ++r.pages;
  }

  r.stage = Stage::Verify;
  r.pages = 0;
  for (unsigned i = 0; i < Target.blocks; ++i) {
    r.lba = Target.first + i;
    if (!p.read(r.lba, page)) { r.result = Result::Unknown; return r; }
    if (!zero(page, Block)) return r;
    ++r.pages;
  }

  r.stage = Stage::Sb0;
  r.pages = 0;
  r.lba = Target.first;
  bool submitted = false;
  const Result status = p.write(r.lba, Sb0::Payload, submitted);
  r.writes += unsigned(submitted);
  if (status != Result::Ok) { r.result = status; return r; }
  r.pages = 1;

  r.stage = Stage::Final;
  r.pages = 0;
  for (unsigned i = 0; i < Target.blocks; ++i) {
    r.lba = Target.first + i;
    if (!p.read(r.lba, page)) { r.result = Result::Unknown; return r; }
    if (i ? !zero(page, Block) : memcmp(page, Sb0::Payload, Block) != 0) return r;
    ++r.pages;
  }
  r.stage = Stage::Done;
  r.result = Result::Ok;
  r.lba = Target.first;
  return r;
}
} // namespace NuwaData::Sb0Reset
