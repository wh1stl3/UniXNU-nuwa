/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../package/nuwa-usb-debug/NuwaNetLogSysctlCore.h"

struct mock_netlog_env {
	uint32_t tcp_flags;
	uint32_t udp_flags;
	unsigned calls;
	int      fail_on_call; /* 0 = disabled, 1-based call index to inject EIO(5) */
};

static int mock_sysctl_io(void *ctx,
                          const char *oid,
                          uint32_t *old_val,
                          const uint32_t *new_val,
                          uint32_t *out_backing_sym) {
	struct mock_netlog_env *env = (struct mock_netlog_env *)ctx;
	++env->calls;
	uint32_t *slot = NULL;
	if (strcmp(oid, NUWA_OID_TCP_LOG_ENABLE) == 0) {
		slot = &env->tcp_flags;
	} else if (strcmp(oid, NUWA_OID_UDP_LOG_ENABLE) == 0) {
		slot = &env->udp_flags;
	} else {
		return 2; /* ENOENT */
	}
	if (env->fail_on_call != 0 && (int)env->calls == env->fail_on_call) {
		if (out_backing_sym) {
			*out_backing_sym = *slot;
		}
		return 5; /* EIO */
	}
	if (old_val) {
		*old_val = *slot;
	}
	if (new_val) {
		*slot = *new_val;
	}
	if (out_backing_sym) {
		*out_backing_sym = *slot;
	}
	return 0;
}

static void test_allowlists_and_parser(void) {
	assert(nuwa_sysctl_u32_write_allowed("net.inet.tcp.log.enable"));
	assert(nuwa_sysctl_u32_write_allowed("net.inet.udp.log.enable"));
	assert(!nuwa_sysctl_u32_write_allowed("net.inet.tcp.log.privacy"));
	assert(!nuwa_sysctl_u32_write_allowed("kern.securelevel"));
	assert(!nuwa_sysctl_u32_write_allowed(""));
	assert(!nuwa_sysctl_u32_write_allowed(NULL));
	assert(!nuwa_sysctl_u32_write_allowed(".net.inet.tcp.log.enable"));
	assert(!nuwa_sysctl_u32_write_allowed("net.inet.tcp.log.enable."));
	assert(!nuwa_sysctl_u32_write_allowed("net..inet.tcp.log.enable"));
	assert(!nuwa_sysctl_u32_write_allowed("net/inet/tcp"));

	assert(nuwa_sysctl_u32_read_allowed("net.inet.tcp.log.enable"));
	assert(nuwa_sysctl_u32_read_allowed("net.inet.udp.log.rate_limit"));
	assert(nuwa_sysctl_u32_read_allowed("kern.osversion"));
	assert(nuwa_sysctl_u32_read_allowed("hw.ncpu"));
	assert(nuwa_sysctl_u32_read_allowed("vm.pages"));
	assert(!nuwa_sysctl_u32_read_allowed("kern."));
	assert(!nuwa_sysctl_u32_read_allowed("security.mac.amfi.qa_root_certs_allowed"));

	char oid[NUWA_SYSCTL_OID_MAX];
	bool has_w = false;
	uint32_t val = 99u;

	assert(nuwa_sysctl_u32_parse_cmd("  net.inet.tcp.log.enable  ", oid, sizeof(oid), &has_w, &val));
	assert(strcmp(oid, "net.inet.tcp.log.enable") == 0 && !has_w && val == 0u);

	assert(nuwa_sysctl_u32_parse_cmd("net.inet.tcp.log.enable 1", oid, sizeof(oid), &has_w, &val));
	assert(strcmp(oid, "net.inet.tcp.log.enable") == 0 && has_w && val == 1u);

	assert(nuwa_sysctl_u32_parse_cmd("net.inet.udp.log.enable 0xFFFFFFFF", oid, sizeof(oid), &has_w, &val));
	assert(strcmp(oid, "net.inet.udp.log.enable") == 0 && has_w && val == 0xFFFFFFFFu);

	assert(nuwa_sysctl_u32_parse_cmd("net.inet.udp.log.enable 0", oid, sizeof(oid), &has_w, &val));
	assert(has_w && val == 0u);

	/* Reject overflow, negative, trailing tokens, hex without digits, overlong OID. */
	assert(!nuwa_sysctl_u32_parse_cmd("net.inet.tcp.log.enable 4294967296", oid, sizeof(oid), &has_w, &val));
	assert(!nuwa_sysctl_u32_parse_cmd("net.inet.tcp.log.enable -1", oid, sizeof(oid), &has_w, &val));
	assert(!nuwa_sysctl_u32_parse_cmd("net.inet.tcp.log.enable 0x", oid, sizeof(oid), &has_w, &val));
	assert(!nuwa_sysctl_u32_parse_cmd("net.inet.tcp.log.enable 1 trailing", oid, sizeof(oid), &has_w, &val));
	assert(!nuwa_sysctl_u32_parse_cmd("", oid, sizeof(oid), &has_w, &val));

	char long_oid[200];
	memset(long_oid, 'a', sizeof(long_oid) - 1u);
	long_oid[sizeof(long_oid) - 1u] = '\0';
	assert(!nuwa_sysctl_u32_parse_cmd(long_oid, oid, sizeof(oid), &has_w, &val));
}

static void test_closed_loop_pass_and_cleanup_guarantees(void) {
	struct mock_netlog_env env = {0u, 0u, 0u, 0};
	struct nuwa_netlog_sysctl_report rep;

	assert(nuwa_netlog_sysctl_closed_loop(mock_sysctl_io, &env, &rep));
	assert(rep.all_passed && rep.tcp.passed && rep.udp.passed);
	assert(env.calls == 10u);
	assert(env.tcp_flags == 0u && env.udp_flags == 0u);

	char out[320];
	int n = nuwa_netlog_sysctl_format(&rep, out, sizeof(out));
	assert(n > 0 && (size_t)n < sizeof(out));
	assert(strstr(out, "NETLOG_SYSCTL PASS") != NULL);
	assert(strstr(out, "tcp=0->1->1->0->0(sym=0->1->0,rc=0/0/0/0/0)") != NULL);
	assert(strstr(out, "udp=0->1->1->0->0(sym=0->1->0,rc=0/0/0/0/0)") != NULL);

	/* Non-zero XNU default initial flags (e.g. 159849 / 97) -> must PASS and reset to 0! */
	env.tcp_flags = 159849u;
	env.udp_flags = 97u;
	env.calls = 0u;
	env.fail_on_call = 0;
	assert(nuwa_netlog_sysctl_closed_loop(mock_sysctl_io, &env, &rep));
	assert(rep.all_passed && rep.tcp.passed && rep.udp.passed);
	assert(rep.tcp.init_val == 159849u && rep.tcp.write_val == 1u && rep.tcp.zero_val == 0u);
	assert(rep.udp.init_val == 97u && rep.udp.write_val == 1u && rep.udp.zero_val == 0u);
	assert(env.tcp_flags == 0u && env.udp_flags == 0u);

	/* Initial value == 1 -> probe_val must advance to 2, read back 2, and reset to 0! */
	env.tcp_flags = 1u;
	env.udp_flags = 0u;
	env.calls = 0u;
	assert(nuwa_netlog_sysctl_closed_loop(mock_sysctl_io, &env, &rep));
	assert(rep.all_passed && rep.tcp.write_val == 2u && rep.tcp.readback_val == 2u && rep.tcp.zero_val == 0u);
	assert(env.tcp_flags == 0u && env.udp_flags == 0u);

	/* Fault injection 1: Step 3 readback fails AFTER Step 2 wrote 1 -> Step 4 MUST still zero it! */
	env.tcp_flags = 0u;
	env.udp_flags = 0u;
	env.calls = 0u;
	env.fail_on_call = 3; /* TCP Step 3 readback */
	assert(!nuwa_netlog_sysctl_closed_loop(mock_sysctl_io, &env, &rep));
	assert(!rep.all_passed && !rep.tcp.passed && rep.udp.passed);
	assert(rep.tcp.rc_read1 == 5);
	assert(rep.tcp.rc_write0 == 0);
	assert(env.tcp_flags == 0u && env.udp_flags == 0u);
}

/* Regression test for XNU 11417 userland_sysctl() by-value `struct sysctl_req req2 = *req` copy:
 * callbacks must never read beyond sizeof(struct sysctl_req) on the copied `req2` pointer. */
struct mock_xnu_sysctl_req {
	void   *p;
	int     lock;
	uint64_t oldptr;
	size_t   oldlen;
	size_t   oldidx;
	int    (*oldfunc)(struct mock_xnu_sysctl_req *, const void *, size_t);
	uint64_t newptr;
	size_t   newlen;
	size_t   newidx;
	int    (*newfunc)(struct mock_xnu_sysctl_req *, void *, size_t);
};

static void *g_test_k_oldp = NULL;
static const void *g_test_k_newp = NULL;

static int mock_old_kernel_cb(struct mock_xnu_sysctl_req *r, const void *p, size_t l) {
	void *dst = g_test_k_oldp;
	size_t copy_len = 0u;
	if (dst != NULL) {
		copy_len = l;
		if (copy_len > r->oldlen - r->oldidx) copy_len = r->oldlen - r->oldidx;
		if (copy_len > 0u) memcpy((char *)dst + r->oldidx, p, copy_len);
	}
	r->oldidx += l;
	return (dst != NULL && copy_len != l) ? 12 : 0;
}

static int mock_new_kernel_cb(struct mock_xnu_sysctl_req *r, void *p, size_t l) {
	const void *src = g_test_k_newp;
	if (src == NULL) return 0;
	if (r->newlen - r->newidx < l) return 22;
	memcpy(p, (const char *)src + r->newidx, l);
	r->newidx += l;
	return 0;
}

static int simulate_xnu_userland_sysctl_by_value(const struct mock_xnu_sysctl_req *req,
                                                 uint32_t *backing_var) {
	/* Mirror kern_newsysctl.c:2158 `req2 = *req` on an isolated stack frame (ASan redzoned). */
	struct mock_xnu_sysctl_req req2 = *req;
	if (req2.oldptr) {
		int rc = req2.oldfunc(&req2, backing_var, sizeof(*backing_var));
		if (rc != 0) return rc;
	}
	if (req2.newptr) {
		int rc = req2.newfunc(&req2, backing_var, sizeof(*backing_var));
		if (rc != 0) return rc;
	}
	return 0;
}

static void test_userland_sysctl_req2_by_value_copy(void) {
	uint32_t backing = 0u;
	uint32_t old_v = 99u;
	uint32_t new_v = 1u;

	g_test_k_oldp = &old_v;
	g_test_k_newp = &new_v;
	struct mock_xnu_sysctl_req req;
	memset(&req, 0, sizeof(req));
	req.lock = 1;
	req.oldptr = 1ULL;
	req.oldlen = sizeof(uint32_t);
	req.oldfunc = mock_old_kernel_cb;
	req.newptr = 1ULL;
	req.newlen = sizeof(uint32_t);
	req.newfunc = mock_new_kernel_cb;

	assert(simulate_xnu_userland_sysctl_by_value(&req, &backing) == 0);
	g_test_k_oldp = NULL;
	g_test_k_newp = NULL;
	assert(old_v == 0u && backing == 1u);
}

int main(void) {
	test_allowlists_and_parser();
	test_closed_loop_pass_and_cleanup_guarantees();
	test_userland_sysctl_req2_by_value_copy();
	printf("PASS test_nuwa_net_log_sysctl_host\n");
	return 0;
}
