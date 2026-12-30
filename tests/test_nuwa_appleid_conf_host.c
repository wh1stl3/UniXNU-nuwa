/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "GpuIfpc.h"
#include "NuwaAppleIDCore.h"

/* ---- Fake GMU/GPU register state for GpuIfpc.h tests ---- */
struct FakeGpuState {
    uint32_t gx_status;
    uint32_t ahb_status;
    uint32_t fence_ctrl;
    uint32_t keepalive;
    uint32_t reg_val;
    int gpu_reads;
    int gpu_writes;
    int oob_calls;
};

static int fake_read_gpu(void *cookie, uint32_t reg, uint32_t *val) {
    (void)reg;
    struct FakeGpuState *s = (struct FakeGpuState *)cookie;
    s->gpu_reads++;
    *val = s->reg_val;
    return 0;
}

static int fake_write_gpu(void *cookie, uint32_t reg, uint32_t val) {
    (void)reg;
    struct FakeGpuState *s = (struct FakeGpuState *)cookie;
    s->gpu_writes++;
    s->reg_val = val;
    return 0;
}

static int fake_read_gmu(void *cookie, uint32_t dword, uint32_t *val) {
    struct FakeGpuState *s = (struct FakeGpuState *)cookie;
    if (dword == SHENG_GMU_REG_GX_STATUS) *val = s->gx_status;
    else if (dword == SHENG_GMU_REG_AHB_FENCE_STATUS) *val = s->ahb_status;
    else if (dword == SHENG_GMU_REG_AO_AHB_FENCE_CTRL) *val = s->fence_ctrl;
    else *val = 0u;
    return 0;
}

static int fake_write_gmu(void *cookie, uint32_t dword, uint32_t val) {
    struct FakeGpuState *s = (struct FakeGpuState *)cookie;
    if (dword == SHENG_GMU_REG_KEEPALIVE) s->keepalive = val;
    else if (dword == SHENG_GMU_REG_AHB_FENCE_STATUS_CLR) s->ahb_status &= ~val;
    return 0;
}

static void fake_barrier(void *cookie) { (void)cookie; }
static void fake_delay_us(void *cookie, uint32_t us) { (void)cookie; (void)us; }
static uint32_t fake_irq_disable(void *cookie) { (void)cookie; return 1u; }
static void fake_irq_restore(void *cookie, uint32_t st) { (void)cookie; (void)st; }

static int fake_oob_acquire(void *cookie, int *did_set) {
    struct FakeGpuState *s = (struct FakeGpuState *)cookie;
    s->oob_calls++;
    s->gx_status = 0u;
    s->fence_ctrl = 0u;
    s->ahb_status = 0u;
    *did_set = 1;
    return 0;
}

static void fake_oob_release(void *cookie, int did_set) {
    (void)cookie;
    (void)did_set;
}

static void test_nac_conf_and_ipv4(void) {
    assert(nuwa_nac_is_allowed_ipv4("127.0.0.1"));
    assert(nuwa_nac_is_allowed_ipv4("10.0.0.5"));
    assert(nuwa_nac_is_allowed_ipv4("172.16.1.2"));
    assert(nuwa_nac_is_allowed_ipv4("192.168.1.13"));
    assert(!nuwa_nac_is_allowed_ipv4("8.8.8.8"));
    assert(!nuwa_nac_is_allowed_ipv4("172.32.0.1"));
    assert(!nuwa_nac_is_allowed_ipv4("192.169.1.1"));
    assert(!nuwa_nac_is_allowed_ipv4("256.0.0.1"));
    assert(!nuwa_nac_is_allowed_ipv4("127.0.0.1.5"));

    assert(nuwa_nac_mode_allowed(0644u));
    assert(nuwa_nac_mode_allowed(0600u));
    assert(!nuwa_nac_mode_allowed(0664u));
    assert(!nuwa_nac_mode_allowed(0666u));
    assert(!nuwa_nac_mode_allowed(0646u));

    struct NuwaNacConf conf;
    assert(nuwa_nac_parse_conf(
        "# managed-by: redwood_nacd\n"
        "enabled=1\n"
        "endpoint=127.0.0.1:19836\n"
        "nonce=abcdef0123456789\n",
        &conf));
    assert(conf.enabled);
    assert(strcmp(conf.ip, "127.0.0.1") == 0);
    assert(conf.port == 19836u);
    assert(strcmp(conf.nonce, "abcdef0123456789") == 0);

    /* Reject public IP, short nonce, and disabled flag. */
    assert(!nuwa_nac_parse_conf("endpoint=1.2.3.4:19836\nnonce=abcdef0123456789\n", &conf));
    assert(!nuwa_nac_parse_conf("endpoint=127.0.0.1:19836\nnonce=short\n", &conf));
    assert(!nuwa_nac_parse_conf("enabled=0\nendpoint=127.0.0.1:19836\nnonce=abcdef0123456789\n", &conf));
}

static void test_host_and_proc_isolation(void) {
    assert(nuwa_host_is_icloud("icloud.com"));
    assert(nuwa_host_is_icloud("setup.icloud.com"));
    assert(nuwa_host_is_icloud("p158-quota.icloud.com"));
    assert(nuwa_host_is_icloud("gateway.icloud.com"));
    assert(!nuwa_host_is_icloud("itunes.apple.com"));
    assert(!nuwa_host_is_icloud("mzstatic.com"));
    assert(!nuwa_host_is_icloud("evilicloud.com"));
    assert(!nuwa_host_is_icloud("icloud.com.evil.com"));

    assert(nuwa_host_is_icloud_content("cvws.icloud-content.com"));
    assert(!nuwa_host_is_icloud_content("evilicloud-content.com"));

    assert(nuwa_header_should_strip_on_gsa("X-Apple-BAA-Cert"));
    assert(nuwa_header_should_strip_on_gsa("x-apple-baa-sig"));
    assert(nuwa_header_should_strip_on_gsa("X-Apple-I-Device-Type"));
    assert(nuwa_header_should_strip_on_gsa("X-MMe-Nas-E"));
    assert(nuwa_header_should_strip_on_gsa("X-Apple-I-SRL-NO"));
    assert(nuwa_header_should_strip_on_gsa("X-Apple-I-MLB"));
    assert(nuwa_header_should_strip_on_gsa("X-Apple-I-ROM"));
    assert(!nuwa_header_should_strip_on_gsa("X-Apple-I-MD"));
    assert(!nuwa_header_should_strip_on_gsa("X-Apple-I-MD-M"));
    assert(!nuwa_header_should_strip_on_gsa("X-MMe-Client-Info"));
    assert(!nuwa_header_should_strip_on_gsa(""));
    assert(!nuwa_header_should_strip_on_gsa(NULL));

    assert(nuwa_host_is_gsa("gsa.apple.com", NULL));
    assert(nuwa_host_is_gsa("idmsa.apple.com", NULL));
    assert(nuwa_host_is_gsa("example.com", "https://example.com/grandslam/GsService2"));
    assert(!nuwa_host_is_gsa("buy.itunes.apple.com", "https://buy.itunes.apple.com/buyProduct"));

    assert(nuwa_proc_is_icloud_align_client("akd"));
    assert(nuwa_proc_is_icloud_align_client("accountsd"));
    assert(nuwa_proc_is_icloud_align_client("appleaccountd"));
    assert(nuwa_proc_is_icloud_align_client("ind"));
    assert(nuwa_proc_is_icloud_align_client("familycircled"));
    assert(nuwa_proc_is_icloud_align_client("cloudd"));
    assert(nuwa_proc_is_icloud_align_client("com.apple.sbd"));
    assert(nuwa_proc_is_icloud_align_client("Preferences"));
    /* Hard exclusions */
    assert(!nuwa_proc_is_icloud_align_client("appstored"));
    assert(!nuwa_proc_is_icloud_align_client("itunesstored"));
    assert(!nuwa_proc_is_icloud_align_client("amsaccountsd"));
    assert(!nuwa_proc_is_icloud_align_client("apsd"));
    assert(!nuwa_proc_is_icloud_align_client("AppStore"));
    assert(!nuwa_proc_is_icloud_align_client("SpringBoard"));
}

static void test_diag_paths_and_sanitization(void) {
    char path[256];
    /* UI apps and sandboxed cloudd must never do synchronous diag file I/O */
    assert(!nuwa_diag_path_for_proc("Preferences", path, sizeof(path)));
    assert(!nuwa_diag_path_for_proc("AppStore", path, sizeof(path)));
    assert(!nuwa_diag_path_for_proc("SpringBoard", path, sizeof(path)));
    assert(!nuwa_diag_path_for_proc("cloudd", path, sizeof(path)));

    assert(nuwa_diag_path_for_proc("akd", path, sizeof(path)));
    assert(strstr(path, "/com.apple.akd/nuwa_appleid_diag.log") != NULL);
    assert(nuwa_diag_path_for_proc("apsd", path, sizeof(path)));
    assert(strstr(path, "/ApplePushService/nuwa_appleid_diag.log") != NULL);
    assert(nuwa_diag_path_for_proc("ind", path, sizeof(path)));
    assert(strstr(path, "/com.apple.ind/nuwa_appleid_diag.log") != NULL);

    char out[256];
    nuwa_diag_sanitize_line("ok host=setup.icloud.com token=SECRET123 nonce=XYZ password=PW user@host\n",
                            out, sizeof(out));
    assert(strstr(out, "SECRET123") == NULL);
    assert(strstr(out, "XYZ") == NULL);
    assert(strstr(out, "PW") == NULL);
    assert(strstr(out, "token=<redacted>") != NULL);
    assert(strstr(out, "nonce=<redacted>") != NULL);
    assert(strstr(out, "password=<redacted>") != NULL);
    assert(strstr(out, "[@]") != NULL);
    assert(strchr(out, '\n') == NULL);

    assert(nuwa_acd_should_allow_remove_override("com.apple.account.AppleAccount", "com.apple.accounts", 17));
    assert(!nuwa_acd_should_allow_remove_override("com.apple.account.CardDAV", "com.apple.accounts", 17));
    assert(!nuwa_acd_should_allow_remove_override("com.apple.account.AppleAccount", "com.apple.accounts", 6));
}

static void test_ifpc_sticky_ahb_and_keepalive(void) {
    struct FakeGpuState st = {
        .gx_status = 0u,
        .ahb_status = 0x1u, /* sticky drop bit */
        .fence_ctrl = 0u,
        .keepalive = 0u,
        .reg_val = 0x12345678u,
    };
    const struct sheng_gpu_ifpc_ops base = {
        fake_read_gpu, fake_write_gpu, fake_read_gmu, fake_barrier, fake_delay_us
    };
    const struct sheng_gpu_ifpc_guard_ops ops = {
        &base, fake_write_gmu, fake_irq_disable, fake_irq_restore,
        fake_oob_acquire, fake_oob_release
    };
    sheng_gpu_ifpc_keepalive_t ka = {0u};
    uint32_t out = 0u;

    /* Live GX with sticky drop bit must still allow fenced MMIO read without failing. */
    assert(sheng_gpu_ifpc_fenced_mmio(&ops, &st, &ka, 0, 0x200u, 0u, &out) == 0);
    assert(out == 0x12345678u);
    assert(st.keepalive == 0u);
    assert(sheng_gpu_ifpc_keepalive_refcount(&ka) == 0u);

    /* Collapsed GX triggers OOB wake fallback once and succeeds. */
    st.gx_status = SHENG_GMU_GX_OFF_MASK;
    st.oob_calls = 0;
    assert(sheng_gpu_ifpc_fenced_mmio(&ops, &st, &ka, 0, 0x200u, 0u, &out) == 0);
    assert(st.oob_calls == 1);
    assert(out == 0x12345678u);
    assert(sheng_gpu_ifpc_keepalive_refcount(&ka) == 0u);
}

int main(void) {
    test_nac_conf_and_ipv4();
    test_host_and_proc_isolation();
    test_diag_paths_and_sanitization();
    test_ifpc_sticky_ahb_and_keepalive();
    printf("test_nuwa_appleid_conf_host: ALL PASS\n");
    return 0;
}
