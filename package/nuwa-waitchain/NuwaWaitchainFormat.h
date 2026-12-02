/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef NUWA_WAITCHAIN_FORMAT_H
#define NUWA_WAITCHAIN_FORMAT_H

#include <stdint.h>

enum {
	WC_VIEW_OFF, WC_VIEW_PENDING, WC_VIEW_BUSY, WC_VIEW_IDLE,
	WC_VIEW_ACTIVE, WC_VIEW_NONE, WC_VIEW_LOST, WC_VIEW_ERROR,
	WC_MODE_UNKNOWN, WC_MODE_RUN, WC_MODE_RECV, WC_MODE_WAIT,
};

struct wc_edge_view {
	uint32_t pid;
	char name[13];
	uint64_t age_ms;
	unsigned present, age_valid;
};

struct wc_view {
	uint64_t sample_ms, pc, age_ms, drops, heartbeat;
	uint32_t pid;
	unsigned status, mode, pc_valid, age_valid, count_lost, last;
	struct wc_edge_view edge[2];
};

/* The caller supplies snprintf/strlen from the host or the kernel. */
static inline unsigned
wc_format_rows(char rows[][120], unsigned limit, const struct wc_view *v, unsigned cols)
{
	if (!limit || cols < 10) {
		return 0;
	}
	if (cols < 40) {
		snprintf(rows[0], 120, "SBW trunc");
		return 1;
	}
	if (v->status != WC_VIEW_ACTIVE &&
	    !(v->last && (v->status == WC_VIEW_IDLE || v->status == WC_VIEW_LOST))) {
		const char *state = v->status == WC_VIEW_OFF ? "off" :
		    v->status == WC_VIEW_IDLE ? "idle(obs)" :
		    v->status == WC_VIEW_BUSY ? "busy" :
		    v->status == WC_VIEW_NONE ? "none" :
		    v->status == WC_VIEW_ERROR ? "error" :
		    v->status == WC_VIEW_LOST ? "lost" : "pending";
		snprintf(rows[0], 120, "SBW %s sample=%llums", state,
		    (unsigned long long)v->sample_ms);
		return 1;
	}
	const char *state = v->status == WC_VIEW_IDLE ? "idle(obs)" :
	    v->status == WC_VIEW_LOST ? "LOST" :
	    v->mode == WC_MODE_RUN ? "RUN" :
	    v->mode == WC_MODE_RECV ? "RECV" :
	    v->mode == WC_MODE_WAIT ? "WAIT" : "BUSY";
	char pc[17], age[24];
	if (v->pc_valid) {
		snprintf(pc, sizeof(pc), "%llx", (unsigned long long)v->pc);
	} else {
		snprintf(pc, sizeof(pc), "?");
	}
	if (v->age_valid) {
		snprintf(age, sizeof(age), "%llu", (unsigned long long)v->age_ms);
	} else {
		snprintf(age, sizeof(age), "?");
	}
	if (v->last) {
		snprintf(rows[0], 120, "SBW last p%u %s pc=%s age=%sms done",
		    v->pid, state, pc, age);
	} else {
		snprintf(rows[0], 120, "SBW %u %s pc=%s age=%sms", v->pid, state, pc, age);
	}
	unsigned n = 1;
	for (unsigned i = 0; i < 2 && n < limit; ++i) {
		const struct wc_edge_view *e = &v->edge[i];
		if (!e->present) {
			snprintf(rows[n++], 120, "SBW%u -", i + 1);
		} else {
			if (e->age_valid) {
				snprintf(age, sizeof(age), "%llu", (unsigned long long)e->age_ms);
			} else {
				snprintf(age, sizeof(age), "?");
			}
			snprintf(rows[n++], 120, "SBW%u >%u:%.12s age=%sms CAND",
			    i + 1, e->pid, e->name, age);
		}
	}
	if (n < limit) {
		snprintf(rows[n++], 120, "SBW! t=%llums drop=%llu%s hb=%llu",
		    (unsigned long long)v->sample_ms, (unsigned long long)v->drops,
		    v->count_lost ? "+" : "", (unsigned long long)v->heartbeat);
	}
	for (unsigned i = 0; i < n; ++i) {
		if (strlen(rows[i]) > cols) {
			snprintf(rows[0], 120, "SBW trunc");
			return 1;
		}
	}
	return n;
}
#endif
