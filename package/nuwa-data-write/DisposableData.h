// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include "DualBankLogOverlay.h"

namespace NuwaData::Disposable {
using Overlay = DualBankLogOverlay<512, true>;
constexpr uint64_t RootBytes = 8446279680ULL;
constexpr uint64_t Reserve = 262144;
// Logical SHNGSEED2 identity, not the FAT file SHA-256 or raw-image SHA-256.
constexpr uint8_t Seed[32] = {
  0xc2, 0xc6, 0x47, 0x26, 0x0c, 0x86, 0x4d, 0x12, 0xf4, 0x32, 0x0b, 0x89, 0x39, 0x6f, 0x44, 0xbc,
  0xf4, 0xf3, 0x99, 0xdd, 0xcf, 0xbd, 0xbe, 0xbc, 0x0d, 0x6a, 0x4c, 0xe0, 0xe9, 0xc7, 0x47, 0x1c,
};
static_assert(Overlay::Media.first == 57393401 &&
              Overlay::Media.first + Overlay::Media.blocks == 61588475);
inline bool seedMatches(const uint8_t *seed) { return !memcmp(Seed, seed, sizeof Seed); }
}
