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

    assert(NUWA_PASSCODE_ESCAPE_PATH_COUNT == 4u);
    assert(strcmp(nuwa_passcode_escape_path(0u), "/private/var/.unixnu-aks-keybag-v1") == 0);
    assert(strcmp(nuwa_passcode_escape_path(1u), "/private/var/keybags/systembag.kb") == 0);
    assert(strcmp(nuwa_passcode_escape_path(2u), "/private/var/mobile/Library/Preferences/com.nuwa.passcode.plist") == 0);
    assert(strcmp(nuwa_passcode_escape_path(3u), "/private/var/mobile/Library/Preferences/com.nuwa.faceunlock.plist") == 0);
    assert(nuwa_passcode_escape_path(4u) == NULL);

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

    printf("test_nuwa_passcode_escape_host: PASS\n");
    return 0;
}
