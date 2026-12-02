// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include "DualBankLogOverlay.h"

namespace NuwaData::Disposable {
using Overlay = DualBankLogOverlay<512, true>;
constexpr uint64_t RootBytes = 8446279680ULL;
constexpr uint64_t Reserve = 262144;
// Logical SHNGSEED2 identity, not the FAT file SHA-256 or raw-image SHA-256.
constexpr uint8_t Seed[32] = {
  0xf4, 0x27, 0x81, 0xb4, 0xfc, 0x98, 0x71, 0xdd, 0x35, 0x85, 0x40, 0x90, 0x76, 0x1b, 0x4f, 0x0f,
  0x67, 0xa4, 0xf8, 0x62, 0xf9, 0x7b, 0x4f, 0x26, 0x68, 0x36, 0xf7, 0xe7, 0x4c, 0xeb, 0x8c, 0xd4,
};
static_assert(Overlay::Media.first == 57393401 &&
              Overlay::Media.first + Overlay::Media.blocks == 61588475);
inline bool seedMatches(const uint8_t *seed) { return !memcmp(Seed, seed, sizeof Seed); }
}
