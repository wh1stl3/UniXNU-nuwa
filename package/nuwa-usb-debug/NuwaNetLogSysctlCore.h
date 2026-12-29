/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Pure-C11 helper for Wave 1 #46:
 * - Strict OID read/write allowlist for COM5 sysctl-u32
 * - Command parser for "sysctl-u32 <oid> [u32_val]"
 * - 5-step closed-loop read -> write(1) -> readback(1) -> write(0) -> readback(0)
 *   verifier for net.inet.tcp.log.enable and net.inet.udp.log.enable, guaranteeing
 *   unconditional reset-to-0 cleanup on every path.
 */
#ifndef NUWA_NET_LOG_SYSCTL_CORE_H
#define NUWA_NET_LOG_SYSCTL_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifndef KERNEL
#include <stdio.h>
#endif
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_SYSCTL_OID_MAX 128u

#define NUWA_OID_TCP_LOG_ENABLE "net.inet.tcp.log.enable"
#define NUWA_OID_UDP_LOG_ENABLE "net.inet.udp.log.enable"

static inline bool nuwa_sysctl_oid_syntax_valid(const char *oid) {
	if (!oid || oid[0] == '\0' || oid[0] == '.') {
		return false;
	}
	size_t i = 0u;
	bool prev_dot = false;
	while (oid[i] != '\0') {
		if (i + 1u >= NUWA_SYSCTL_OID_MAX) {
			return false;
		}
		const char c = oid[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		                (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
		if (!ok) {
			return false;
		}
		if (c == '.') {
			if (prev_dot) {
				return false;
			}
			prev_dot = true;
		} else {
			prev_dot = false;
		}
		++i;
	}
	return !prev_dot && i > 0u;
}

/* Strict write allowlist (#46): only TCP/UDP connection log enable switches may be mutated. */
static inline bool nuwa_sysctl_u32_write_allowed(const char *oid) {
	if (!nuwa_sysctl_oid_syntax_valid(oid)) {
		return false;
	}
	return strcmp(oid, NUWA_OID_TCP_LOG_ENABLE) == 0 ||
	       strcmp(oid, NUWA_OID_UDP_LOG_ENABLE) == 0;
}

/* Diagnostic read allowlist for COM5 sysctl-u32 <oid>. */
static inline bool nuwa_sysctl_u32_read_allowed(const char *oid) {
	if (!nuwa_sysctl_oid_syntax_valid(oid)) {
		return false;
	}
	if (nuwa_sysctl_u32_write_allowed(oid)) {
		return true;
	}
	static const char *const kPrefixes[] = {
		"net.inet.tcp.log.",
		"net.inet.udp.log.",
		"kern.",
		"hw.",
		"vm.",
	};
	for (size_t i = 0u; i < sizeof(kPrefixes) / sizeof(kPrefixes[0]); ++i) {
		const size_t plen = strlen(kPrefixes[i]);
		if (strncmp(oid, kPrefixes[i], plen) == 0 && oid[plen] != '\0') {
			return true;
		}
	}
	return false;
}

/* Parse "<oid>" or "<oid> <u32>" (decimal or 0x hex). Returns true on valid syntax. */
static inline bool nuwa_sysctl_u32_parse_cmd(const char *args,
                                             char *out_oid,
                                             size_t oid_cap,
                                             bool *out_has_write,
                                             uint32_t *out_write_val) {
	if (!args || !out_oid || oid_cap < 2u || !out_has_write || !out_write_val) {
		return false;
	}
	out_oid[0] = '\0';
	*out_has_write = false;
	*out_write_val = 0u;

	const char *p = args;
	while (*p == ' ' || *p == '\t') {
		++p;
	}
	if (*p == '\0') {
		return false;
	}
	size_t olen = 0u;
	while (p[olen] != '\0' && p[olen] != ' ' && p[olen] != '\t') {
		if (olen + 1u >= oid_cap || olen + 1u >= NUWA_SYSCTL_OID_MAX) {
			return false;
		}
		out_oid[olen] = p[olen];
		++olen;
	}
	out_oid[olen] = '\0';
	if (!nuwa_sysctl_oid_syntax_valid(out_oid)) {
		out_oid[0] = '\0';
		return false;
	}

	p += olen;
	while (*p == ' ' || *p == '\t') {
		++p;
	}
	if (*p == '\0') {
		return true;
	}

	uint64_t acc = 0ULL;
	unsigned base = 10u;
	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16u;
		p += 2;
	}
	bool any_digit = false;
	while (*p != '\0' && *p != ' ' && *p != '\t') {
		unsigned d = 0u;
		if (*p >= '0' && *p <= '9') {
			d = (unsigned)(*p - '0');
		} else if (base == 16u && *p >= 'a' && *p <= 'f') {
			d = 10u + (unsigned)(*p - 'a');
		} else if (base == 16u && *p >= 'A' && *p <= 'F') {
			d = 10u + (unsigned)(*p - 'A');
		} else {
			return false;
		}
		any_digit = true;
		acc = acc * (uint64_t)base + (uint64_t)d;
		if (acc > 0xFFFFFFFFULL) {
			return false;
		}
		++p;
	}
	if (!any_digit) {
		return false;
	}
	while (*p == ' ' || *p == '\t') {
		++p;
	}
	if (*p != '\0') {
		return false;
	}
	*out_has_write = true;
	*out_write_val = (uint32_t)acc;
	return true;
}

struct nuwa_netlog_oid_loop {
	uint32_t init_val;
	uint32_t init_sym;
	uint32_t write_val;
	uint32_t readback_val;
	uint32_t readback_sym;
	uint32_t zero_val;
	uint32_t zero_sym;
	int      rc_read0;
	int      rc_write1;
	int      rc_read1;
	int      rc_write0;
	int      rc_read2;
	bool     passed;
};

struct nuwa_netlog_sysctl_report {
	struct nuwa_netlog_oid_loop tcp;
	struct nuwa_netlog_oid_loop udp;
	bool all_passed;
};

typedef int (*nuwa_netlog_sysctl_io_fn)(void *ctx,
                                        const char *oid,
                                        uint32_t *old_val,
                                        const uint32_t *new_val,
                                        uint32_t *out_backing_sym);

static inline void nuwa_netlog_run_one_oid(nuwa_netlog_sysctl_io_fn io_fn,
                                           void *ctx,
                                           const char *oid,
                                           uint32_t probe_val,
                                           struct nuwa_netlog_oid_loop *out) {
	memset(out, 0, sizeof(*out));
	out->write_val = probe_val;
	if (!io_fn || !nuwa_sysctl_u32_write_allowed(oid) || probe_val == 0u) {
		out->rc_read0 = -22;
		return;
	}

	/* Step 1: read initial value (XNU 11417 defaults may be non-zero, e.g. 159849 / 97). */
	out->rc_read0 = io_fn(ctx, oid, &out->init_val, NULL, &out->init_sym);
	const uint32_t eff_probe = (out->rc_read0 == 0 && out->init_val == probe_val) ? (probe_val + 1u) : probe_val;
	out->write_val = eff_probe;

	/* Step 2 & 3: write distinct non-zero eff_probe and read back only if Step 1 succeeded. */
	if (out->rc_read0 == 0) {
		out->rc_write1 = io_fn(ctx, oid, NULL, &eff_probe, NULL);
		if (out->rc_write1 == 0) {
			out->rc_read1 = io_fn(ctx, oid, &out->readback_val, NULL, &out->readback_sym);
		}
	}

	/* Step 4 & 5: ALWAYS reset back to 0 and verify 0 read-back, even on prior failure. */
	const uint32_t zero = 0u;
	out->rc_write0 = io_fn(ctx, oid, NULL, &zero, NULL);
	out->rc_read2 = io_fn(ctx, oid, &out->zero_val, NULL, &out->zero_sym);

	out->passed = (out->rc_read0 == 0 &&
	               out->rc_write1 == 0 &&
	               out->rc_read1 == 0 &&
	               out->rc_write0 == 0 &&
	               out->rc_read2 == 0 &&
	               out->init_val == out->init_sym &&
	               out->readback_val == eff_probe &&
	               out->readback_sym == eff_probe &&
	               out->zero_val == 0u &&
	               out->zero_sym == 0u);
}

static inline bool nuwa_netlog_sysctl_closed_loop(nuwa_netlog_sysctl_io_fn io_fn,
                                                  void *ctx,
                                                  struct nuwa_netlog_sysctl_report *rep) {
	if (!rep) {
		return false;
	}
	memset(rep, 0, sizeof(*rep));
	nuwa_netlog_run_one_oid(io_fn, ctx, NUWA_OID_TCP_LOG_ENABLE, 1u, &rep->tcp);
	nuwa_netlog_run_one_oid(io_fn, ctx, NUWA_OID_UDP_LOG_ENABLE, 1u, &rep->udp);
	rep->all_passed = rep->tcp.passed && rep->udp.passed;
	return rep->all_passed;
}

static inline int nuwa_netlog_sysctl_format(const struct nuwa_netlog_sysctl_report *rep,
                                            char *buf,
                                            size_t cap) {
	if (!rep || !buf || cap == 0u) {
		return 0;
	}
	const struct nuwa_netlog_oid_loop *t = &rep->tcp;
	const struct nuwa_netlog_oid_loop *u = &rep->udp;
	int n = snprintf(
		buf, cap,
		"NETLOG_SYSCTL %s "
		"tcp=%u->%u->%u->0->%u(sym=%u->%u->%u,rc=%d/%d/%d/%d/%d) "
		"udp=%u->%u->%u->0->%u(sym=%u->%u->%u,rc=%d/%d/%d/%d/%d)\r\n",
		rep->all_passed ? "PASS" : "FAIL",
		t->init_val, t->write_val, t->readback_val, t->zero_val,
		t->init_sym, t->readback_sym, t->zero_sym,
		t->rc_read0, t->rc_write1, t->rc_read1, t->rc_write0, t->rc_read2,
		u->init_val, u->write_val, u->readback_val, u->zero_val,
		u->init_sym, u->readback_sym, u->zero_sym,
		u->rc_read0, u->rc_write1, u->rc_read1, u->rc_write0, u->rc_read2);
	if (n < 0) {
		buf[0] = '\0';
		return 0;
	}
	return ((size_t)n < cap) ? n : (int)(cap - 1u);
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_NET_LOG_SYSCTL_CORE_H */
