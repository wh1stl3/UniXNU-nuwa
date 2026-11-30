// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include "NuwaArkPlists.h"

#define NULLVP NULL
#define PROC_NULL NULL
#define VDIR 1
#define VREG 2
#define VLNK 3
#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
#define VNODE_LOOKUP_NOFOLLOW 1
#define UIO_SYSSPACE 2
#define UIO_READ 0
#define UIO_WRITE 1
#define LOOKUP 0
#define CREATE 1
#define OP_MKDIR 2
#define OP_OPEN 3
#define LOCKPARENT 4
#define NOFOLLOW 8
#define USEDVP 16
#define WILLBEDIR 32
#define NAMEI_COMPOUNDMKDIR 64
#define NOCROSSMOUNT 128
#define EKEEPLOOKING 200
#define VNODE_UPDATE_NAME 1
#define VNODE_UPDATE_PARENT 2
#define FWRITE 2
#define O_CREAT 0x100
#define O_EXCL 0x200
#define O_NOFOLLOW 0x400
#define O_TRUNC 0x800
#define MNT_WAIT 1
#define UIO_STACKBUF(name, count) uint64_t name[16]
#define CAST_USER_ADDR_T(p) ((uintptr_t)(p))

typedef struct mock_vnode *vnode_t;
typedef void *vfs_context_t;
typedef void *mount_t;
typedef struct mock_uio *uio_t;
typedef ssize_t user_ssize_t;
struct mock_vnode {
	int type, mount, refs, opens, exists, write_complete;
	unsigned mode, uid, gid;
	char name[80];
	vnode_t parent;
	const char *v_name;
	vnode_t v_parent;
	unsigned char bytes[8192];
	size_t size;
};
struct vnode_attr { uint64_t va_data_size; unsigned va_type, va_mode, va_uid, va_gid, supported, active; };
struct componentname { unsigned cn_flags, cn_namelen, cn_hash; const char *cn_nameptr; };
struct nameidata { struct componentname ni_cnd; vnode_t ni_dvp, ni_vp; unsigned ni_flag; };
struct mock_uio { uintptr_t addr; size_t length, resid; off_t offset; };
struct dirent { uint64_t d_ino; uint16_t d_reclen, d_namlen; uint8_t d_type; char d_name[UCHAR_MAX + 1u]; };
#define VATTR_INIT(va) memset((va), 0, sizeof(*(va)))
#define VATTR_WANTED(va, field) ((void)(va))
#define VATTR_IS_SUPPORTED(va, field) ((va)->supported)
#define ATTR_va_type 1u
#define ATTR_va_mode 2u
#define ATTR_va_uid 4u
#define ATTR_va_gid 8u
#define VATTR_SET(va, field, value) do { (va)->field = (value); (va)->active |= ATTR_##field; } while (0)
#define NDINIT(nd, op, pop, flags, space, path, ctx) do { \
	assert(((op) == CREATE && (pop) == OP_MKDIR) || ((op) == LOOKUP && (pop) == OP_OPEN)); \
	assert((space) == UIO_SYSSPACE && (ctx)); \
	(nd)->ni_cnd.cn_flags = (flags); \
	(nd)->ni_cnd.cn_nameptr = (const char *)(path); \
	(nd)->ni_cnd.cn_namelen = (unsigned)strlen((const char *)(path)); \
} while (0)

static struct mock_vnode nodes[80];
static unsigned count, gets, puts_count, writes, syncs, closes, open_calls, mkdirs, nameis, readdirs, metadata_reads, existing_reads, existing_lookups;
static unsigned chowns, chmods, truncates;
static unsigned max_existing_read;
static int fail_mkdir_at, fail_readdir, change_metadata_after_scan;
static int fail_system_lookup, fail_metadata_at;
static int fail_open, fail_write, short_write, fail_sync, fail_close;
static int race_before_lookup, race_after_enoent;
static int fail_existing_read, short_existing_read, change_existing_size, existing_getattrs;
static int fail_truncate, compound_open, swap_on_open, disappear_on_open, bad_new_attrs;
static int fail_chown, fail_chmod, ignore_chown, ignore_chmod, fail_attr_verify;
static const char *race_content;
static size_t race_size;
static struct mock_uio mock_uio;

static mount_t vnode_mount(vnode_t vp) { return (mount_t)(uintptr_t)vp->mount; }
static int vnode_vtype(vnode_t vp) { return vp->type; }
static void *vfs_context_ucred(vfs_context_t ctx) { assert(ctx == &nodes); return &count; }
static vnode_t acquire(vnode_t vp) { ++vp->refs; ++gets; return vp; }
static int vnode_put(vnode_t vp) { assert(vp->refs > 0); --vp->refs; ++puts_count; return 0; }
static vnode_t child(vnode_t parent, const char *name) {
	for (unsigned i = 0; i < count; ++i)
		if (nodes[i].exists && nodes[i].parent == parent && !strcmp(nodes[i].name, name))
			return &nodes[i];
	return NULLVP;
}
static vnode_t add(vnode_t parent, const char *name, int type) {
	assert(count < sizeof(nodes) / sizeof(nodes[0]));
	vnode_t vp = &nodes[count++];
	memset(vp, 0, sizeof(*vp)); vp->exists = 1; vp->type = type; vp->mount = 1;
	vp->parent = parent; snprintf(vp->name, sizeof(vp->name), "%s", name);
	return vp;
}
static int vnode_lookupat(const char *name, int flags, vnode_t *out, vfs_context_t ctx, vnode_t parent) {
	assert(flags == VNODE_LOOKUP_NOFOLLOW && ctx == &nodes && parent->type == VDIR);
	if (!strcmp(name, "System") && fail_system_lookup) return fail_system_lookup;
	vnode_t vp = child(parent, name);
	if (!strcmp(name, "data_ark.plist")) {
		++existing_lookups;
		if (!vp && (race_before_lookup || race_after_enoent)) {
			vnode_t competitor = add(parent, name, VREG);
			memcpy(competitor->bytes, race_content, race_size); competitor->size = race_size;
			if (race_before_lookup) vp = competitor;
		}
	}
	if (!vp) return ENOENT;
	*out = acquire(vp); return 0;
}
static vfs_context_t vfs_context_kernel(void) { return &nodes; }
static int vnode_lookup(const char *name, int flags, vnode_t *out, vfs_context_t ctx) {
	(void)name; (void)flags; (void)out; (void)ctx; assert(0); return ENOENT;
}
static int vnode_getattr(vnode_t vp, struct vnode_attr *va, vfs_context_t ctx) {
	assert(ctx == &nodes);
	if (!strcmp(vp->name, "data_ark.plist") && fail_attr_verify && chowns && chmods)
		return EIO;
	if (!strcmp(vp->name, "data_ark.plist") && change_existing_size && ++existing_getattrs == 2)
		++vp->size;
	va->supported = 1; va->va_data_size = vp->size;
	va->va_uid = vp->uid; va->va_gid = vp->gid; va->va_mode = vp->mode;
	return 0;
}
static int vnode_setattr(vnode_t vp, struct vnode_attr *va, vfs_context_t ctx) {
	assert(ctx == &nodes && vp->type == VREG);
	assert(!vp->opens || vp->write_complete);
	if (va->active == (ATTR_va_uid | ATTR_va_gid)) {
		++chowns;
		assert(va->va_uid == 501 && va->va_gid == 501);
		if (fail_chown) return fail_chown;
		if (!ignore_chown) { vp->uid = va->va_uid; vp->gid = va->va_gid; }
	} else {
		assert(va->active == ATTR_va_mode && va->va_mode == 0600);
		++chmods;
		if (fail_chmod) return fail_chmod;
		if (!ignore_chmod) vp->mode = va->va_mode;
	}
	return 0;
}
static int vn_rdwr(int rw, vnode_t vp, char *buf, int len, off_t offset, int seg,
    int flags, void *cred, int *resid, void *proc) {
	assert(offset == 0 && seg == UIO_SYSSPACE && !flags && cred == &count && !proc);
	if (rw == UIO_WRITE) {
		assert(vp->opens && !strcmp(vp->name, "data_ark.plist") && len > 0);
		++writes;
		if (fail_write) return EIO;
		size_t n = (size_t)len - (short_write ? 1u : 0u);
		memcpy(vp->bytes, buf, n); vp->size = n; *resid = len - (int)n;
		vp->write_complete = n == (size_t)len; return 0;
	}
	assert(rw == UIO_READ);
	if (strstr(vp->name, "mobile_container_manager.metadata.plist")) {
		++metadata_reads;
		if (metadata_reads == (unsigned)fail_metadata_at) return EIO;
		if (change_metadata_after_scan && metadata_reads == 2) {
			assert(sizeof(plist_changed) == vp->size);
			memcpy(vp->bytes, plist_changed, sizeof(plist_changed));
		}
	}
	if (!strcmp(vp->name, "data_ark.plist")) {
		++existing_reads;
		if ((unsigned)len > max_existing_read) max_existing_read = (unsigned)len;
		if (fail_existing_read) return fail_existing_read;
	}
	size_t n = vp->size < (size_t)len ? vp->size : (size_t)len;
	if (short_existing_read && !strcmp(vp->name, "data_ark.plist") && n) --n;
	memcpy(buf, vp->bytes, n); *resid = len - (int)n; return 0;
}
static int namei(struct nameidata *nd) {
	vnode_t parent = nd->ni_dvp;
	assert(nd->ni_flag == NAMEI_COMPOUNDMKDIR && parent->type == VDIR);
	assert((nd->ni_cnd.cn_flags & (LOCKPARENT | NOFOLLOW | USEDVP | WILLBEDIR | NOCROSSMOUNT)) ==
	    (LOCKPARENT | NOFOLLOW | USEDVP | WILLBEDIR | NOCROSSMOUNT));
	++nameis;
	nd->ni_dvp = acquire(parent);
	nd->ni_vp = child(parent, nd->ni_cnd.cn_nameptr);
	if (nd->ni_vp) acquire(nd->ni_vp);
	return 0;
}
static void nameidone(struct nameidata *nd) { assert(nd->ni_dvp); }
static int vn_authorize_mkdir(vnode_t vp, struct componentname *cn, struct vnode_attr *va,
    vfs_context_t ctx, void *arg) {
	assert(vp && cn && ctx == &nodes && !arg && va->va_type == VDIR &&
	    va->va_mode == 0755 && va->va_uid == 501 && va->va_gid == 501); return 0;
}
static int vn_create(vnode_t vp, vnode_t *out, struct nameidata *nd, struct vnode_attr *va,
    unsigned flags, int mode, void *status, vfs_context_t ctx) {
	assert(!flags && !mode && !status && ctx == &nodes && !child(vp, nd->ni_cnd.cn_nameptr));
	if (++mkdirs == (unsigned)fail_mkdir_at) return EACCES;
	vnode_t made = add(vp, nd->ni_cnd.cn_nameptr, VDIR);
	made->mode = va->va_mode; made->uid = va->va_uid; made->gid = va->va_gid;
	*out = acquire(made); return 0;
}
static void vnode_update_identity(vnode_t vp, vnode_t parent, const char *name,
    unsigned len, unsigned hash, int flags) {
	(void)hash; assert(len == strlen(name) && flags == (VNODE_UPDATE_NAME | VNODE_UPDATE_PARENT));
	vp->v_name = vp->name; vp->v_parent = parent;
}
static int vn_open_auth(struct nameidata *nd, int *mode, struct vnode_attr *va, vnode_t auth) {
	assert(!auth && nd->ni_dvp->type == VDIR);
	int creating = *mode == (FWRITE | O_CREAT | O_EXCL | O_NOFOLLOW);
	assert(creating || *mode == (FWRITE | O_NOFOLLOW));
	assert(nd->ni_cnd.cn_flags & NOCROSSMOUNT);
	assert(!strcmp(nd->ni_cnd.cn_nameptr, "data_ark.plist"));
	if (creating) {
		assert(va->active == (ATTR_va_mode | ATTR_va_uid | ATTR_va_gid) &&
		    va->va_mode == 0600 && va->va_uid == 501 && va->va_gid == 501);
	} else {
		assert(!va->active && !(*mode & (O_CREAT | O_TRUNC)));
	}
	++open_calls;
	if (fail_open) return EACCES;
	vnode_t vp = child(nd->ni_dvp, nd->ni_cnd.cn_nameptr);
	if (swap_on_open || disappear_on_open) {
		assert(vp && vp->refs && !creating);
		vnode_t original = vp;
		vp->exists = 0;
		vp = NULLVP;
		if (swap_on_open) {
			vp = add(nd->ni_dvp, nd->ni_cnd.cn_nameptr, VREG);
			vp->uid = original->uid; vp->gid = original->gid; vp->mode = original->mode;
			memcpy(vp->bytes, "new", 3); vp->size = 3;
		}
	}
	if (vp && creating) return EEXIST;
	if (!vp) {
		if (!creating) return ENOENT;
		vp = add(nd->ni_dvp, nd->ni_cnd.cn_nameptr, VREG);
		vp->mode = va->va_mode; vp->uid = va->va_uid; vp->gid = va->va_gid;
		if (bad_new_attrs) { vp->uid = vp->gid = 0; vp->mode = 0644; }
	} else if (vp->type != VREG) {
		return EINVAL;
	} else if (compound_open) {
		assert(!(*mode & (O_CREAT | O_TRUNC)));
	}
	vp->write_complete = 0; nd->ni_vp = acquire(vp); ++vp->opens;
	return 0;
}
static int vnode_setsize(vnode_t vp, off_t size, int flags, vfs_context_t ctx) {
	assert(vp->opens && !size && !flags && ctx == &nodes);
	++truncates;
	if (fail_truncate) return EIO;
	vp->size = 0; return 0;
}
static int VNOP_FSYNC(vnode_t vp, int flags, vfs_context_t ctx) {
	assert(vp->refs && flags == MNT_WAIT && ctx == &nodes);
	assert((!vp->opens || vp->write_complete) &&
	    vp->uid == 501 && vp->gid == 501 && vp->mode == 0600);
	++syncs; return fail_sync ? EIO : 0;
}
static int vn_close(vnode_t vp, int mode, vfs_context_t ctx) {
	assert(vp->opens && (mode & FWRITE) && ctx == &nodes);
	--vp->opens; ++closes; return fail_close ? EIO : 0;
}
static uio_t uio_createwithbuffer(int n, off_t offset, int space, int dir, void *buf, size_t size) {
	assert(n == 1 && !offset && space == UIO_SYSSPACE && dir == UIO_READ &&
	    buf && size >= sizeof(mock_uio)); memset(&mock_uio, 0, sizeof(mock_uio)); return &mock_uio;
}
static void uio_reset(uio_t u, off_t offset, int space, int dir) {
	assert(space == UIO_SYSSPACE && dir == UIO_READ); u->offset = offset;
}
static int uio_addiov(uio_t u, uintptr_t addr, size_t size) {
	u->addr = addr; u->length = u->resid = size; return 0;
}
static user_ssize_t uio_resid(uio_t u) { return (user_ssize_t)u->resid; }
static off_t uio_offset(uio_t u) { return u->offset; }
static void uio_free(uio_t u) { assert(u == &mock_uio); }
static int VNOP_READDIR(vnode_t parent, uio_t u, int flags, int *eof, int *nentries, vfs_context_t ctx) {
	assert(parent->type == VDIR && !flags && ctx == &nodes);
	++readdirs; if (fail_readdir) return EIO;
	size_t used = 0;
	unsigned i = (unsigned)u->offset;
	for (; i < count; ++i) {
		vnode_t vp = &nodes[i];
		if (!vp->exists || vp->parent != parent) continue;
		size_t len = strlen(vp->name), head = __builtin_offsetof(struct dirent, d_name);
		size_t step = (head + len + 1 + 3) & ~3u;
		if (used + step > u->length) break;
		char *p = (char *)u->addr + used;
		uint64_t ino = i + 1; uint16_t reclen = (uint16_t)step, namlen = (uint16_t)len;
		memset(p, 0, step);
		memcpy(p + __builtin_offsetof(struct dirent, d_ino), &ino, sizeof(ino));
		memcpy(p + __builtin_offsetof(struct dirent, d_reclen), &reclen, sizeof(reclen));
		memcpy(p + __builtin_offsetof(struct dirent, d_namlen), &namlen, sizeof(namlen));
		p[__builtin_offsetof(struct dirent, d_type)] = vp->type == VDIR ? DT_DIR : DT_REG;
		memcpy(p + head, vp->name, len + 1);
		used += step; ++*nentries;
	}
	u->resid = u->length - used; u->offset = i; *eof = i == count;
	return 0;
}

#include "../package/nuwa-data/NuwaContainerUcrt.h"
#include "../package/nuwa-data/NuwaContainerSnapshot.h"
#include "../package/nuwa-data/NuwaContainerArk.h"

static const char uuid1[] = "12345678-1234-ABCD-abcd-0123456789ab";
static const char uuid2[] = "87654321-1234-ABCD-abcd-0123456789ab";
static vnode_t root, systemdir, target;
static void metadata(vnode_t vp, const unsigned char *data, size_t size) {
	vnode_t plist = add(vp, NUWA_UCRT_METADATA, VREG);
	memcpy(plist->bytes, data, size); plist->size = size;
}
static void reset(void) {
	memset(nodes, 0, sizeof(nodes)); memset(&nuwa_ark, 0, sizeof(nuwa_ark));
	memset(&nuwa_ark_finder, 0, sizeof(nuwa_ark_finder));
	memset(&nuwa_ucrt, 0, sizeof(nuwa_ucrt));
	count = gets = puts_count = writes = syncs = closes = open_calls = mkdirs = nameis = readdirs = metadata_reads = existing_reads = existing_lookups = 0;
	chowns = chmods = truncates = 0;
	max_existing_read = 0;
	fail_mkdir_at = fail_readdir = change_metadata_after_scan = 0;
	fail_system_lookup = fail_metadata_at = 0;
	fail_open = fail_write = short_write = fail_sync = fail_close = 0;
	fail_truncate = compound_open = swap_on_open = disappear_on_open = bad_new_attrs = 0;
	fail_chown = fail_chmod = ignore_chown = ignore_chmod = fail_attr_verify = 0;
	race_before_lookup = race_after_enoent = 0;
	fail_existing_read = short_existing_read = change_existing_size = existing_getattrs = 0;
	race_content = "other"; race_size = 5;
	root = add(NULLVP, "var", VDIR);
	vnode_t containers = add(root, "containers", VDIR);
	vnode_t data = add(containers, "Data", VDIR);
	systemdir = add(data, "System", VDIR); target = NULLVP;
}
static void add_target(void) { target = add(systemdir, uuid1, VDIR); metadata(target, plist_ark, sizeof(plist_ark)); }
static vnode_t internal_dir(void) {
	vnode_t lib = child(target, "Library"); return lib ? child(lib, "internal") : NULLVP;
}
static vnode_t make_internal(void) {
	vnode_t lib = add(target, "Library", VDIR); return add(lib, "internal", VDIR);
}
static vnode_t make_existing(const char *value, size_t size) {
	vnode_t in = make_internal();
	vnode_t file = add(in, NUWA_ARK_FILE, VREG);
	file->uid = file->gid = 501; file->mode = 0600;
	memcpy(file->bytes, value, size); file->size = size; return file;
}
static void expect(const char *row) {
	char actual[120]; nuwa_ark_format(actual, sizeof(actual));
	size_t length = strlen(row);
	if (strncmp(actual, row, length)) fprintf(stderr, "got [%s] expected [%s]\n", actual, row);
	assert(!strncmp(actual, row, length) && (!actual[length] || actual[length] == ' '));
	assert(strlen(actual) <= NUWA_ARK_ROW_LIMIT && gets == puts_count);
	for (unsigned i = 0; i < count; ++i) assert(!nodes[i].refs && !nodes[i].opens);
}
static void capture(void) { nuwa_ark_capture(root, &nodes); }
static void restart(void) {
	memset(&nuwa_ark, 0, sizeof(nuwa_ark));
	memset(&nuwa_ark_finder, 0, sizeof(nuwa_ark_finder));
}
static void test_empty_and_match(void) {
	for (unsigned i = 0; i < 3; ++i) {
		reset(); vnode_t missing = i == 0 ? child(root, "containers") :
		    i == 1 ? systemdir->parent : systemdir;
		missing->exists = 0; capture(); expect("ARK c=n u=- act=err=2");
		assert(!readdirs && !nameis && !mkdirs && !existing_lookups && !open_calls && !writes);
	}
	reset(); capture(); expect("ARK c=n u=- act=err=2");
	assert(readdirs == 1 && !nameis && !mkdirs && !existing_lookups && !open_calls && !writes);
	reset(); target = add(systemdir, uuid1, VDIR); metadata(target, plist_other, sizeof(plist_other));
	capture(); expect("ARK c=n u=- act=err=2");
	assert(metadata_reads == 1 && !nameis && !mkdirs && !existing_lookups && !open_calls && !writes);
	reset(); target = add(systemdir, uuid1, VDIR);
	capture(); expect("ARK c=n u=- act=err=2");
	assert(!nameis && !mkdirs && !existing_lookups && !open_calls && !writes);
	reset(); fail_system_lookup = EACCES; capture(); expect("ARK c=n u=- act=err=13");
	assert(!readdirs && !nameis && !mkdirs && !open_calls && !writes);
	reset(); vnode_t other = add(systemdir, uuid2, VDIR); metadata(other, plist_other, sizeof(plist_other));
	add_target(); capture(); expect("ARK c=a u=12345678 act=created");
	vnode_t made_library = child(target, "Library"), made_internal = internal_dir();
	vnode_t made_file = child(made_internal, NUWA_ARK_FILE);
	assert(made_library && made_internal && made_file &&
	    made_library->mode == 0755 && made_library->uid == 501 && made_library->gid == 501 &&
	    made_internal->mode == 0755 && made_internal->uid == 501 && made_internal->gid == 501 &&
	    made_file->mode == 0600 && made_file->uid == 501 && made_file->gid == 501);
	assert(made_file->size == sizeof(nuwa_ark_xml) - 1 &&
	    !memcmp(made_file->bytes, nuwa_ark_xml, made_file->size));
	assert(nameis == 2 && mkdirs == 2 && open_calls == 1 && writes == 1 &&
	    chowns == 1 && chmods == 1 && syncs == 1 && closes == 1);
	reset(); add_target(); vnode_t library = add(target, "Library", VDIR);
	library->mode = 0700; library->uid = 501; library->gid = 502;
	capture(); expect("ARK c=a u=12345678 act=created");
	assert(child(library, "internal") && library->mode == 0700 &&
	    library->uid == 501 && library->gid == 502 && mkdirs == 1 && writes == 1);
	reset(); add_target(); vnode_t internal = make_internal();
	library = child(target, "Library");
	library->uid = 40; library->gid = 41; library->mode = 0711;
	internal->uid = 42; internal->gid = 43; internal->mode = 0700;
	capture(); expect("ARK c=a u=12345678 act=created");
	assert(child(internal, NUWA_ARK_FILE) && existing_lookups == 1 &&
	    nameis == 2 && !mkdirs && open_calls == 1 && writes == 1 && syncs == 1 && closes == 1);
	assert(library->uid == 40 && library->gid == 41 && library->mode == 0711 &&
	    internal->uid == 42 && internal->gid == 43 && internal->mode == 0700);
	restart(); capture(); expect("ARK c=a u=12345678 act=exists");
	assert(writes == 1 && open_calls == 1 && chowns == 1 && chmods == 1);
	reset(); add_target(); vnode_t duplicate = add(systemdir, uuid2, VDIR);
	metadata(duplicate, plist_ark, sizeof(plist_ark)); capture();
	expect("ARK c=a u=12345678 act=err=17");
	assert(!nameis && !mkdirs && !open_calls && !writes);
	reset(); add_target();
	for (unsigned i = 0; i < 15; ++i) { char name[16]; snprintf(name, sizeof(name), "file%u", i); add(systemdir, name, VREG); }
	capture(); expect("ARK c=a u=12345678 act=created");
	assert(nameis == 2 && mkdirs == 2 && writes == 1);
	reset(); add_target();
	for (unsigned i = 0; i < 16; ++i) { char name[16]; snprintf(name, sizeof(name), "file%u", i); add(systemdir, name, VREG); }
	capture(); expect("ARK c=a u=12345678 act=err=75");
	assert(!nameis && !mkdirs && !existing_lookups && !open_calls && !writes);
}
static void test_existing(void) {
	const size_t prefixes[] = { 0, 1, 10, 128, sizeof(nuwa_ark_xml) - 2 };
	for (unsigned i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i) {
		reset(); add_target(); vnode_t file = make_existing(nuwa_ark_xml, prefixes[i]);
		file->mode = 0640; file->uid = 42; file->gid = 43; compound_open = (int)(i & 1);
		capture(); expect("ARK c=a u=12345678 act=replaced");
		assert(file->exists && child(file->parent, NUWA_ARK_FILE) == file &&
		    file->size == sizeof(nuwa_ark_xml) - 1 &&
		    !memcmp(nuwa_ark_xml, file->bytes, file->size));
		assert(file->mode == 0600 && file->uid == 501 && file->gid == 501);
		assert(open_calls == 1 && truncates == 1 && writes == 1 && chowns == 1 && chmods == 1 &&
		    syncs == 1 && closes == 1);
	}
	reset(); add_target(); vnode_t file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	capture(); expect("ARK c=a u=12345678 act=exists");
	assert(!open_calls && !writes && !chowns && !chmods);
	for (unsigned i = 0; i < 2; ++i) {
		reset(); add_target(); file = make_existing(nuwa_ark_xml,
		    i ? sizeof(nuwa_ark_xml) - 1 : sizeof(nuwa_ark_xml) - 2);
		file->bytes[0] ^= 1;
		capture(); expect("ARK c=a u=12345678 act=replaced");
		assert(open_calls == 1 && writes == 1 && file->size == sizeof(nuwa_ark_xml) - 1 &&
		    !memcmp(nuwa_ark_xml, file->bytes, file->size));
	}
	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml));
	capture(); expect("ARK c=a u=12345678 act=replaced");
	assert(existing_reads == 1 && writes == 1);
	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	short_existing_read = 1; capture();
	expect("ARK c=a u=12345678 act=err=5"); assert(!open_calls && !writes);
	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	change_existing_size = 1; capture();
	expect("ARK c=a u=12345678 act=err=5"); assert(!open_calls && !writes);
	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	fail_existing_read = EIO; capture(); expect("ARK c=a u=12345678 act=err=5");
	assert(file->size == sizeof(nuwa_ark_xml) - 1 && !memcmp(file->bytes, nuwa_ark_xml, file->size));
	reset(); add_target(); file = make_existing(nuwa_ark_xml, 10);
	fail_existing_read = ENOENT; capture(); expect("ARK c=a u=12345678 act=err=2");
	assert(file->exists && file->size == 10 && !open_calls && !writes);
	reset(); add_target(); file = make_existing("something", 9); file->type = VLNK;
	capture(); expect("ARK c=a u=12345678 act=err=22");
	assert(!existing_reads && file->type == VLNK && file->size == 9 && !memcmp(file->bytes, "something", 9));
	reset(); add_target(); file = make_existing("", 0); file->type = VDIR;
	capture(); expect("ARK c=a u=12345678 act=err=22"); assert(!existing_reads && file->type == VDIR);
	reset(); add_target(); file = make_existing("", 0); file->mount = 2;
	capture(); expect("ARK c=a u=12345678 act=err=18");
	reset(); add_target(); make_internal(); race_before_lookup = 1; capture();
	expect("ARK c=a u=12345678 act=replaced");
	file = child(internal_dir(), "data_ark.plist");
	assert(file && file->size == sizeof(nuwa_ark_xml) - 1 && open_calls == 1 && writes == 1);
	reset(); add_target(); make_internal(); race_before_lookup = 1;
	race_content = nuwa_ark_xml; race_size = sizeof(nuwa_ark_xml) - 1;
	capture(); expect("ARK c=a u=12345678 act=attrs");
	file = child(internal_dir(), "data_ark.plist");
	assert(file && file->size == race_size && !memcmp(file->bytes, race_content, race_size) &&
	    file->uid == 501 && file->gid == 501 && file->mode == 0600 &&
	    !open_calls && !writes && chowns == 1 && chmods == 1 && syncs == 1);
	reset(); add_target(); make_internal(); race_after_enoent = 1;
	capture(); expect("ARK c=a u=12345678 act=replaced");
	file = child(internal_dir(), "data_ark.plist");
	assert(file && file->size == sizeof(nuwa_ark_xml) - 1);
	assert(open_calls == 2 && writes == 1 && syncs == 1 && closes == 1);
}
static void test_values(void) {
	static const char xml[] =
	    "<?xml version=\"1.0\"?><plist><dict>"
	    "<key>-BuildVersion</key> \n<string>20H392</string>"
	    "<key>-ProductVersion</key><string>16.7.16</string>"
	    "<key>-ActivationState</key><string>Activated</string></dict></plist>";
	static const char partial[] =
	    "<?xml version=\"1.0\"?><plist><dict>"
	    "<key>-BuildVersion</key><integer>1</integer>"
	    "<key>-ProductVersion</key><string></string></dict></plist>";
	const unsigned char *binary[] = { plist_data_fields, plist_data_big };
	const size_t sizes[] = { sizeof(plist_data_fields), sizeof(plist_data_big) };
	unsigned char original[8192];

	reset(); add_target(); vnode_t file = make_existing(xml, sizeof(xml) - 1);
	capture(); expect("ARK c=a u=12345678 act=replaced");
	assert(nuwa_ark.format == 'x' && nuwa_ark.length == sizeof(xml) - 1 &&
	    !strcmp(nuwa_ark.build, "20H392") && !strcmp(nuwa_ark.product, "16.7.16") &&
	    !strcmp(nuwa_ark.activation, "Activated"));
	assert(file->size == sizeof(nuwa_ark_xml) - 1 && !memcmp(nuwa_ark_xml, file->bytes, file->size));
	reset(); add_target(); make_existing(partial, sizeof(partial) - 1);
	capture(); expect("ARK c=a u=12345678 act=replaced");
	assert(nuwa_ark.format == 'x' && !nuwa_ark.build[0] &&
	    !nuwa_ark.product[0] && !nuwa_ark.activation[0]);
	reset(); add_target(); make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	capture(); expect("ARK c=a u=12345678 act=exists");
	assert(nuwa_ark.format == 'x' && !strcmp(nuwa_ark.build, "20H392") &&
	    !strcmp(nuwa_ark.product, "16.7.16") && !strcmp(nuwa_ark.activation, "Activated"));
	for (unsigned i = 0; i < sizeof(binary) / sizeof(binary[0]); ++i) {
		reset(); add_target(); file = make_existing((const char *)binary[i], sizes[i]);
		capture(); expect("ARK c=a u=12345678 act=replaced");
		assert(nuwa_ark.format == 'b' && nuwa_ark.length == sizes[i] &&
		    !strcmp(nuwa_ark.build, "20H392") && !strcmp(nuwa_ark.product, "16.7.16") &&
		    !strcmp(nuwa_ark.activation, "Activated"));
		assert(file->size == sizeof(nuwa_ark_xml) - 1 &&
		    !memcmp(nuwa_ark_xml, file->bytes, file->size));
	}
	reset(); add_target(); make_existing((const char *)plist_data_partial, sizeof(plist_data_partial));
	capture(); expect("ARK c=a u=12345678 act=replaced");
	assert(nuwa_ark.format == 'b' && !nuwa_ark.build[0] &&
	    !nuwa_ark.product[0] && !nuwa_ark.activation[0]);
	reset(); add_target(); make_existing((const char *)plist_data_long, sizeof(plist_data_long));
	capture(); expect("ARK c=a u=12345678 act=replaced");
	assert(strlen(nuwa_ark.activation) == 24 &&
	    !strcmp(nuwa_ark.activation, "AAAAAAAAAAAAAAAAAAAAAAAA"));
	reset(); add_target(); make_existing("not a plist", 11);
	capture(); expect("ARK c=a u=12345678 act=replaced");
	assert(nuwa_ark.format == '?' && nuwa_ark.length == 11 &&
	    !nuwa_ark.build[0] && !nuwa_ark.product[0] && !nuwa_ark.activation[0]);
	reset(); add_target(); make_existing("bplist00", 8);
	capture(); expect("ARK c=a u=12345678 act=replaced");
	assert(nuwa_ark.format == 'b' && nuwa_ark.length == 8);
	reset(); add_target();
	memset(original, 'x', sizeof(original)); memcpy(original, "bplist00", 8);
	file = make_existing((const char *)original, 5000);
	capture(); expect("ARK c=a u=12345678 act=replaced");
	assert(nuwa_ark.action == 'r' && nuwa_ark.format == 'b' && nuwa_ark.length == 5000 &&
	    file->size == sizeof(nuwa_ark_xml) - 1 && !memcmp(nuwa_ark_xml, file->bytes, file->size));
	assert(max_existing_read == NUWA_ARK_READ_LIMIT);
	assert(nameis == 2 && !mkdirs && open_calls == 1 && writes == 1 && syncs == 1 && closes == 1);
}
static void test_failures(void) {
	reset(); add_target();
	vnode_t library = add(target, "Library", VREG); capture();
	expect("ARK c=a u=12345678 act=err=20");
	assert(nameis == 1 && !mkdirs && !writes && library->type == VREG);
	reset(); add_target(); library = add(target, "Library", VLNK); capture();
	expect("ARK c=a u=12345678 act=err=20");
	assert(nameis == 1 && !mkdirs && !writes && library->type == VLNK);
	reset(); add_target(); library = add(target, "Library", VDIR); library->mount = 2;
	capture(); expect("ARK c=a u=12345678 act=err=18"); assert(!mkdirs && !writes);
	reset(); add_target(); library = add(target, "Library", VDIR);
	vnode_t internal = add(library, "internal", VLNK); capture();
	expect("ARK c=a u=12345678 act=err=20");
	assert(nameis == 2 && !mkdirs && !writes && internal->type == VLNK);
	reset(); add_target(); library = add(target, "Library", VDIR);
	internal = add(library, "internal", VDIR); internal->mount = 2; capture();
	expect("ARK c=a u=12345678 act=err=18"); assert(!mkdirs && !writes);
	reset(); add_target(); fail_readdir = 1; capture();
	expect("ARK c=n u=- act=err=5"); assert(!nameis && !mkdirs && !writes);
	reset(); add_target(); fail_metadata_at = 1; capture();
	expect("ARK c=n u=- act=err=5"); assert(!nameis && !mkdirs && !open_calls && !writes);
	reset(); add_target(); fail_metadata_at = 2; capture();
	expect("ARK c=a u=12345678 act=err=5"); assert(!nameis && !mkdirs && !open_calls && !writes);
	reset(); add_target(); child(target, NUWA_UCRT_METADATA)->bytes[0] = 0;
	capture(); expect("ARK c=n u=- act=err=22"); assert(!nameis && !mkdirs && !writes);
	reset(); add_target(); child(target, NUWA_UCRT_METADATA)->size = NUWA_UCRT_MAX_PLIST + 1;
	capture(); expect("ARK c=n u=- act=err=27"); assert(!nameis && !mkdirs && !open_calls && !writes);
	reset(); add_target(); change_metadata_after_scan = 1;
	capture(); expect("ARK c=a u=12345678 act=err=22"); assert(!nameis && !mkdirs && !writes);
}
static void test_write_failures(void) {
	reset(); add_target(); vnode_t file = make_existing("old", 3);
	file->uid = 42; file->gid = 43; file->mode = 0640;
	fail_write = 1; capture(); expect("ARK c=a u=12345678 act=err=5");
	assert(file->size == 0 && writes == 1 && !syncs && closes == 1);
	fail_write = 0; restart(); capture(); expect("ARK c=a u=12345678 act=replaced");
	assert(file->size == sizeof(nuwa_ark_xml) - 1 && !memcmp(file->bytes, nuwa_ark_xml, file->size));
	assert(file->uid == 501 && file->gid == 501 && file->mode == 0600);

	reset(); add_target(); vnode_t internal = make_internal();
	short_write = 1; capture(); expect("ARK c=a u=12345678 act=err=5");
	file = child(internal, NUWA_ARK_FILE);
	assert(file && file->size == sizeof(nuwa_ark_xml) - 2 &&
	    file->uid == 501 && file->gid == 501 && file->mode == 0600);
	short_write = 0; restart(); capture(); expect("ARK c=a u=12345678 act=replaced");
	assert(file->size == sizeof(nuwa_ark_xml) - 1 && !memcmp(file->bytes, nuwa_ark_xml, file->size));

	reset(); add_target(); file = make_existing("old", 3); fail_truncate = 1;
	capture(); expect("ARK c=a u=12345678 act=err=5");
	assert(truncates == 1 && !writes && closes == 1 &&
	    file->size == 3 && !memcmp(file->bytes, "old", 3));
	reset(); add_target(); make_existing("old", 3); fail_open = 1;
	capture(); expect("ARK c=a u=12345678 act=err=13"); assert(!writes && !closes);
	reset(); add_target(); make_existing("old", 3); fail_sync = 1;
	capture(); expect("ARK c=a u=12345678 act=err=5"); assert(writes == 1 && syncs == 1 && closes == 1);
	reset(); add_target(); make_existing("old", 3); fail_close = 1;
	capture(); expect("ARK c=a u=12345678 act=err=5"); assert(writes == 1 && syncs == 1 && closes == 1);
	reset(); add_target(); make_internal(); bad_new_attrs = 1;
	capture(); expect("ARK c=a u=12345678 act=created");
	file = child(internal_dir(), NUWA_ARK_FILE);
	assert(file->uid == 501 && file->gid == 501 && file->mode == 0600 &&
	    writes == 1 && chowns == 1 && chmods == 1 && closes == 1);
	for (int compound = 0; compound <= 1; ++compound) {
		reset(); add_target(); file = make_existing("old", 3);
		swap_on_open = 1; compound_open = compound;
		capture(); expect("ARK c=a u=12345678 act=changed");
		vnode_t replacement = child(internal_dir(), NUWA_ARK_FILE);
		assert(!file->exists && file->size == 3 && !memcmp(file->bytes, "old", 3));
		assert(replacement && replacement != file && replacement->mount == file->mount &&
		    replacement->uid == file->uid && replacement->gid == file->gid &&
		    replacement->mode == file->mode && replacement->size == file->size &&
		    !memcmp(replacement->bytes, "new", 3));
		assert(nuwa_ark.format == '?' && nuwa_ark.length == 3);
		assert(!truncates && !writes && !chowns && !chmods && !syncs && closes == 1);
	}
}
static void test_file_attrs(void) {
	vnode_t file;
	for (int compound = 0; compound <= 1; ++compound) {
		reset(); add_target(); vnode_t old = make_existing("old", 3);
		disappear_on_open = bad_new_attrs = 1; compound_open = compound;
		capture(); expect("ARK c=a u=12345678 act=err=2");
		file = child(internal_dir(), NUWA_ARK_FILE);
		assert(!old->exists && !file && !truncates && !writes && !closes);
		assert(nuwa_ark.format == '?' && nuwa_ark.length == 3 &&
		    !writes && !chowns && !chmods && !syncs);
		disappear_on_open = 0; restart(); capture(); expect("ARK c=a u=12345678 act=created");
		file = child(internal_dir(), NUWA_ARK_FILE);
		assert(file && file->uid == 501 && file->gid == 501 && file->mode == 0600 &&
		    file->size == sizeof(nuwa_ark_xml) - 1 &&
		    !memcmp(file->bytes, nuwa_ark_xml, file->size));
		assert(!truncates && writes == 1 && chowns == 1 && chmods == 1 && syncs == 1);
	}

	for (unsigned i = 0; i < 3; ++i) {
		reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
		if (i == 0) file->uid = 42;
		if (i == 1) file->gid = 43;
		if (i == 2) file->mode = 0644;
		capture(); expect("ARK c=a u=12345678 act=attrs");
		assert(file->uid == 501 && file->gid == 501 && file->mode == 0600 &&
		    file->size == sizeof(nuwa_ark_xml) - 1 &&
		    !memcmp(file->bytes, nuwa_ark_xml, file->size));
		assert(!writes && !open_calls && chowns == 1 && chmods == 1 && syncs == 1);
		restart(); capture(); expect("ARK c=a u=12345678 act=exists");
		assert(!writes && chowns == 1 && chmods == 1 && syncs == 1);
	}

	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	file->uid = 42; fail_sync = 1;
	capture(); expect("ARK c=a u=12345678 act=err=5");
	assert(nuwa_ark.action != 'a' && nuwa_ark.format == 'x' &&
	    nuwa_ark.length == sizeof(nuwa_ark_xml) - 1 &&
	    file->uid == 501 && file->gid == 501 && file->mode == 0600 &&
	    !memcmp(file->bytes, nuwa_ark_xml, file->size) && !writes && syncs == 1);
	fail_sync = 0; restart(); capture(); expect("ARK c=a u=12345678 act=exists");
	assert(!writes && syncs == 1);

	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	file->uid = 42; fail_chown = EACCES;
	capture(); expect("ARK c=a u=12345678 act=err=13");
	assert(file->uid == 42 && !writes && chowns == 1 && !chmods &&
	    !memcmp(file->bytes, nuwa_ark_xml, file->size));
	fail_chown = 0; restart(); capture(); expect("ARK c=a u=12345678 act=attrs");
	assert(file->uid == 501 && file->gid == 501 && file->mode == 0600 && !writes);

	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	file->uid = 42; file->mode = 0644; fail_chmod = EIO;
	capture(); expect("ARK c=a u=12345678 act=err=5");
	assert(file->uid == 501 && file->gid == 501 && file->mode == 0644 && !writes &&
	    !memcmp(file->bytes, nuwa_ark_xml, file->size));
	fail_chmod = 0; restart(); capture(); expect("ARK c=a u=12345678 act=attrs");
	assert(file->uid == 501 && file->gid == 501 && file->mode == 0600 && !writes);

	reset(); add_target(); make_internal(); bad_new_attrs = 1; fail_chown = EACCES;
	capture(); expect("ARK c=a u=12345678 act=err=13");
	file = child(internal_dir(), NUWA_ARK_FILE);
	assert(file && file->uid == 0 && file->gid == 0 && file->mode == 0644 &&
	    file->size == sizeof(nuwa_ark_xml) - 1 &&
	    !memcmp(file->bytes, nuwa_ark_xml, file->size) && writes == 1 && !syncs && closes == 1);
	puts("ARK injected create chown failure: residual 0:0/0644, complete bytes, no fsync");
	fail_chown = 0; restart(); capture(); expect("ARK c=a u=12345678 act=attrs");
	assert(file->uid == 501 && file->gid == 501 && file->mode == 0600 && writes == 1);

	reset(); add_target(); make_internal(); bad_new_attrs = 1; fail_chmod = EIO;
	capture(); expect("ARK c=a u=12345678 act=err=5");
	file = child(internal_dir(), NUWA_ARK_FILE);
	assert(file && file->uid == 501 && file->gid == 501 && file->mode == 0644 &&
	    file->size == sizeof(nuwa_ark_xml) - 1 && writes == 1 && !syncs && closes == 1);
	fail_chmod = 0; restart(); capture(); expect("ARK c=a u=12345678 act=attrs");
	assert(file->uid == 501 && file->gid == 501 && file->mode == 0600 && writes == 1);

	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	file->uid = 42; ignore_chown = 1;
	capture(); expect("ARK c=a u=12345678 act=err=22");
	assert(file->uid == 42 && !writes && chowns == 1 && chmods == 1);

	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	file->mode = 0644; ignore_chmod = 1;
	capture(); expect("ARK c=a u=12345678 act=err=22");
	assert(file->mode == 0644 && !writes && chowns == 1 && chmods == 1);

	reset(); add_target(); make_existing("old", 3); fail_attr_verify = 1;
	capture(); expect("ARK c=a u=12345678 act=err=5");
	assert(writes == 1 && chowns == 1 && chmods == 1 && !syncs && closes == 1);
}
static void test_width(void) {
	char row[120], small[20];
	reset(); add_target(); capture();
	const char actions[] = { 'c', 'e', 'a', 'r', 'h' };
	for (unsigned i = 0; i <= sizeof(actions); ++i) {
		nuwa_ark.error = i == sizeof(actions) ? INT_MAX : 0;
		nuwa_ark.action = i < sizeof(actions) ? actions[i] : 'n';
		nuwa_ark_format(row, sizeof(row));
		assert(strlen(row) <= NUWA_ARK_ROW_LIMIT);
		nuwa_ark_format(small, sizeof(small));
		assert(strlen(small) == sizeof(small) - 1 && !strncmp(small, "ARK c=a u=12345678", 18));
	}
	nuwa_ark.error = 0; nuwa_ark.action = 'r'; nuwa_ark.length_valid = 1;
	nuwa_ark.format = 'b'; nuwa_ark.length = 412;
	strcpy(nuwa_ark.build, "20H392"); strcpy(nuwa_ark.product, "16.7.16");
	strcpy(nuwa_ark.activation, "Activated");
	nuwa_ark_format(row, sizeof(row));
	assert(!strcmp(row, "ARK c=a u=12345678 act=replaced fmt=b len=412 bv=20H392"));
	assert(strlen(row) <= 60 && !strstr(row, "pv=") && !strstr(row, "as="));
	puts(row);
	nuwa_ark.error = EIO;
	nuwa_ark_format(row, sizeof(row));
	assert(strstr(row, "act=err=5") && strstr(row, "fmt=b") && strstr(row, "len=412"));
	nuwa_ark.length = UINT64_MAX; nuwa_ark.error = INT_MAX;
	nuwa_ark_format(row, sizeof(row));
	assert(strlen(row) <= 60 && strstr(row, "act=err=") &&
	    strstr(row, "fmt=b") && strstr(row, "len=18446744073709551615"));
	nuwa_ark.error = 0; nuwa_ark.length = 452; nuwa_ark.format = 'x';
	for (unsigned i = 0; i < sizeof(actions); ++i) {
		nuwa_ark.action = actions[i];
		nuwa_ark.length_valid = actions[i] != 'c';
		if (actions[i] == 'c') {
			nuwa_ark.build[0] = nuwa_ark.product[0] = nuwa_ark.activation[0] = 0;
		} else {
			strcpy(nuwa_ark.build, "20H392"); strcpy(nuwa_ark.product, "16.7.16");
			strcpy(nuwa_ark.activation, "Activated");
		}
		nuwa_ark_format(row, sizeof(row));
		assert(strlen(row) <= 60);
		puts(row);
	}
	nuwa_ark.error = EACCES; nuwa_ark_format(row, sizeof(row)); puts(row);
}
int main(int argc, char **argv) {
	if (argc == 2 && !strcmp(argv[1], "--xml")) {
		fputs(nuwa_ark_xml, stdout); return 0;
	}
	(void)nuwa_ucrt_visit; (void)nuwa_ucrt_finish; (void)nuwa_ucrt_format;
	(void)nuwa_container_capture;
	test_empty_and_match(); test_existing(); test_values(); test_failures();
	test_write_failures(); test_file_attrs(); test_width();
	puts("ARK actual VFS fixture: create, overwrite, attribute healing, races and refs self-checked");
	return 0;
}
