// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../package/nuwa-data-write/Gate.h"

static void put32(uint8_t *p, uint32_t v) {
    p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24);
}
static void put64(uint8_t *p, uint64_t v) {
    put32(p, uint32_t(v)); put32(p + 4, uint32_t(v >> 32));
}

static void build_gpt(uint64_t cap, uint64_t ud_first, uint64_t ud_last, unsigned ud_slot,
                      uint8_t (&ph)[NuwaData::Block], uint8_t (&pe)[NuwaData::Block],
                      uint8_t (&bh)[NuwaData::Block], uint8_t (&be)[NuwaData::Block]) {
    memset(ph, 0, sizeof(ph)); memset(pe, 0, sizeof(pe));
    memset(bh, 0, sizeof(bh)); memset(be, 0, sizeof(be));
    // Slot 0: small non-overlapping partition (e.g. persist)
    uint8_t *p0 = pe + 0 * 128;
    p0[0] = 0x11; p0[16] = 0x22;
    put64(p0 + 32, 6); put64(p0 + 40, ud_first - 1);
    // userdata slot
    uint8_t *ud = pe + ud_slot * 128;
    for (int i = 0; i < 16; ++i) { ud[i] = uint8_t(0xA0 + i); ud[16 + i] = uint8_t(0xB0 + i); }
    put64(ud + 32, ud_first); put64(ud + 40, ud_last);
    const uint8_t uname[] = {'u',0,'s',0,'e',0,'r',0,'d',0,'a',0,'t',0,'a',0};
    memcpy(ud + 56, uname, sizeof(uname));
    memcpy(be, pe, sizeof(pe));

    const uint32_t ecrc = NuwaData::crc(pe, NuwaData::Block);
    auto fill_hdr = [&](uint8_t *h, uint64_t myLba, uint64_t altLba, uint64_t entLba) {
        memcpy(h, "EFI PART", 8);
        put32(h + 8, 0x10000);
        put32(h + 12, 92);
        put64(h + 24, myLba);
        put64(h + 32, altLba);
        put64(h + 40, 6);
        put64(h + 48, cap - 6);
        for (int i = 0; i < 16; ++i) h[56 + i] = uint8_t(0xC0 + i);
        put64(h + 72, entLba);
        put32(h + 80, 32);
        put32(h + 84, 128);
        put32(h + 88, ecrc);
        put32(h + 16, NuwaData::crc(h, 92, 16));
    };
    fill_hdr(ph, 1, cap - 1, 2);
    fill_hdr(bh, cap - 1, 1, cap - 2);
}

int main() {
    struct Tier { const char *name; uint64_t cap; uint64_t ud_first; unsigned slot; };
    const Tier tiers[] = {
        {"128G",  30925312ULL, 3110976ULL, 31},
        {"256G",  61850624ULL, 3110976ULL, 31},
        {"512G", 123701248ULL, 3110976ULL, 31},
        {"1T",   247402496ULL, 3110976ULL, 28},
    };
    for (const auto &t : tiers) {
        uint8_t ph[NuwaData::Block], pe[NuwaData::Block], bh[NuwaData::Block], be[NuwaData::Block];
        build_gpt(t.cap, t.ud_first, t.cap - 6, t.slot, ph, pe, bh, be);
        NuwaData::GptIdentity id{};
        assert(NuwaData::discoverIdentity(t.cap, ph, pe, id));
        assert(id.capacity == t.cap);
        assert(id.userdataFirst == t.ud_first);
        assert(id.userdataLast == t.cap - 6);
        assert(NuwaData::gpt(0, NuwaData::Block, id, {1, 2, ph, pe}, {t.cap - 1, t.cap - 2, bh, be}));
        // Window placement check (4 GiB root image + 64 MiB reserve + 512 MiB retained window at tail)
        const uint64_t wBlocks = 131072ULL;
        const NuwaData::Window w{id.userdataLast - wBlocks - 16384ULL + 1, wBlocks};
        assert(NuwaData::placement(id, 4ULL * 1024 * 1024 * 1024, 16384ULL, w));
        // Corrupt backup CRC must fail closed
        bh[56] ^= 1;
        assert(!NuwaData::gpt(0, NuwaData::Block, id, {1, 2, ph, pe}, {t.cap - 1, t.cap - 2, bh, be}));
        printf("  %s: cap=%llu ud=[%llu..%llu] slot=%u PASS\n",
               t.name, (unsigned long long)t.cap, (unsigned long long)id.userdataFirst,
               (unsigned long long)id.userdataLast, t.slot);
    }
    printf("TEST_NUWA_DYNAMIC_ROM PASS (4/4 tiers + fail-closed corruption)\n");
    return 0;
}
