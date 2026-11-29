// SPDX-License-Identifier: BSD-2-Clause-Patent
/* Host VFS fixture for the actual one-shot snapshot implementation. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#define NULLVP NULL
#define VDIR 1
#define VREG 2
#define VFIFO 3
#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
#define VNODE_LOOKUP_NOFOLLOW 1
#define UIO_SYSSPACE 2
#define UIO_READ 0
#define UIO_STACKBUF(name, count) uint64_t name[16]
#define CAST_USER_ADDR_T(p) ((uintptr_t)(p))
#define VATTR_INIT(v) memset((v), 0, sizeof(*(v)))
#define VATTR_WANTED(v, a) ((void)(v))
#define VATTR_IS_SUPPORTED(v, a) ((v)->supported)

typedef void *mount_t;
typedef void *vfs_context_t;
typedef struct mock_vnode *vnode_t;
typedef struct mock_uio *uio_t;
typedef ssize_t user_ssize_t;
struct vnode_attr { unsigned supported, va_uid, va_gid, va_mode; };
#if NUWA_FIXTURE_DIRENT64
struct dirent {
	uint64_t d_ino, d_seekoff;
	uint16_t d_reclen, d_namlen;
	uint8_t d_type;
	char d_name[1024];
};
#else
struct dirent {
	uint32_t d_ino;
	uint16_t d_reclen;
	uint8_t d_type, d_namlen;
	char d_name[256];
};
#endif
#define SET_FIELD(p, field, value) do { \
	__typeof__(((struct dirent *)0)->field) v_ = (value); \
	memcpy((char *)(p) + __builtin_offsetof(struct dirent, field), &v_, sizeof(v_)); \
} while (0)
struct mock_vnode { int type, mount, refs, index; };
struct mock_uio { uintptr_t addr; size_t length, resid; off_t offset; };

static struct mock_vnode nodes[7];
static int missing[34], child_error, component_error, component_bad, component_type;
static int bad_mount, attr_error, leaf_attr_error, attr_unsupported, readdir_error, uio_fail, addiov_error;
static int unknown_error, unknown_type, malformed, lookup_count, child_lookups;
static int gets, puts_count, reads, frees;
static int ucrt_visits, ucrt_finish_calls, ucrt_finish_error, ucrt_finish_truncated;
static unsigned ucrt_finish_budget_used, ucrt_finish_budget_limit;
static struct mock_uio mock_uio;
struct entry { char name[256]; unsigned char type; };
static struct entry entries[160];
static unsigned entry_count;

static vfs_context_t vfs_context_kernel(void);
static mount_t vnode_mount(vnode_t);
static int vnode_vtype(vnode_t);
static int vnode_lookup(const char *, int, vnode_t *, vfs_context_t);
static int vnode_lookupat(const char *, int, vnode_t *, vfs_context_t, vnode_t);
static int vnode_getattr(vnode_t, struct vnode_attr *, vfs_context_t);
static int vnode_put(vnode_t);
static uio_t uio_createwithbuffer(int, off_t, int, int, void *, size_t);
static void uio_reset(uio_t, off_t, int, int);
static int uio_addiov(uio_t, uintptr_t, size_t);
static user_ssize_t uio_resid(uio_t);
static off_t uio_offset(uio_t);
static void uio_free(uio_t);
static int VNOP_READDIR(vnode_t, uio_t, int, int *, int *, vfs_context_t);
static void fixture_ucrt_visit(vnode_t parent, const char *name, size_t length,
    int isdir, vfs_context_t ctx) {
	assert(parent == &nodes[3] && name && strlen(name) == length && ctx == &nodes);
	assert(isdir == 0 || isdir == 1);
	++ucrt_visits;
}
static void fixture_ucrt_finish(vfs_context_t ctx, int error, unsigned truncated,
    unsigned *budget_used, unsigned budget_limit) {
	assert(ctx == &nodes);
	++ucrt_finish_calls;
	ucrt_finish_error = error;
	ucrt_finish_truncated = (int)truncated;
	ucrt_finish_budget_used = *budget_used;
	ucrt_finish_budget_limit = budget_limit;
}

#define NUWA_UCRT_VISIT fixture_ucrt_visit
#define NUWA_UCRT_FINISH fixture_ucrt_finish
#include "../package/nuwa-data/NuwaContainerSnapshot.h"

static vfs_context_t vfs_context_kernel(void) { return &nodes; }
static mount_t vnode_mount(vnode_t vp) { return (mount_t)(uintptr_t)vp->mount; }
static int vnode_vtype(vnode_t vp) { return vp->type; }
static int acquired(vnode_t vp, vnode_t *out) {
	++vp->refs; ++gets; *out = vp; return 0;
}
static int vnode_put(vnode_t vp) {
	assert(vp->refs > 0); --vp->refs; ++puts_count; return 0;
}
static int vnode_lookup(const char *path, int flags, vnode_t *out, vfs_context_t ctx) {
	(void)ctx;
	assert(flags == VNODE_LOOKUP_NOFOLLOW);
	++lookup_count;
	if (strstr(path, "/Library/ucrt")) {
		++child_lookups;
		if (child_error) return child_error;
		return acquired(&nodes[5], out);
	}
	for (unsigned i = 0; i < 34; ++i) {
		char want[256];
		snprintf(want, sizeof(want), "%s%s", NUWA_SG_PREFIX, nuwa_sg_suffix[i]);
		if (!strcmp(path, want)) {
			if (missing[i]) return missing[i];
			return acquired(&nodes[4], out);
		}
	}
	assert(!"unexpected absolute lookup");
	return EINVAL;
}
static int vnode_lookupat(const char *path, int flags, vnode_t *out,
    vfs_context_t ctx, vnode_t parent) {
	(void)ctx;
	assert(flags == VNODE_LOOKUP_NOFOLLOW);
	assert(parent->type == VDIR);
	int index = !strcmp(path, "containers") ? 1 : !strcmp(path, "Shared") ? 2 :
	    !strcmp(path, "SystemGroup") ? 3 : 6;
	if (index <= 3) {
		assert(parent == &nodes[index - 1]);
		if (component_error == index) return EACCES;
		nodes[index].type = component_bad == index ? component_type : VDIR;
		nodes[index].mount = bad_mount == index ? 2 : 1;
	} else {
		assert(parent == &nodes[3]);
		if (unknown_error) return unknown_error;
		nodes[index].type = unknown_type;
		nodes[index].mount = bad_mount == 6 ? 2 : 1;
	}
	return acquired(&nodes[index], out);
}
static int vnode_getattr(vnode_t vp, struct vnode_attr *va, vfs_context_t ctx) {
	(void)ctx;
	if (vp == &nodes[3] && attr_error) return attr_error;
	if (vp == &nodes[4] && leaf_attr_error) return leaf_attr_error;
	va->supported = !(vp == &nodes[3] && attr_unsupported);
	va->va_uid = vp == &nodes[3] ? 0 : 501;
	va->va_gid = vp == &nodes[3] ? 0 : 502;
	va->va_mode = 0755;
	return 0;
}
static uio_t uio_createwithbuffer(int n, off_t offset, int space, int dir,
    void *buf, size_t size) {
	assert(n == 1 && offset == 0 && space == UIO_SYSSPACE && dir == UIO_READ);
	assert(buf && size >= sizeof(mock_uio));
	if (uio_fail) return NULL;
	memset(&mock_uio, 0, sizeof(mock_uio));
	return &mock_uio;
}
static void uio_reset(uio_t u, off_t offset, int space, int dir) {
	assert(space == UIO_SYSSPACE && dir == UIO_READ); u->offset = offset;
}
static int uio_addiov(uio_t u, uintptr_t addr, size_t size) {
	if (addiov_error) return addiov_error;
	u->addr = addr; u->length = u->resid = size; return 0;
}
static user_ssize_t uio_resid(uio_t u) { return (user_ssize_t)u->resid; }
static off_t uio_offset(uio_t u) { return u->offset; }
static void uio_free(uio_t u) { assert(u == &mock_uio); ++frees; }
static int VNOP_READDIR(vnode_t vp, uio_t u, int flags, int *eof,
    int *nentries, vfs_context_t ctx) {
	(void)ctx;
	assert(vp == &nodes[3] && vp->type == VDIR && flags == 0);
	++reads;
	if (readdir_error) return readdir_error;
	if (malformed == 7) { *eof = 0; return 0; } /* non-progress */
	unsigned i = (unsigned)u->offset;
	size_t used = 0;
	while (i < entry_count) {
		const size_t head = __builtin_offsetof(struct dirent, d_name);
		size_t length = strlen(entries[i].name), step = (head + length + 1 + 3) & ~3u;
		if (step > u->length - used) break;
		char *record = (char *)(u->addr + used);
		memset(record, 0, step);
		SET_FIELD(record, d_ino, 1);
		SET_FIELD(record, d_reclen, step);
		SET_FIELD(record, d_namlen, length);
		SET_FIELD(record, d_type, entries[i].type);
		memcpy(record + head, entries[i].name, length + 1);
		used += step; ++i; ++*nentries;
	}
	if (malformed && used) {
		char *record = (char *)u->addr;
		char *name = record + __builtin_offsetof(struct dirent, d_name);
		if (malformed == 1) SET_FIELD(record, d_reclen, 0);
		if (malformed == 2) SET_FIELD(record, d_reclen, used + 4);
		if (malformed == 3) SET_FIELD(record, d_reclen, 3);
		if (malformed == 4) name[strlen(entries[0].name)] = 'x';
		if (malformed == 5) SET_FIELD(record, d_namlen, 255);
		if (malformed == 6) name[0] = '/';
	}
	u->resid -= used;
	u->offset = i;
	*eof = i == entry_count;
	return 0;
}

static void reset_fixture(void) {
	memset(nodes, 0, sizeof(nodes));
	for (int i = 0; i < 7; ++i) {
		nodes[i].mount = 1; nodes[i].type = VDIR; nodes[i].index = i;
	}
	memset(missing, 0, sizeof(missing));
	memset(entries, 0, sizeof(entries));
	memset(nuwa_sg_items, 0, sizeof(nuwa_sg_items));
	memset(&nuwa_sgd, 0, sizeof(nuwa_sgd));
	nuwa_sgt_value = -1; nuwa_sgt_error = 0; nuwa_sg_hits = 0;
	nuwa_container_claim = 0; nuwa_container_ready = 0;
	child_error = component_error = component_bad = component_type = bad_mount = 0;
	attr_error = leaf_attr_error = attr_unsupported = readdir_error = uio_fail = addiov_error = 0;
	unknown_error = malformed = lookup_count = child_lookups = 0;
	gets = puts_count = reads = frees = entry_count = 0;
	ucrt_visits = ucrt_finish_calls = ucrt_finish_error = ucrt_finish_truncated = 0;
	ucrt_finish_budget_used = ucrt_finish_budget_limit = 0;
	unknown_type = VDIR;
}
static void balanced(void) {
	assert(gets == puts_count);
	for (unsigned i = 0; i < 7; ++i) assert(nodes[i].refs == 0);
}
static void entry(const char *name, unsigned char type) {
	assert(entry_count < sizeof(entries) / sizeof(entries[0]));
	snprintf(entries[entry_count].name, sizeof(entries[entry_count].name), "%s", name);
	entries[entry_count++].type = type;
}
static void seed_entries(void) {
	entry(".", DT_DIR); entry("..", DT_DIR);
	for (unsigned i = 0; i < 34; ++i) {
		char name[256];
		snprintf(name, sizeof(name), "%s%s", NUWA_SG_LEAF_PREFIX, nuwa_sg_suffix[i]);
		entry(name, DT_DIR);
	}
}
static void row(unsigned index, const char *want) {
	char result[120];
	assert(nuwa_container_snapshot_row(index, result));
	assert(strlen(result) < sizeof(result));
	if (strcmp(result, want)) {
		fprintf(stderr, "row %u: got [%s], wanted [%s]\n", index, result, want);
		abort();
	}
}
static void capture(void) { nuwa_container_capture(&nodes[0]); balanced(); }

static void test_sgm_sgt(void) {
	reset_fixture(); seed_entries(); capture();
	assert(lookup_count == 35 && child_lookups == 1);
	assert(ucrt_visits == 34 && ucrt_finish_calls == 1 && !ucrt_finish_error);
	assert(ucrt_finish_budget_limit == NUWA_SGD_LIMIT && ucrt_finish_budget_used == 36);
	row(0, "SGM hit=34/34"); row(1, "miss -"); row(2, "SGT ucrt=1");
	row(3, "SGD tot=34 ext=0 u=0:0/0755 ex=-");
	for (unsigned i = 0; i < 34; ++i) {
		assert(!nuwa_sg_items[i].error && !nuwa_sg_items[i].attr_error);
		assert(nuwa_sg_items[i].uid == 501 && nuwa_sg_items[i].gid == 502 &&
		    nuwa_sg_items[i].mode == 0755);
	}
	int before = lookup_count;
	capture(); assert(lookup_count == before && ucrt_visits == 34 &&
	    ucrt_finish_calls == 1); /* cached, never scans again */

	reset_fixture(); missing[10] = ENOENT; missing[12] = EACCES;
	child_error = ENOENT; capture();
	row(0, "SGM hit=32/34"); row(1, "miss a=2 c=13"); row(2, "SGT ucrt=0");
	assert(nuwa_sg_items[10].error == ENOENT && nuwa_sg_items[12].error == EACCES);

	reset_fixture();
	for (unsigned i = 0; i < 34; ++i) missing[i] = ENOENT;
	capture();
	row(0, "SGM hit=0/34"); row(1, "miss 0=2 1=2 2=2 3=2 +30");
	row(2, "SGT ucrt=-"); assert(!child_lookups);

	reset_fixture(); missing[22] = EACCES; capture();
	row(2, "SGT err=13"); assert(!child_lookups);
	reset_fixture(); child_error = EIO; capture(); row(2, "SGT err=5");
	reset_fixture(); leaf_attr_error = EIO; capture();
	row(0, "SGM hit=34/34"); assert(nuwa_sg_items[0].attr_error == EIO);
	reset_fixture(); nodes[4].mount = 2; capture();
	row(0, "SGM hit=0/34"); row(2, "SGT err=18");
	reset_fixture(); nodes[5].mount = 2; capture(); row(2, "SGT err=18");
}

static void test_sgd(void) {
	reset_fixture(); seed_entries(); entry("other-long-name-with-space", DT_REG); capture();
	row(3, "SGD tot=34 ext=1 u=0:0/0755 ex=other-long-n");
	for (int index = 1; index <= 3; ++index) {
		for (int type = VREG; type <= VFIFO; ++type) {
			reset_fixture(); component_bad = index; component_type = type; capture();
			row(3, "SGD err=20"); assert(reads == 0);
		}
	}
	reset_fixture(); nodes[0].type = VFIFO; capture();
	row(3, "SGD err=20"); assert(!reads);
	for (unsigned limit = 127; limit <= 129; ++limit) {
		reset_fixture();
		for (unsigned i = 0; i < limit; ++i) {
			char name[16]; snprintf(name, sizeof(name), "x%03u", i); entry(name, DT_DIR);
		}
		capture();
		row(3, limit == 127 ? "SGD tot=127 ext=127 u=0:0/0755 ex=x000" :
		    limit == 128 ? "SGD tot=128 ext=128 u=0:0/0755 ex=x000" :
		    "SGD tot=128+ ext=128 u=0:0/0755 ex=x000");
		assert(ucrt_finish_calls == 1 && ucrt_finish_truncated == (limit == 129));
		assert(ucrt_finish_budget_limit == NUWA_SGD_LIMIT &&
		    ucrt_finish_budget_used == (limit == 127 ? 127 : 128));
		assert(reads > 0);
	}
	reset_fixture(); entry(".", DT_DIR); entry("..", DT_DIR);
	for (unsigned i = 0; i < 127; ++i) {
		char name[16]; snprintf(name, sizeof(name), "x%03u", i); entry(name, DT_DIR);
	}
	capture(); row(3, "SGD tot=126+ ext=126 u=0:0/0755 ex=x000");
	for (int m = 1; m <= 7; ++m) {
		reset_fixture(); entry("bad", DT_DIR); malformed = m; capture();
		row(3, "SGD err=5");
	}
	reset_fixture(); entry("mystery", DT_UNKNOWN); unknown_type = VDIR; capture();
	row(3, "SGD tot=1 ext=1 u=0:0/0755 ex=mystery");
	reset_fixture(); entry("mystery", DT_UNKNOWN); unknown_error = EACCES; capture();
	row(3, "SGD err=13");
	reset_fixture(); component_error = 2; capture(); row(3, "SGD err=13");
	reset_fixture(); bad_mount = 3; capture(); row(3, "SGD err=18");
	reset_fixture(); attr_error = EACCES; capture(); row(3, "SGD err=13");
	reset_fixture(); attr_unsupported = 1; capture(); assert(nuwa_sgd.error == ENOTSUP);
	reset_fixture(); uio_fail = 1; capture(); row(3, "SGD err=12"); assert(!frees);
	reset_fixture(); addiov_error = EINVAL; capture(); row(3, "SGD err=22"); assert(frees == 1);
	reset_fixture(); readdir_error = EIO; capture(); row(3, "SGD err=5");
	assert(frees == 1 && ucrt_finish_calls == 1 && ucrt_finish_error == EIO);
}

static void test_width(void) {
	char text[120];
	reset_fixture();
	for (unsigned i = 0; i < 34; ++i) missing[i] = INT_MAX;
	capture();
	assert(nuwa_container_snapshot_row(1, text));
	assert(strlen(text) < sizeof(text) && strstr(text, "+30"));
	nuwa_sgd.error = 0; nuwa_sgd.total = 128; nuwa_sgd.extra = 128;
	nuwa_sgd.uid = nuwa_sgd.gid = nuwa_sgd.mode = UINT32_MAX;
	nuwa_sgd.truncated = 1;
	memcpy(nuwa_sgd.example, "abcdefghijkl", 13);
	assert(nuwa_container_snapshot_row(3, text) && strlen(text) < sizeof(text));
}

int main(void) {
	test_sgm_sgt();
	test_sgd();
	test_width();
	puts("SGM/SGT/SGD actual VFS fixture: self-checked");
	return 0;
}
