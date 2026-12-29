/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host C++ ASan+UBSan test for NativeKeyStoreKeybag.h dual-slot encode/decode/integrity (#21). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NATIVE_AKS_HOST_TEST 1
#include "NativeKeyStoreKeybag.h"

static bool fake_random(void *, uint8_t *dst, size_t len) {
    for (size_t i = 0; i < len; ++i) dst[i] = (uint8_t)(0xA5u ^ i);
    return true;
}

static bool fake_device_key(void *, uint8_t keyOut[32]) {
    memset(keyOut, 0x42, 32u);
    return true;
}

static uint64_t fake_now(void *) { return 1700000000ULL; }

static void *fake_alloc(void *, size_t bytes) { return calloc(1u, bytes); }
static void fake_free(void *, void *ptr, size_t) { free(ptr); }

struct DualSlotStore {
    uint8_t slots[2][unixnu::aks_keybag::kSlotSize];
    uint32_t writes[2];
};

static bool fake_write_slot(void *ctx, uint32_t slotIndex,
                            const uint8_t slotData[unixnu::aks_keybag::kSlotSize]) {
    if (slotIndex > 1u) return false;
    DualSlotStore *st = (DualSlotStore *)ctx;
    memcpy(st->slots[slotIndex], slotData, unixnu::aks_keybag::kSlotSize);
    st->writes[slotIndex]++;
    return true;
}

int main(void) {
    using namespace unixnu::aks_keybag;

    DualSlotStore *store = (DualSlotStore *)calloc(1u, sizeof(DualSlotStore));
    assert(store);

    /* Blank slots -> decode fails cleanly */
    SlotImage decoded = {};
    assert(!decoded.decode(store->slots[0]));
    assert(!decoded.decode(store->slots[1]));

    /* Encode slot 0 (gen=1, no passcode) and slot 1 (gen=2, passcode set) */
    SlotImage s0 = {};
    s0.flags = 0u;
    s0.kdfId = kKdfNone;
    s0.generation = 1u;
    s0.encode(store->slots[0]);

    SlotImage s1 = {};
    s1.flags = kSlotFlagHasPasscode;
    s1.kdfId = kKdfArgon2id;
    s1.generation = 2u;
    s1.failedAttempts = 3u;
    s1.encode(store->slots[1]);

    assert(decoded.decode(store->slots[0]));
    assert(decoded.generation == 1u && (decoded.flags & kSlotFlagHasPasscode) == 0u);
    assert(decoded.decode(store->slots[1]));
    assert(decoded.generation == 2u && (decoded.flags & kSlotFlagHasPasscode) != 0u && decoded.failedAttempts == 3u);

    /* SHA-256 tamper detection on slot 1 */
    store->slots[1][kSlotSize / 2u] ^= 0x5Au;
    assert(!decoded.decode(store->slots[1]));
    store->slots[1][kSlotSize / 2u] ^= 0x5Au;
    assert(decoded.decode(store->slots[1]));

    /* Exercise real KeybagEngine initPasswordless -> loadFromSlots -> reset state machine. */
    KeybagCallbacks cb = {};
    cb.ctx = store;
    cb.randomBytes = fake_random;
    cb.deviceKey = fake_device_key;
    cb.nowSeconds = fake_now;
    cb.allocScratch = fake_alloc;
    cb.freeScratch = fake_free;
    cb.writeSlot = fake_write_slot;

    memset(store->slots, 0, sizeof(store->slots));
    KeybagEngine eng;
    assert(eng.initPasswordless(cb) == 0);
    assert(store->writes[0] + store->writes[1] == 1u);

    KeybagEngine eng2;
    assert(eng2.loadFromSlots(store->slots[0], store->slots[1], cb) == 0);
    assert(eng2.reset(cb) == 0);

    /* SyncPolicy classification */
    assert(classifySyncError(0) == SyncPolicy::FullOk);
    assert(classifySyncError(22) == SyncPolicy::FallbackFsync);
    assert(classifySyncError(45) == SyncPolicy::FallbackFsync);
    assert(classifySyncError(5) == SyncPolicy::Error);

    free(store);
    puts("PASS: test_nuwa_aks_keybag_host (SlotImage dual-slot encode/decode/tamper + SyncPolicy)");
    return 0;
}
