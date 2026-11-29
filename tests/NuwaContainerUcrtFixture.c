// SPDX-License-Identifier: BSD-2-Clause-Patent
/* Host fixture for the actual UCRT lookup, read and relative mkdir code. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

#define NULLVP NULL
#define PROC_NULL NULL
#define VDIR 1
#define VREG 2
#define VLNK 3
#define VFIFO 4
#define VNODE_LOOKUP_NOFOLLOW 1
#define UIO_SYSSPACE 2
#define UIO_READ 0
#define CREATE 1
#define OP_MKDIR 2
#define LOCKPARENT 4
#define NOFOLLOW 8
#define USEDVP 16
#define WILLBEDIR 32
#define NAMEI_COMPOUNDMKDIR 64
#define EKEEPLOOKING 200
#define VNODE_UPDATE_NAME 1
#define VNODE_UPDATE_PARENT 2
#define CAST_USER_ADDR_T(p) ((uintptr_t)(p))

typedef struct mock_vnode *vnode_t;
typedef void *vfs_context_t;
typedef void *mount_t;
struct mock_vnode {
	int type, mount, refs, exists;
	unsigned mode, uid, gid;
	const char *v_name;
	vnode_t v_parent;
};
struct vnode_attr {
	uint64_t va_data_size;
	unsigned va_type, va_mode, va_uid, va_gid, supported;
};
struct componentname {
	unsigned cn_flags, cn_namelen, cn_hash;
	const char *cn_nameptr;
};
struct nameidata {
	struct componentname ni_cnd;
	vnode_t ni_dvp, ni_vp;
	unsigned ni_flag;
};
#define VATTR_INIT(va) memset((va), 0, sizeof(*(va)))
#define VATTR_WANTED(va, field) ((void)(va))
#define VATTR_IS_SUPPORTED(va, field) ((va)->supported)
#define VATTR_SET(va, field, value) ((va)->field = (value))
#define NDINIT(nd, op, pop, flags, space, path, ctx) do { \
	assert((op) == CREATE && (pop) == OP_MKDIR && (space) == UIO_SYSSPACE && (ctx)); \
	(nd)->ni_cnd.cn_flags = (flags); \
	(nd)->ni_cnd.cn_nameptr = (const char *)(path); \
	(nd)->ni_cnd.cn_namelen = (unsigned)strlen((const char *)(path)); \
} while (0)

static struct mock_vnode nodes[8];
static unsigned gets, puts_count, reads, creates, names_done, lookup_count, fallback_lookups;
static int lookup_error, metadata_error, getattr_error, size_supported, read_error, short_read;
static int mkdir_error_at, mkdir_attempts, mkdir_race_at, namei_error, authorize_error;
static int unresolved_existing, keep_mode, keep_pending, keep_seen, keep_names_done;
static unsigned last_budget_used;
static vnode_t mkdir_root;
static uint64_t metadata_size;
static char metadata[4096];

static mount_t vnode_mount(vnode_t vp) { return (mount_t)(uintptr_t)vp->mount; }
static int vnode_vtype(vnode_t vp) { return vp->type; }
static void *vfs_context_ucred(vfs_context_t ctx) { assert(ctx == &nodes); return &metadata_size; }
static vnode_t acquire(vnode_t vp) { ++vp->refs; ++gets; return vp; }
static int vnode_put(vnode_t vp) { assert(vp->refs > 0); --vp->refs; ++puts_count; return 0; }
static int vnode_lookupat(const char *, int, vnode_t *, vfs_context_t, vnode_t);
static int vnode_getattr(vnode_t, struct vnode_attr *, vfs_context_t);
static int vn_rdwr(int, vnode_t, char *, int, off_t, int, int, void *, int *, void *);
static int namei(struct nameidata *);
static void nameidone(struct nameidata *);
static int vn_authorize_mkdir(vnode_t, struct componentname *, struct vnode_attr *,
    vfs_context_t, void *);
static int vn_create(vnode_t, vnode_t *, struct nameidata *, struct vnode_attr *,
    unsigned, int, void *, vfs_context_t);
static void vnode_update_identity(vnode_t, vnode_t, const char *, unsigned, unsigned, int);

#include "../package/nuwa-data/NuwaContainerUcrt.h"
#include "NuwaUcrtPlistFixtures.h"

static const char uuid[] = "12345678-1234-ABCD-abcd-0123456789ab";
static const char uuid2[] = "87654321-1234-ABCD-abcd-0123456789ab";
static vnode_t named_all(vnode_t, const char *);

static int vnode_lookupat(const char *name, int flags, vnode_t *out,
    vfs_context_t ctx, vnode_t parent) {
	assert(flags == VNODE_LOOKUP_NOFOLLOW && ctx);
	++lookup_count;
	if (parent == &nodes[0]) {
		assert(nuwa_ucrt_uuid(name, strlen(name)));
		if (lookup_error) return lookup_error;
		assert(!strcmp(name, uuid) || !strcmp(name, uuid2));
		*out = acquire(!strcmp(name, uuid) ? &nodes[1] : &nodes[6]);
		return 0;
	}
	if ((parent == &nodes[1] || parent == &nodes[6]) && !strcmp(name, NUWA_UCRT_METADATA)) {
		if (metadata_error) return metadata_error;
		*out = acquire(parent == &nodes[1] ? &nodes[2] : &nodes[7]);
		return 0;
	}
	++fallback_lookups;
	vnode_t target = named_all(parent, name);
	assert(target);
	if (!target->exists) return ENOENT;
	*out = acquire(target);
	return 0;
}
static int vnode_getattr(vnode_t vp, struct vnode_attr *va, vfs_context_t ctx) {
	assert((vp == &nodes[2] || vp == &nodes[7]) && ctx);
	if (getattr_error) return getattr_error;
	va->supported = size_supported;
	va->va_data_size = metadata_size;
	return 0;
}
static int vn_rdwr(int rw, vnode_t vp, char *buf, int len, off_t offset,
    int seg, int flags, void *cred, int *resid, void *proc) {
	assert(rw == UIO_READ && (vp == &nodes[2] || vp == &nodes[7]) &&
	    len > 0 && len <= 4096 && offset == 0 && seg == UIO_SYSSPACE &&
	    flags == 0 && cred == &metadata_size && proc == PROC_NULL);
	++reads;
	if (read_error) return read_error;
	memcpy(buf, metadata, (size_t)len);
	*resid = short_read ? 1 : 0;
	return 0;
}
static vnode_t named(vnode_t parent, const char *name) {
	if ((parent == &nodes[1] || parent == &nodes[6]) && !strcmp(name, "Library")) {
		mkdir_root = parent;
		return &nodes[3];
	}
	assert(parent == &nodes[3]);
	if (!strcmp(name, "ucrt")) return &nodes[4];
	if (!strcmp(name, "dcrt")) return &nodes[5];
	/* internal shares an independent node after the first six slots. */
	return NULLVP;
}
static struct mock_vnode internal_node;
static vnode_t named_all(vnode_t parent, const char *name) {
	if (parent == &nodes[3] && !strcmp(name, "internal")) return &internal_node;
	return named(parent, name);
}
static int namei(struct nameidata *nd) {
	vnode_t parent = nd->ni_dvp;
	vnode_t target = named_all(parent, nd->ni_cnd.cn_nameptr);
	assert(target && (nd->ni_cnd.cn_flags & (LOCKPARENT | NOFOLLOW | USEDVP | WILLBEDIR)) ==
	    (LOCKPARENT | NOFOLLOW | USEDVP | WILLBEDIR));
	assert(nd->ni_flag == NAMEI_COMPOUNDMKDIR);
	if (keep_pending) {
		assert(nd->ni_vp == target && target->refs > 0 && parent->refs > 0 &&
		    names_done == (unsigned)keep_names_done);
		keep_pending = 0;
		++keep_seen;
		if (keep_mode == 2) {
			vnode_put(nd->ni_dvp);
			vnode_put(nd->ni_vp);
			nd->ni_dvp = nd->ni_vp = NULLVP;
			return EIO;
		}
		return 0;
	}
	if (namei_error) return namei_error;
	nd->ni_dvp = acquire(parent);
	nd->ni_vp = target->exists && !unresolved_existing ? acquire(target) : NULLVP;
	return 0;
}
static void nameidone(struct nameidata *nd) { assert(nd->ni_dvp); ++names_done; }
static int vn_authorize_mkdir(vnode_t parent, struct componentname *cn,
    struct vnode_attr *va, vfs_context_t ctx, void *arg) {
	assert(parent && cn && ctx && !arg);
	assert(va->va_type == VDIR && va->va_mode == 0755 && !va->va_uid && !va->va_gid);
	return authorize_error;
}
static int vn_create(vnode_t parent, vnode_t *out, struct nameidata *nd,
    struct vnode_attr *va, unsigned flags, int mode, void *status, vfs_context_t ctx) {
	vnode_t target = named_all(parent, nd->ni_cnd.cn_nameptr);
	assert(target && !target->exists && !flags && !mode && !status && ctx);
	++mkdir_attempts;
	if (keep_mode && !keep_seen) {
		target->exists = 1;
		*out = acquire(target);
		keep_pending = 1;
		keep_names_done = (int)names_done;
		return EKEEPLOOKING;
	}
	if (mkdir_attempts == mkdir_race_at) {
		target->exists = 1;
		target->mode = 0700;
		target->uid = 501;
		return EEXIST;
	}
	if (mkdir_attempts == mkdir_error_at) return EACCES;
	target->exists = 1;
	target->type = (int)va->va_type;
	target->mode = va->va_mode;
	target->uid = va->va_uid;
	target->gid = va->va_gid;
	*out = acquire(target);
	++creates;
	return 0;
}
static void vnode_update_identity(vnode_t vp, vnode_t parent, const char *name,
    unsigned len, unsigned hash, int flags) {
	(void)hash;
	assert(len == strlen(name) && flags == (VNODE_UPDATE_NAME | VNODE_UPDATE_PARENT));
	vp->v_name = name;
	vp->v_parent = parent;
}

static void use_plist(const unsigned char *bytes, size_t size) {
	assert(size <= sizeof(metadata));
	memset(metadata, 0, sizeof(metadata));
	memcpy(metadata, bytes, size);
	metadata_size = size;
}
static void reset(void) {
	memset(nodes, 0, sizeof(nodes));
	memset(&internal_node, 0, sizeof(internal_node));
	memset(&nuwa_ucrt, 0, sizeof(nuwa_ucrt));
	memset(metadata, 0, sizeof(metadata));
	for (unsigned i = 0; i < 8; ++i) { nodes[i].mount = 1; nodes[i].type = VDIR; }
	internal_node.mount = 1;
	internal_node.type = VDIR;
	nodes[2].type = nodes[7].type = VREG;
	size_supported = 1;
	use_plist(plist_ascii, sizeof(plist_ascii));
	gets = puts_count = reads = creates = names_done = lookup_count = fallback_lookups = 0;
	lookup_error = metadata_error = getattr_error = read_error = short_read = 0;
	mkdir_error_at = mkdir_attempts = mkdir_race_at = namei_error = authorize_error = 0;
	unresolved_existing = keep_mode = keep_pending = keep_seen = keep_names_done = 0;
	last_budget_used = 0;
	mkdir_root = NULLVP;
}
static void balanced(void) {
	assert(gets == puts_count);
	for (unsigned i = 0; i < 8; ++i) assert(!nodes[i].refs);
	assert(!internal_node.refs);
}
static void visit_name(const char *name) {
	nuwa_ucrt_visit(&nodes[0], name, strlen(name), 1, &nodes);
	assert(gets - puts_count == (nuwa_ucrt.target != NULLVP));
}
static void finish_budget(int error, unsigned truncated, unsigned remaining) {
	assert(remaining <= 128);
	last_budget_used = 128 - remaining;
	nuwa_ucrt_finish(&nodes, error, truncated, &last_budget_used, 128);
	balanced();
}
static void finish(int error, unsigned truncated) { finish_budget(error, truncated, 1); }
static void visit(void) { visit_name(uuid); finish(0, 0); }
static void expect_row(const char *expected) {
	char row[120];
	nuwa_ucrt_format(row, sizeof(row), 1, 0);
	if (strcmp(row, expected)) fprintf(stderr, "got [%s], expected [%s]\n", row, expected);
	assert(!strcmp(row, expected));
}
static void test_uuid_and_match(void) {
	int matched;
	assert(nuwa_ucrt_uuid(uuid, strlen(uuid)));
	assert(!nuwa_ucrt_uuid(uuid, 35));
	assert(!nuwa_ucrt_uuid("123456781234-ABCD-abcd-0123456789ab", 35));
	assert(!nuwa_ucrt_uuid("1234567g-1234-ABCD-abcd-0123456789ab", 36));
	assert(!nuwa_ucrt_uuid("12345678_1234-ABCD-abcd-0123456789ab", 36));
	assert(!nuwa_ucrt_plist_match((const char *)plist_ascii, sizeof(plist_ascii), &matched) && matched);
	assert(!nuwa_ucrt_plist_match((const char *)plist_utf16, sizeof(plist_utf16), &matched) && matched);
	reset();
	nuwa_ucrt_visit(&nodes[0], "systemgroup.invalid", 19, 1, &nodes);
	nuwa_ucrt_visit(&nodes[0], "not-a-uuid", 10, 1, &nodes);
	nuwa_ucrt_visit(&nodes[0], uuid, 36, 0, &nodes);
	assert(!lookup_count && !reads && !creates);
}
static void test_plist(void) {
	const struct {
		const unsigned char *data;
		size_t size;
		int error;
	} negative[] = {
		{ plist_prefix, sizeof(plist_prefix), 0 },
		{ plist_suffix, sizeof(plist_suffix), 0 },
		{ plist_unrelated, sizeof(plist_unrelated), 0 },
		{ plist_other_key, sizeof(plist_other_key), 0 },
		{ plist_suffix_key, sizeof(plist_suffix_key), 0 },
		{ plist_nested, sizeof(plist_nested), 0 },
		{ plist_missing_key, sizeof(plist_missing_key), EINVAL },
		{ plist_wrong_type, sizeof(plist_wrong_type), EINVAL },
		{ plist_duplicate_key, sizeof(plist_duplicate_key), EINVAL },
		{ plist_invalid_ref, sizeof(plist_invalid_ref), EINVAL },
		{ plist_duplicate_offset, sizeof(plist_duplicate_offset), EINVAL },
		{ plist_cycle, sizeof(plist_cycle), EINVAL },
		{ plist_non_dict, sizeof(plist_non_dict), EINVAL },
	};
	for (unsigned i = 0; i < sizeof(negative) / sizeof(negative[0]); ++i) {
		reset(); use_plist(negative[i].data, negative[i].size); visit();
		assert(reads == 1 && !nuwa_ucrt.matches && !creates &&
		    nuwa_ucrt.error == negative[i].error);
	}
	reset(); use_plist(plist_utf16, sizeof(plist_utf16)); visit();
	assert(reads == 2 && nuwa_ucrt.readable == 1 &&
	    nuwa_ucrt.matches == 1 && creates == 4 && !nuwa_ucrt.error);
	reset(); use_plist(plist_limit, sizeof(plist_limit)); visit();
	assert(metadata_size == 4096 && reads == 2 && nuwa_ucrt.readable == 1 &&
	    creates == 4 && !nuwa_ucrt.error);
	for (size_t i = 0; i < sizeof(plist_ascii); ++i) {
		int matched = 1;
		assert(nuwa_ucrt_plist_match((const char *)plist_ascii, i, &matched) == EINVAL);
		assert(!matched);
	}
	/* Mutate every byte of a valid plist under ASan/UBSan; unsupported input
	 * may reject or remain a valid different plist, but must stay in bounds. */
	for (size_t i = 0; i < sizeof(plist_ascii); ++i) {
		char bytes[sizeof(plist_ascii)];
		int matched;
		for (unsigned bit = 0; bit < 8; ++bit) {
			memcpy(bytes, plist_ascii, sizeof(bytes));
			bytes[i] ^= (char)(1u << bit);
			(void)nuwa_ucrt_plist_match(bytes, sizeof(bytes), &matched);
		}
	}
}
static void test_read_boundaries(void) {
	static const unsigned sizes[] = { 0, 1, 4096, 4097 };
	for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
		reset(); metadata_size = sizes[i]; memset(metadata, 'x', sizeof(metadata)); visit();
		assert(reads == (sizes[i] == 1 || sizes[i] == 4096));
		assert(nuwa_ucrt.readable == reads && !creates);
		assert(nuwa_ucrt.error == (sizes[i] == 4097 ? EFBIG : EINVAL));
	}
	reset(); metadata_size = 4096; memset(metadata, 'x', sizeof(metadata));
	memcpy(metadata + sizeof(metadata) - (sizeof(NUWA_UCRT_ID) - 1),
	    NUWA_UCRT_ID, sizeof(NUWA_UCRT_ID) - 1);
	visit(); assert(reads == 1 && nuwa_ucrt.readable == 1 && !creates && nuwa_ucrt.error == EINVAL);
	for (int type = VLNK; type <= VFIFO; ++type) {
		reset(); nodes[2].type = type; visit(); assert(nuwa_ucrt.error == EINVAL && !reads && !creates);
	}
	reset(); nodes[2].type = VDIR; visit(); assert(nuwa_ucrt.error == EINVAL && !reads && !creates);
	reset(); nodes[1].mount = 2; visit(); assert(nuwa_ucrt.error == EXDEV && !reads && !creates);
	reset(); nodes[2].mount = 2; visit(); assert(nuwa_ucrt.error == EXDEV && !reads && !creates);
	reset(); nodes[1].type = VLNK; visit(); assert(nuwa_ucrt.error == ENOTDIR && !reads && !creates);
	reset(); read_error = EIO; visit(); assert(nuwa_ucrt.error == EIO && !nuwa_ucrt.readable && !creates);
	expect_row("UCRT uuid=NONE plist=0/1 err=5");
	reset(); short_read = 1; visit(); assert(nuwa_ucrt.error == EIO && !nuwa_ucrt.readable && !creates);
	reset(); size_supported = 0; visit(); assert(nuwa_ucrt.error == ENOTSUP && !reads && !creates);
	reset(); metadata_error = ENOENT; visit(); assert(nuwa_ucrt.error == ENOENT && !reads && !creates);
	reset(); lookup_error = EACCES; visit(); assert(nuwa_ucrt.error == EACCES && !reads && !creates);
	reset(); getattr_error = EIO; visit(); assert(nuwa_ucrt.error == EIO && !reads && !creates);
}
static void test_scan_gate(void) {
	reset(); use_plist(plist_unrelated, sizeof(plist_unrelated)); visit_name(uuid);
	use_plist(plist_ascii, sizeof(plist_ascii)); visit_name(uuid2);
	assert(nuwa_ucrt.matches == 1 && !creates && !mkdir_attempts);
	finish(0, 0);
	assert(mkdir_root == &nodes[6] && creates == 4 && !nuwa_ucrt.error);
	expect_row("UCRT uuid=87654321 plist=2/1 act=mk err=0");

	reset(); visit_name(uuid);
	assert(nuwa_ucrt.matches == 1 && !creates && !mkdir_attempts);
	visit_name(uuid2);
	assert(nuwa_ucrt.matches == 2 && !creates && !mkdir_attempts);
	finish(0, 0);
	assert(nuwa_ucrt.error == EEXIST && !creates && !mkdir_attempts);
	expect_row("UCRT uuid=12345678 plist=2/1 act=- err=17");

	reset(); visit_name(uuid); finish(0, 1);
	assert(nuwa_ucrt.error == EOVERFLOW && !creates && !mkdir_attempts);
	reset(); visit_name(uuid); finish(EIO, 0);
	assert(nuwa_ucrt.error == EIO && !creates && !mkdir_attempts);
	reset(); visit_name(uuid); metadata_error = EACCES; visit_name(uuid2); finish(0, 0);
	assert(nuwa_ucrt.error == EACCES && !creates && !mkdir_attempts);
	reset(); visit_name(uuid); use_plist(plist_duplicate_key, sizeof(plist_duplicate_key));
	visit_name(uuid2); finish(0, 0);
	assert(nuwa_ucrt.error == EINVAL && !creates && !mkdir_attempts);
	reset(); use_plist(plist_duplicate_key, sizeof(plist_duplicate_key)); visit_name(uuid);
	use_plist(plist_ascii, sizeof(plist_ascii)); visit_name(uuid2); finish(0, 0);
	assert(nuwa_ucrt.matches == 1 && nuwa_ucrt.error == EINVAL && !creates && !mkdir_attempts);
}
static void test_reverify(void) {
	char expected[120];

	reset(); visit_name(uuid);
	assert(reads == 1 && !creates && !mkdir_attempts);
	finish_budget(0, 0, 1);
	assert(reads == 2 && nuwa_ucrt.readable == 1 && creates == 4 &&
	    last_budget_used == 128 && !nuwa_ucrt.reverify && !nuwa_ucrt.error);
	expect_row("UCRT uuid=12345678 plist=1/1 act=mk err=0");

	reset(); visit_name(uuid); read_error = EIO; finish_budget(0, 0, 1);
	assert(reads == 2 && nuwa_ucrt.readable == 1 && !creates && !mkdir_attempts &&
	    last_budget_used == 128 && nuwa_ucrt.error == EIO);
	expect_row("UCRT uuid=12345678 reverify=5 act=-");
	reset(); visit_name(uuid); short_read = 1; finish_budget(0, 0, 1);
	assert(reads == 2 && !creates && !mkdir_attempts && nuwa_ucrt.error == EIO);
	expect_row("UCRT uuid=12345678 reverify=5 act=-");
	reset(); visit_name(uuid); metadata_error = ENOENT; finish_budget(0, 0, 1);
	assert(reads == 1 && !creates && !mkdir_attempts && nuwa_ucrt.error == ENOENT);
	expect_row("UCRT uuid=12345678 reverify=2 act=-");

	reset(); visit_name(uuid); use_plist(plist_unrelated, sizeof(plist_unrelated));
	finish_budget(0, 0, 1);
	assert(reads == 2 && !creates && !mkdir_attempts && nuwa_ucrt.error == EINVAL);
	expect_row("UCRT uuid=12345678 reverify=mismatch act=-");
	reset(); visit_name(uuid); use_plist(plist_duplicate_key, sizeof(plist_duplicate_key));
	finish_budget(0, 0, 1);
	assert(reads == 2 && !creates && !mkdir_attempts && nuwa_ucrt.error == EINVAL);
	snprintf(expected, sizeof(expected), "UCRT uuid=12345678 reverify=%d act=-", EINVAL);
	expect_row(expected);

	reset(); visit_name(uuid); nodes[2].type = VLNK; finish_budget(0, 0, 1);
	assert(reads == 1 && !creates && !mkdir_attempts && nuwa_ucrt.error == EINVAL);
	expect_row(expected);
	reset(); visit_name(uuid); nodes[2].mount = 2; finish_budget(0, 0, 1);
	assert(reads == 1 && !creates && !mkdir_attempts && nuwa_ucrt.error == EXDEV);
	snprintf(expected, sizeof(expected), "UCRT uuid=12345678 reverify=%d act=-", EXDEV);
	expect_row(expected);
	reset(); visit_name(uuid); finish_budget(0, 0, 0);
	assert(reads == 1 && !creates && !mkdir_attempts &&
	    last_budget_used == 128 && nuwa_ucrt.error == EOVERFLOW);
	snprintf(expected, sizeof(expected), "UCRT uuid=12345678 reverify=%d act=-", EOVERFLOW);
	expect_row(expected);
}
static void test_create(void) {
	char original[4096], small[20];
	reset(); memcpy(original, metadata, sizeof(original)); visit();
	assert(reads == 2 && nuwa_ucrt.readable == 1 && creates == 4 && names_done == 4);
	assert(nodes[3].exists && nodes[4].exists && nodes[5].exists && internal_node.exists);
	assert(nodes[3].mode == 0755 && !nodes[3].uid && !nodes[3].gid);
	assert(nodes[4].mode == 0755 && !nodes[4].uid && !nodes[4].gid);
	assert(nodes[5].mode == 0755 && !nodes[5].uid && !nodes[5].gid);
	assert(internal_node.mode == 0755 && !internal_node.uid && !internal_node.gid);
	assert(!memcmp(original, metadata, sizeof(original)));
	expect_row("UCRT uuid=12345678 plist=1/1 act=mk err=0");
	nuwa_ucrt_format(small, sizeof(small), 1, 0);
	assert(strlen(small) == sizeof(small) - 1 && !strncmp(small, "UCRT uuid=12345678", 18));
	{
		char row[120];
		nuwa_ucrt_format(row, sizeof(row), 128, 1);
		assert(strstr(row, "plist=1/128+"));
	}

	memset(&nuwa_ucrt, 0, sizeof(nuwa_ucrt));
	nodes[3].mode = 0700; nodes[3].uid = 501; nodes[3].gid = 502;
	creates = mkdir_attempts = 0; visit();
	assert(!creates && !mkdir_attempts && nodes[3].mode == 0700 &&
	    nodes[3].uid == 501 && nodes[3].gid == 502);
	expect_row("UCRT uuid=12345678 plist=1/1 act=ok err=0");

	reset(); mkdir_race_at = 1; visit();
	assert(creates == 3 && nodes[3].exists && nodes[3].mode == 0700 &&
	    nodes[3].uid == 501 && !nuwa_ucrt.error);
	expect_row("UCRT uuid=12345678 plist=1/1 act=mk err=0");

	reset(); mkdir_error_at = 3; visit();
	assert(creates == 2 && nodes[3].exists && nodes[4].exists &&
	    !nodes[5].exists && !internal_node.exists && nuwa_ucrt.error == EACCES);
	expect_row("UCRT uuid=12345678 plist=1/1 act=mk err=13");
	reset(); mkdir_error_at = 1; visit();
	assert(!creates && nuwa_ucrt.error == EACCES);
	expect_row("UCRT uuid=12345678 plist=1/1 act=- err=13");
	reset(); namei_error = EIO; visit();
	assert(!creates && !names_done && nuwa_ucrt.error == EIO);
	reset(); authorize_error = EACCES; visit();
	assert(!creates && names_done == 1 && nuwa_ucrt.error == EACCES);
	assert(fallback_lookups == 1 && !mkdir_attempts);
	reset(); nodes[3].exists = nodes[4].exists = nodes[5].exists = internal_node.exists = 1;
	unresolved_existing = 1; authorize_error = EACCES; visit();
	assert(!creates && !mkdir_attempts && fallback_lookups == 4 && !nuwa_ucrt.error);
	expect_row("UCRT uuid=12345678 plist=1/1 act=ok err=0");
	reset(); nodes[3].exists = nodes[4].exists = nodes[5].exists = internal_node.exists = 1;
	unresolved_existing = 1; authorize_error = EPERM; visit();
	assert(!creates && !mkdir_attempts && fallback_lookups == 4 && !nuwa_ucrt.error);
	reset(); nodes[3].exists = 1; unresolved_existing = 1; authorize_error = EPERM;
	nodes[3].type = VLNK; visit();
	assert(!creates && !mkdir_attempts && fallback_lookups == 1 && nuwa_ucrt.error == EPERM);
	reset(); nodes[3].exists = 1; unresolved_existing = 1; authorize_error = EACCES;
	nodes[3].mount = 2; visit();
	assert(!creates && !mkdir_attempts && fallback_lookups == 1 && nuwa_ucrt.error == EACCES);
	reset(); keep_mode = 1; visit();
	assert(keep_seen == 1 && !keep_pending && creates == 3 && names_done == 4 &&
	    !nuwa_ucrt.error);
	reset(); keep_mode = 2; visit();
	assert(keep_seen == 1 && !keep_pending && !creates && !names_done && nuwa_ucrt.error == EIO);
	reset(); nodes[3].exists = 1; nodes[3].type = VLNK; visit();
	assert(!creates && nuwa_ucrt.error == ENOTDIR);
	reset(); nodes[3].exists = 1; nodes[3].mount = 2; visit();
	assert(!creates && nuwa_ucrt.error == EXDEV);
}
int main(void) {
	test_uuid_and_match();
	test_plist();
	test_read_boundaries();
	test_scan_gate();
	test_reverify();
	test_create();
	puts("UCRT fixture: scan budget, reverify, bplist, kernel cred, mkdir and refs self-checked");
	return 0;
}
