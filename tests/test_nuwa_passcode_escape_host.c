/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "NuwaPasscodeEscapePolicy.h"

int main(void) {
    assert(nuwa_passcode_escape_requested(0, 0) == 0);
    assert(nuwa_passcode_escape_requested(1, 0) == 1);
    assert(nuwa_passcode_escape_requested(0, 1) == 1);
    assert(nuwa_passcode_escape_requested(1, 1) == 1);
    assert(nuwa_passcode_escape_requested(2, 0) == 0);

    assert(NUWA_PASSCODE_ESCAPE_PATH_COUNT == 5u);
    assert(strcmp(nuwa_passcode_escape_path(0u), "/private/var/.unixnu-aks-keybag-v1") == 0);
    assert(strcmp(nuwa_passcode_escape_path(1u), "/private/var/keybags/systembag.kb") == 0);
    assert(strcmp(nuwa_passcode_escape_path(2u), "/private/var/mobile/Library/Preferences/com.nuwa.passcode.plist") == 0);
    assert(strcmp(nuwa_passcode_escape_path(3u), "/private/var/mobile/Library/Preferences/com.nuwa.faceunlock.plist") == 0);
    assert(strcmp(nuwa_passcode_escape_path(4u), "/private/var/mobile/Library/SpringBoard/LockoutStateJournal.plist") == 0);
    assert(nuwa_passcode_escape_path(5u) == NULL);

    /* Never-wipe / capped backoff invariant. */
    assert(nuwa_passcode_backoff_sec(0u) == 0u);
    assert(nuwa_passcode_backoff_sec(4u) == 0u);
    assert(nuwa_passcode_backoff_sec(5u) == 60u);
    assert(nuwa_passcode_backoff_sec(6u) == 300u);
    assert(nuwa_passcode_backoff_sec(7u) == 900u);
    assert(nuwa_passcode_backoff_sec(1000u) == 900u);
    assert(nuwa_passcode_should_wipe(10u) == 0);
    assert(nuwa_passcode_should_wipe(0xffffffffu) == 0);

    /* AKS sls resolution: pw=1 must NEVER be overridden by legacy aks-sls=3 (#21). */
    assert(nuwa_aks_resolve_sls(1, 1, 1, 3u) == 2u); /* locked */
    assert(nuwa_aks_resolve_sls(1, 0, 1, 3u) == 0u); /* unlocked */
    assert(nuwa_aks_resolve_sls(1, 1, 0, 0u) == 2u);
    assert(nuwa_aks_resolve_sls(1, 0, 0, 0u) == 0u);
    assert(nuwa_aks_resolve_sls(0, 0, 1, 3u) == 3u); /* no passcode */
    assert(nuwa_aks_resolve_sls(0, 0, 1, 0u) == 0u); /* explicit override when pw=0 */
    assert(nuwa_aks_resolve_sls(0, 0, 0, 0u) == 3u); /* default no passcode */

    /* AKS verify packed buffer parsing: iOS 18 count=2/1 + legacy single item (#21). */
    const uint8_t *pw = NULL;
    size_t pw_len = 0u;
    /* iOS count=2 with 16-byte ACM handle in item0 and 4-byte extra item1 */
    const uint8_t ios_count2[] = {
        0x02, 0x00, 0x00, 0x00, /* count = 2 */
        0x10, 0x00, 0x00, 0x00, /* item0 len = 16 */
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
        0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10,
        0x04, 0x00, 0x00, 0x00, /* item1 len = 4 */
        0xaa, 0xbb, 0xcc, 0xdd
    };
    assert(nuwa_aks_parse_packed_verify_buf(ios_count2, sizeof(ios_count2), 256u, &pw, &pw_len) == 1);
    assert(pw_len == 16u && pw == ios_count2 + 8u);

    /* iOS count=1 with 6-byte passcode padded to 8 bytes */
    const uint8_t ios_count1[] = {
        0x01, 0x00, 0x00, 0x00,
        0x06, 0x00, 0x00, 0x00,
        '1', '2', '3', '4', '5', '6', 0x00, 0x00
    };
    assert(nuwa_aks_parse_packed_verify_buf(ios_count1, sizeof(ios_count1), 256u, &pw, &pw_len) == 1);
    assert(pw_len == 6u && memcmp(pw, "123456", 6u) == 0);

    /* Legacy {u32 len, bytes} format */
    const uint8_t legacy_pw[] = {
        0x06, 0x00, 0x00, 0x00,
        '6', '5', '4', '3', '2', '1', 0x00, 0x00
    };
    assert(nuwa_aks_parse_packed_verify_buf(legacy_pw, sizeof(legacy_pw), 256u, &pw, &pw_len) == 1);
    assert(pw_len == 6u && memcmp(pw, "654321", 6u) == 0);

    /* Malformed / truncated / oversized rejected */
    const uint8_t bad_trunc[] = { 0x10, 0x00, 0x00, 0x00, 'a', 'b' };
    assert(nuwa_aks_parse_packed_verify_buf(bad_trunc, sizeof(bad_trunc), 256u, &pw, &pw_len) == 0);
    assert(nuwa_aks_parse_packed_verify_buf(ios_count1, sizeof(ios_count1), 4u, &pw, &pw_len) == 0);
    assert(nuwa_aks_parse_packed_verify_buf(NULL, 16u, 256u, &pw, &pw_len) == 0);

    printf("test_nuwa_passcode_escape_host: PASS\n");
    return 0;
}
