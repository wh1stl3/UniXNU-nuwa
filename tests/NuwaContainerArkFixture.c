// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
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
	int dirent_unknown, lookup_error;
	unsigned mode, uid, gid;
	char name[80];
	vnode_t parent;
	const char *v_name;
	vnode_t v_parent;
	unsigned char bytes[8192];
	size_t size;
};
struct vnode_attr { uint64_t va_data_size; struct timespec va_modify_time; unsigned va_type, va_mode, va_uid, va_gid, supported, active; };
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
static unsigned readdir_limit, readdir_last_eof;
static int fail_mkdir_at, fail_readdir, change_metadata_after_scan;
static int fail_system_lookup, fail_metadata_at;
static int fail_open, fail_write, short_write, fail_sync, fail_close;
static int race_before_lookup, race_after_enoent;
static int fail_existing_read, short_existing_read, change_existing_size, existing_getattrs;
static int fail_truncate, compound_open, swap_on_open, disappear_on_open, bad_new_attrs;
static int modify_on_open;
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
	if (vp && vp->lookup_error) return vp->lookup_error;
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
	if (vp && !creating && modify_on_open) vp->bytes[0] ^= 1;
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
		if (readdir_limit && (unsigned)*nentries >= readdir_limit) break;
		size_t len = strlen(vp->name), head = __builtin_offsetof(struct dirent, d_name);
		size_t step = (head + len + 1 + 3) & ~3u;
		if (used + step > u->length) break;
		char *p = (char *)u->addr + used;
		uint64_t ino = i + 1; uint16_t reclen = (uint16_t)step, namlen = (uint16_t)len;
		memset(p, 0, step);
		memcpy(p + __builtin_offsetof(struct dirent, d_ino), &ino, sizeof(ino));
		memcpy(p + __builtin_offsetof(struct dirent, d_reclen), &reclen, sizeof(reclen));
		memcpy(p + __builtin_offsetof(struct dirent, d_namlen), &namlen, sizeof(namlen));
		p[__builtin_offsetof(struct dirent, d_type)] =
		    vp->dirent_unknown ? DT_UNKNOWN : vp->type == VDIR ? DT_DIR : DT_REG;
		memcpy(p + head, vp->name, len + 1);
		used += step; ++*nentries;
	}
	u->resid = u->length - used; u->offset = i; *eof = i == count;
	readdir_last_eof = (unsigned)*eof;
	return 0;
}

#include "../package/nuwa-data/NuwaContainerUcrt.h"
#include "../package/nuwa-data/NuwaContainerSnapshot.h"
#include "../package/nuwa-data/NuwaContainerArk.h"

static const char uuid1[] = "12345678-1234-ABCD-abcd-0123456789ab";
static const char uuid2[] = "87654321-1234-ABCD-abcd-0123456789ab";
static const char fixture_legacy[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><!DOCTYPE plist PUBLIC "
    "\"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">"
    "<plist version=\"1.0\"><dict><key>-BuildVersion</key><string>20H392</string>"
    "<key>-ProductVersion</key><string>16.7.16</string></dict></plist>";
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
	readdir_limit = readdir_last_eof = 0;
	fail_mkdir_at = fail_readdir = change_metadata_after_scan = 0;
	fail_system_lookup = fail_metadata_at = 0;
	fail_open = fail_write = short_write = fail_sync = fail_close = 0;
	fail_truncate = compound_open = swap_on_open = disappear_on_open = bad_new_attrs = modify_on_open = 0;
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
static void preserved(vnode_t file, const void *bytes, size_t size) {
	assert(file->size == size && !memcmp(file->bytes, bytes, size));
	assert(!writes && !truncates && !chowns && !chmods && !syncs);
}
static void expect(const char *row) {
	char actual[120], uuid[32], action[32], needle[40], container;
	assert(sscanf(row, "ARK c=%c u=%31s act=%31s", &container, uuid, action) == 3);
	nuwa_ark_format(actual, sizeof(actual));
	snprintf(needle, sizeof(needle), "act=%s", action);
	if (!strstr(actual, needle)) fprintf(stderr, "got [%s] expected [%s]\n", actual, row);
	assert(strstr(actual, needle));
	snprintf(needle, sizeof(needle), "u=%s", uuid);
	assert(strstr(actual, needle));
	assert((nuwa_ark_finder.uuid[0] ? 'a' : 'n') == container);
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
	vnode_t first = child(internal, NUWA_ARK_FILE);
	unsigned char first_bytes[sizeof(nuwa_ark_xml) - 1];
	char row[120];
	memcpy(first_bytes, first->bytes, sizeof(first_bytes));
	nuwa_ark_format(row, sizeof(row)); printf("ARK first capture: %s\n", row);
	restart(); capture(); expect("ARK c=a u=12345678 act=exists");
	assert(first->size == sizeof(first_bytes) && !memcmp(first->bytes, first_bytes, sizeof(first_bytes)) &&
	    writes == 1 && !truncates && open_calls == 1 && chowns == 1 && chmods == 1 && syncs == 1);
	nuwa_ark_format(row, sizeof(row)); printf("ARK second capture: %s\n", row);
	puts("ARK two captures: created then exists; byte-for-byte unchanged");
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
		capture(); expect("ARK c=a u=12345678 act=drift");
		assert(file->exists && child(file->parent, NUWA_ARK_FILE) == file &&
		    file->mode == 0640 && file->uid == 42 && file->gid == 43);
		preserved(file, nuwa_ark_xml, prefixes[i]);
		assert(!open_calls && !closes);
	}
	reset(); add_target(); vnode_t file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	capture(); expect("ARK c=a u=12345678 act=exists");
	assert(!open_calls && !writes && !chowns && !chmods);
	for (unsigned i = 0; i < 2; ++i) {
		reset(); add_target(); file = make_existing(nuwa_ark_xml,
		    i ? sizeof(nuwa_ark_xml) - 1 : sizeof(nuwa_ark_xml) - 2);
		file->bytes[0] ^= 1;
		unsigned char original[sizeof(nuwa_ark_xml)];
		size_t original_size = file->size; memcpy(original, file->bytes, original_size);
		capture(); expect("ARK c=a u=12345678 act=drift");
		preserved(file, original, original_size);
		assert(!open_calls);
	}
	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml));
	capture(); expect("ARK c=a u=12345678 act=drift");
	preserved(file, nuwa_ark_xml, sizeof(nuwa_ark_xml));
	assert(existing_reads == 1 && !open_calls);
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
	expect("ARK c=a u=12345678 act=drift");
	file = child(internal_dir(), "data_ark.plist");
	assert(file); preserved(file, "other", 5); assert(!open_calls);
	reset(); add_target(); make_internal(); race_before_lookup = 1;
	race_content = nuwa_ark_xml; race_size = sizeof(nuwa_ark_xml) - 1;
	capture(); expect("ARK c=a u=12345678 act=attrs");
	file = child(internal_dir(), "data_ark.plist");
	assert(file && file->size == race_size && !memcmp(file->bytes, race_content, race_size) &&
	    file->uid == 501 && file->gid == 501 && file->mode == 0600 &&
	    !open_calls && !writes && chowns == 1 && chmods == 1 && syncs == 1);
	reset(); add_target(); make_internal(); race_after_enoent = 1;
	capture(); expect("ARK c=a u=12345678 act=drift");
	file = child(internal_dir(), "data_ark.plist");
	assert(file); preserved(file, "other", 5);
	assert(open_calls == 1 && existing_lookups == 2 && !closes);
	reset(); add_target(); make_internal(); race_after_enoent = 1;
	race_content = nuwa_ark_xml; race_size = sizeof(nuwa_ark_xml) - 1;
	capture(); expect("ARK c=a u=12345678 act=exists");
	file = child(internal_dir(), "data_ark.plist");
	assert(file && file->uid == 0 && file->gid == 0 && file->mode == 0);
	preserved(file, race_content, race_size);
	assert(open_calls == 1 && existing_lookups == 2 && !closes);
	puts("ARK create race: O_EXCL EEXIST; readonly recheck, no content or attribute writes");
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
	char row[120];

	reset(); add_target(); vnode_t file = make_existing(xml, sizeof(xml) - 1);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(nuwa_ark.format == 'x' && nuwa_ark.length == sizeof(xml) - 1 &&
	    !strcmp(nuwa_ark.build, "20H392") && !strcmp(nuwa_ark.product, "16.7.16") &&
	    !strcmp(nuwa_ark.activation, "Activated"));
	preserved(file, xml, sizeof(xml) - 1);
	reset(); add_target(); file = make_existing(partial, sizeof(partial) - 1);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(nuwa_ark.format == 'x' && !nuwa_ark.build[0] &&
	    !nuwa_ark.product[0] && !nuwa_ark.activation[0]);
	preserved(file, partial, sizeof(partial) - 1);
	reset(); add_target(); make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	capture(); expect("ARK c=a u=12345678 act=exists");
	assert(nuwa_ark.format == 'x' && !strcmp(nuwa_ark.build, "20H392") &&
	    !strcmp(nuwa_ark.product, "16.7.16") && !strcmp(nuwa_ark.activation, "Activated"));
	for (unsigned i = 0; i < sizeof(binary) / sizeof(binary[0]); ++i) {
		reset(); add_target(); file = make_existing((const char *)binary[i], sizes[i]);
		capture(); expect("ARK c=a u=12345678 act=drift");
		assert(nuwa_ark.format == 'b' && nuwa_ark.length == sizes[i] &&
		    !strcmp(nuwa_ark.build, "20H392") && !strcmp(nuwa_ark.product, "16.7.16") &&
		    !strcmp(nuwa_ark.activation, "Activated"));
		preserved(file, binary[i], sizes[i]);
	}
	reset(); add_target(); file = make_existing((const char *)plist_data_partial, sizeof(plist_data_partial));
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(nuwa_ark.format == 'b' && !nuwa_ark.build[0] &&
	    !nuwa_ark.product[0] && !nuwa_ark.activation[0]);
	preserved(file, plist_data_partial, sizeof(plist_data_partial));
	reset(); add_target(); file = make_existing((const char *)plist_data_long, sizeof(plist_data_long));
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(strlen(nuwa_ark.activation) == 24 &&
	    !strcmp(nuwa_ark.activation, "AAAAAAAAAAAAAAAAAAAAAAAA"));
	preserved(file, plist_data_long, sizeof(plist_data_long));
	reset(); add_target(); file = make_existing("not a plist", 11);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(nuwa_ark.format == '?' && nuwa_ark.length == 11 &&
	    !nuwa_ark.build[0] && !nuwa_ark.product[0] && !nuwa_ark.activation[0]);
	preserved(file, "not a plist", 11);
	reset(); add_target(); file = make_existing("bplist00", 8);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(nuwa_ark.format == 'b' && nuwa_ark.length == 8);
	preserved(file, "bplist00", 8);
	reset(); add_target();
	memset(original, 'x', sizeof(original)); memcpy(original, "bplist00", 8);
	file = make_existing((const char *)original, 5000);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(nuwa_ark.action == 'd' && nuwa_ark.format == 'b' && nuwa_ark.length == 5000 &&
	    !strcmp(nuwa_ark.why, "p"));
	preserved(file, original, 5000);
	nuwa_ark_format(row, sizeof(row)); printf("ARK oversized drift: %s\n", row);
	assert(max_existing_read == NUWA_ARK_READ_LIMIT);
	assert(nameis == 2 && !mkdirs && !open_calls && !closes);
}
static void test_key_fields(void) {
	const unsigned char *good[] = { plist_data_good_xml, plist_data_good_bin };
	const size_t good_sizes[] = { sizeof(plist_data_good_xml), sizeof(plist_data_good_bin) };
	const unsigned char *missing[] = {
		plist_data_missing_1, plist_data_missing_2, plist_data_missing_3,
		plist_data_missing_4, plist_data_missing_5, plist_data_missing_6,
	};
	const size_t missing_sizes[] = {
		sizeof(plist_data_missing_1), sizeof(plist_data_missing_2), sizeof(plist_data_missing_3),
		sizeof(plist_data_missing_4), sizeof(plist_data_missing_5), sizeof(plist_data_missing_6),
	};
	const unsigned char *wrong[] = {
		plist_data_bad_state, plist_data_bad_brick, plist_data_bad_build,
		plist_data_bad_product, plist_data_bad_migration, plist_data_bad_presydro,
		plist_data_wrong_bool_type, plist_data_xml_bad_bool, plist_data_xml_bad_state,
	};
	const size_t wrong_sizes[] = {
		sizeof(plist_data_bad_state), sizeof(plist_data_bad_brick),
		sizeof(plist_data_bad_build), sizeof(plist_data_bad_product),
		sizeof(plist_data_bad_migration), sizeof(plist_data_bad_presydro),
		sizeof(plist_data_wrong_bool_type), sizeof(plist_data_xml_bad_bool),
		sizeof(plist_data_xml_bad_state),
	};
	const char *const wrong_why[] = { "v1", "v2", "v3", "v4", "v5", "v6", "v2", "v2", "v1" };
	char row[120];

	for (unsigned i = 0; i < 2; ++i) {
		reset(); add_target();
		vnode_t file = make_existing((const char *)good[i], good_sizes[i]);
		capture(); expect("ARK c=a u=12345678 act=exists");
		assert(nuwa_ark.extra_known && nuwa_ark.extra_count == 2 &&
		    !strcmp(nuwa_ark.extra, "X") && !nuwa_ark.why[0]);
		assert(file->size == good_sizes[i] && !memcmp(file->bytes, good[i], good_sizes[i]) &&
		    !open_calls && !writes && !truncates && !chowns && !chmods && !syncs);
		nuwa_ark_format(row, sizeof(row));
		printf("ARK fixture %s: %s\n", i ? "bplist exists" : "XML exists", row);
	}
	vnode_t file;
	for (unsigned i = 0; i < 2; ++i) {
		reset(); add_target();
		file = make_existing((const char *)good[i], good_sizes[i]);
		file->uid = 42;
		capture(); expect("ARK c=a u=12345678 act=attrs");
		assert(!writes && !truncates && chowns == 1 && chmods == 1 && syncs == 1 &&
		    file->size == good_sizes[i] && !memcmp(file->bytes, good[i], file->size));
	}
	nuwa_ark_format(row, sizeof(row)); printf("ARK fixture attrs: %s\n", row);

	for (unsigned i = 0; i < NUWA_ARK_KEY_COUNT; ++i) {
		char why[3];
		reset(); add_target(); file = make_existing((const char *)missing[i], missing_sizes[i]);
		capture(); expect("ARK c=a u=12345678 act=drift");
		snprintf(why, sizeof(why), "m%u", i + 1);
		assert(!strcmp(nuwa_ark.why, why) && nuwa_ark.extra_known &&
		    nuwa_ark.extra_count == 2 && !strcmp(nuwa_ark.extra, "X"));
		preserved(file, missing[i], missing_sizes[i]);
	}
	reset(); add_target(); file = make_existing((const char *)plist_data_xml_missing, sizeof(plist_data_xml_missing));
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "m4") && nuwa_ark.extra_count == 2);
	preserved(file, plist_data_xml_missing, sizeof(plist_data_xml_missing));
	nuwa_ark_format(row, sizeof(row)); printf("ARK fixture missing: %s\n", row);

	for (unsigned i = 0; i < sizeof(wrong) / sizeof(wrong[0]); ++i) {
		reset(); add_target(); file = make_existing((const char *)wrong[i], wrong_sizes[i]);
		capture(); expect("ARK c=a u=12345678 act=drift");
		assert(!strcmp(nuwa_ark.why, wrong_why[i]) && nuwa_ark.extra_count == 2 &&
		    !strcmp(nuwa_ark.extra, "X"));
		preserved(file, wrong[i], wrong_sizes[i]);
		if (i == 0) {
			nuwa_ark_format(row, sizeof(row));
			assert(strstr(row, "why=v1") && strstr(row, "ext=2") && strstr(row, "k=X"));
			assert(!strcmp(nuwa_ark.activation, "Unactivated"));
			printf("ARK fixture mismatch: %s\n", row);
		}
	}

	reset(); add_target();
	file = make_existing((const char *)plist_data_good_bin, sizeof(plist_data_good_bin));
	capture(); expect("ARK c=a u=12345678 act=exists");
	memcpy(file->bytes, plist_data_bad_state, sizeof(plist_data_bad_state));
	file->size = sizeof(plist_data_bad_state);
	restart(); capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "v1") && nuwa_ark.extra_count == 2 &&
	    !strcmp(nuwa_ark.extra, "X"));
	preserved(file, plist_data_bad_state, sizeof(plist_data_bad_state));
	nuwa_ark_format(row, sizeof(row)); printf("ARK daemon modification: %s\n", row);

	reset(); add_target(); file = make_existing("bplist00", 8);
	capture(); expect("ARK c=a u=12345678 act=drift");
	nuwa_ark_format(row, sizeof(row));
	assert(!nuwa_ark.extra_known && !strcmp(nuwa_ark.why, "p") &&
	    strstr(row, "ext=?") && strstr(row, "why=p"));
	preserved(file, "bplist00", 8);
	printf("ARK fixture malformed: %s\n", row);

	reset(); add_target();
	file = make_existing((const char *)plist_data_long_extra, sizeof(plist_data_long_extra));
	capture(); expect("ARK c=a u=12345678 act=exists");
	nuwa_ark_format(row, sizeof(row));
	assert(nuwa_ark.extra_count == 1 && !strcmp(nuwa_ark.extra, "abcdefghijkl") &&
	    strlen(row) <= 60 && !writes &&
	    !memcmp(file->bytes, plist_data_long_extra, sizeof(plist_data_long_extra)));
	printf("ARK fixture long key: %s\n", row);
	nuwa_ark.action = 'd';
	snprintf(nuwa_ark.why, sizeof(nuwa_ark.why), "v6");
	nuwa_ark_format(row, sizeof(row));
	assert(strlen(row) <= 60 && strstr(row, "act=drift") &&
	    strstr(row, "u=12345678") && strstr(row, "ext=1") &&
	    strstr(row, "why=v6") && strstr(row, "k=abcdefghijkl") &&
	    !strstr(row, "fmt="));

	static const char encoded[] =
	    "<?xml version=\"1.0\"?><plist><dict>"
	    "<key>-Activation&#x53;tate</key><string>Acti&#118;ated</string>"
	    "<key>-BrickState</key><false /><key>-BuildVersion</key><string>20H392</string>"
	    "<key>-ProductVersion</key><string>16.7.16</string>"
	    "<key>-DataMigrationCompleted</key><true/>"
	    "<key>-PreSydroDataMigrationCompleted</key><true/>"
	    "<key>X</key><array><dict><key>-ActivationState</key><string>other</string>"
	    "</dict></array></dict></plist>";
	reset(); add_target(); file = make_existing(encoded, sizeof(encoded) - 1);
	capture(); expect("ARK c=a u=12345678 act=exists");
	assert(nuwa_ark.extra_count == 1 && !strcmp(nuwa_ark.extra, "X") && !writes &&
	    !memcmp(file->bytes, encoded, sizeof(encoded) - 1));

	static const char cdata[] =
	    "<?xml version=\"1.0\"?><plist><dict>"
	    "<key>-ActivationState</key><string><![CDATA[Activated]]></string>"
	    "<key>-BrickState</key><false/><key>-BuildVersion</key><string>20H392</string>"
	    "<key>-ProductVersion</key><string>16.7.16</string>"
	    "<key>-DataMigrationCompleted</key><true/>"
	    "<key>-PreSydroDataMigrationCompleted</key><true/></dict></plist>";
	reset(); add_target(); file = make_existing(cdata, sizeof(cdata) - 1);
	capture(); expect("ARK c=a u=12345678 act=exists");
	assert(nuwa_ark.extra_count == 0 && !writes && !memcmp(file->bytes, cdata, sizeof(cdata) - 1));

	static const char duplicate[] =
	    "<?xml version=\"1.0\"?><plist><dict>"
	    "<key>-ActivationState</key><string>Activated</string>"
	    "<key>-ActivationState</key><string>Activated</string></dict></plist>";
	reset(); add_target(); file = make_existing(duplicate, sizeof(duplicate) - 1);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "p") && !nuwa_ark.extra_known);
	preserved(file, duplicate, sizeof(duplicate) - 1);

	static const char invalid_real[] =
	    "<?xml version=\"1.0\"?><plist><dict>"
	    "<key>-ActivationState</key><string>Activated</string>"
	    "<key>-BrickState</key><false/><key>-BuildVersion</key><string>20H392</string>"
	    "<key>-ProductVersion</key><string>16.7.16</string>"
	    "<key>-DataMigrationCompleted</key><true/>"
	    "<key>-PreSydroDataMigrationCompleted</key><true/>"
	    "<key>X</key><real>not a real</real></dict></plist>";
	reset(); add_target(); file = make_existing(invalid_real, sizeof(invalid_real) - 1);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "p") && !nuwa_ark.extra_known);
	preserved(file, invalid_real, sizeof(invalid_real) - 1);

	static const char invalid_integer[] =
	    "<?xml version=\"1.0\"?><plist><dict>"
	    "<key>-ActivationState</key><string>Activated</string>"
	    "<key>-BrickState</key><false/><key>-BuildVersion</key><string>20H392</string>"
	    "<key>-ProductVersion</key><string>16.7.16</string>"
	    "<key>-DataMigrationCompleted</key><true/>"
	    "<key>-PreSydroDataMigrationCompleted</key><true/>"
	    "<key>X</key><integer>not an integer</integer></dict></plist>";
	reset(); add_target(); file = make_existing(invalid_integer, sizeof(invalid_integer) - 1);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "p") && !nuwa_ark.extra_known);
	preserved(file, invalid_integer, sizeof(invalid_integer) - 1);

	static const char broken_extra[] =
	    "<?xml version=\"1.0\"?><plist><dict>"
	    "<key>-ActivationState</key><string>Activated</string>"
	    "<key>-BrickState</key><false/><key>-BuildVersion</key><string>20H392</string>"
	    "<key>-ProductVersion</key><string>16.7.16</string>"
	    "<key>-DataMigrationCompleted</key><true/>"
	    "<key>-PreSydroDataMigrationCompleted</key><true/>"
	    "<key>X</key><dict><key>missing value</key></dict></dict></plist>";
	reset(); add_target(); file = make_existing(broken_extra, sizeof(broken_extra) - 1);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "p") && !nuwa_ark.extra_known);
	preserved(file, broken_extra, sizeof(broken_extra) - 1);

	static const char nested[] =
	    "<?xml version=\"1.0\"?><plist><dict><key>outer</key><dict>"
	    "<key>-ActivationState</key><string>Activated</string>"
	    "<key>-BrickState</key><false/><key>-BuildVersion</key><string>20H392</string>"
	    "<key>-ProductVersion</key><string>16.7.16</string>"
	    "<key>-DataMigrationCompleted</key><true/>"
	    "<key>-PreSydroDataMigrationCompleted</key><true/></dict></dict></plist>";
	reset(); add_target(); file = make_existing(nested, sizeof(nested) - 1);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "m1") && nuwa_ark.extra_count == 1 &&
	    !strcmp(nuwa_ark.extra, "outer"));
	preserved(file, nested, sizeof(nested) - 1);
	puts("ARK keys: XML/bplist extras preserved; missing, value, boolean, parse and attrs self-checked");
}

static void test_xml_types(void) {
	static const char document[] =
	    "<?xml version=\"1.0\"?><plist><dict>"
	    "<key>-ActivationState</key>%s"
	    "<key>-BrickState</key>%s"
	    "<key>-BuildVersion</key>%s"
	    "<key>-ProductVersion</key><string>16.7.16</string>"
	    "<key>-DataMigrationCompleted</key><true/>"
	    "<key>-PreSydroDataMigrationCompleted</key><true/>%s</dict></plist>";
	static const struct {
		const char *name, *activation, *brick, *build, *extra, *why;
	} cases[] = {
		{ "normal", "<string>Activated</string>", "<false/>", "<string>20H392</string>", "", "" },
		{ "real extra", "<string>Activated</string>", "<false/>", "<string>20H392</string>",
		    "<key>X</key><real>not a real</real>", "p" },
		{ "real target", "<real>not a real</real>", "<false/>", "<string>20H392</string>", "", "p" },
		{ "integer target", "<string>Activated</string>", "<false/>", "<integer>20H392</integer>", "", "p" },
		{ "wrong type", "<string>Activated</string>", "<false/>", "<real>20</real>", "", "v3" },
		{ "wrong bool", "<string>Activated</string>", "<string>false</string>", "<string>20H392</string>", "", "v2" },
		{ "nonempty bool tag", "<string>Activated</string>", "<false></false>", "<string>20H392</string>", "", "v2" },
		{ "unclosed", "<string>Activated</string>", "<false/>", "<string>20H392", "", "p" },
		{ "unpaired key", "<string>Activated</string>", "<key>other</key><false/>", "<string>20H392</string>", "", "p" },
		{ "unknown extra", "<string>Activated</string>", "<false/>", "<string>20H392</string>",
		    "<key>X</key><unknown>value</unknown>", "p" },
		{ "bad data", "<string>Activated</string>", "<false/>", "<string>20H392</string>",
		    "<key>X</key><data>not base64!</data>", "p" },
		{ "bad date", "<string>Activated</string>", "<false/>", "<string>20H392</string>",
		    "<key>X</key><date>2025-02-29T12:34:56Z</date>", "p" },
		{ "bad entity", "<string>Activated</string>", "<false/>", "<string>20H392</string>",
		    "<key>X</key><string>&#0;</string>", "p" },
		{ "bad utf8", "<string>Activated</string>", "<false/>", "<string>20H392</string>",
		    "<key>X</key><string>\xc0\xaf</string>", "p" },
		{ "bad cdata", "<string>Activated</string>", "<false/>", "<string>20H392</string>",
		    "<key>X</key><string><![CDATA[\x01]]></string>", "p" },
		{ "supported extras", "<string>Activated</string>", "<false/>", "<string>20H392</string>",
		    "<key>X</key><real>-1.25e+3</real><key>Y</key><data> YWJj </data>"
		    "<key>Z</key><date>2024-02-29T12:34:56Z</date>", "" },
		{ "special real", "<string>Activated</string>", "<false/>", "<string>20H392</string>",
		    "<key>X</key><array><real>inf</real><real>nan</real><real>-Infinity</real></array>", "" },
	};
	char xml[2048], row[120];

	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
		int length = snprintf(xml, sizeof(xml), document, cases[i].activation,
		    cases[i].brick, cases[i].build, cases[i].extra);
		assert(length > 0 && (size_t)length < sizeof(xml));
		reset(); add_target();
		vnode_t file = make_existing(xml, (size_t)length);
		capture();
		expect(cases[i].why[0] ? "ARK c=a u=12345678 act=drift" :
		    "ARK c=a u=12345678 act=exists");
		assert(!strcmp(nuwa_ark.why, cases[i].why));
		if (cases[i].why[0]) {
			assert((cases[i].why[0] == 'p') == !nuwa_ark.extra_known);
		}
		preserved(file, xml, (size_t)length);
		nuwa_ark_format(row, sizeof(row));
		assert(strlen(row) <= 60);
		printf("ARK XML %s: %s\n", cases[i].name, row);
	}
	char invalid[2048];
	char *root_tag = strstr(xml, "<plist>");
	assert(root_tag);
	int length = snprintf(invalid, sizeof(invalid), "%.*s<plist bogus>%s",
	    (int)(root_tag - xml), xml, root_tag + strlen("<plist>"));
	assert(length > 0 && (size_t)length < sizeof(invalid));
	reset(); add_target(); vnode_t file = make_existing(invalid, (size_t)length);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "p") && !nuwa_ark.extra_known);
	preserved(file, invalid, (size_t)length);
	nuwa_ark_format(row, sizeof(row)); printf("ARK XML bad root tag: %s\n", row);

	const char invalid_decl[] = "<?xml bogus?><plist><dict/></plist>";
	reset(); add_target(); file = make_existing(invalid_decl, sizeof(invalid_decl) - 1);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "p") && !nuwa_ark.extra_known);
	preserved(file, invalid_decl, sizeof(invalid_decl) - 1);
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
	reset(); add_target(); vnode_t internal = make_internal();
	fail_write = 1; capture(); expect("ARK c=a u=12345678 act=err=5");
	vnode_t file = child(internal, NUWA_ARK_FILE);
	assert(file);
	assert(file->size == 0 && writes == 1 && !syncs && closes == 1);
	fail_write = 0; restart(); capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "p") && !file->size && writes == 1 &&
	    !truncates && open_calls == 1 && !syncs);

	reset(); add_target(); internal = make_internal();
	short_write = 1; capture(); expect("ARK c=a u=12345678 act=err=5");
	file = child(internal, NUWA_ARK_FILE);
	assert(file && file->size == sizeof(nuwa_ark_xml) - 2 &&
	    file->uid == 501 && file->gid == 501 && file->mode == 0600);
	short_write = 0; restart(); capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "p") && file->size == sizeof(nuwa_ark_xml) - 2 &&
	    !memcmp(file->bytes, nuwa_ark_xml, file->size) && writes == 1 && !truncates);

	reset(); add_target(); make_internal(); fail_open = 1;
	capture(); expect("ARK c=a u=12345678 act=err=13"); assert(!writes && !closes);
	reset(); add_target(); make_internal(); fail_sync = 1;
	capture(); expect("ARK c=a u=12345678 act=err=5"); assert(writes == 1 && syncs == 1 && closes == 1);
	reset(); add_target(); make_internal(); fail_close = 1;
	capture(); expect("ARK c=a u=12345678 act=err=5"); assert(writes == 1 && syncs == 1 && closes == 1);
	reset(); add_target(); make_internal(); bad_new_attrs = 1;
	capture(); expect("ARK c=a u=12345678 act=created");
	file = child(internal_dir(), NUWA_ARK_FILE);
	assert(file->uid == 501 && file->gid == 501 && file->mode == 0600 &&
	    writes == 1 && chowns == 1 && chmods == 1 && closes == 1);
	puts("ARK failed creation: subsequent partial file remains drift, with no retry write");
}
static void test_file_attrs(void) {
	vnode_t file;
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

	reset(); add_target(); file = make_existing(nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1);
	file->uid = 42; fail_attr_verify = 1;
	capture(); expect("ARK c=a u=12345678 act=err=5");
	assert(!writes && !truncates && chowns == 1 && chmods == 1 && !syncs && !closes &&
	    file->size == sizeof(nuwa_ark_xml) - 1 && !memcmp(file->bytes, nuwa_ark_xml, file->size));
}

static void test_force_migration(void) {
	assert(sizeof(fixture_legacy) - 1 == 279);
#if NUWA_ARK_FORCE_MIGRATE
	assert(sizeof(fixture_legacy) == sizeof(nuwa_ark_legacy_xml) &&
	    !memcmp(fixture_legacy, nuwa_ark_legacy_xml, sizeof(fixture_legacy)));
	reset(); add_target();
	vnode_t file = make_existing(fixture_legacy, sizeof(fixture_legacy) - 1);
	capture(); expect("ARK c=a u=12345678 act=migrated");
	assert(file->size == sizeof(nuwa_ark_xml) - 1 &&
	    !memcmp(file->bytes, nuwa_ark_xml, file->size) &&
	    existing_reads == 2 && writes == 1 && truncates == 1 &&
	    chowns == 1 && chmods == 1 && syncs == 1);

	reset(); add_target();
	file = make_existing(fixture_legacy, sizeof(fixture_legacy) - 1);
	file->bytes[0] ^= 1;
	unsigned char changed[sizeof(fixture_legacy) - 1];
	memcpy(changed, file->bytes, sizeof(changed));
	capture(); expect("ARK c=a u=12345678 act=drift");
	preserved(file, changed, sizeof(changed)); assert(!open_calls);

	reset(); add_target(); make_internal(); race_after_enoent = 1;
	race_content = fixture_legacy; race_size = sizeof(fixture_legacy) - 1;
	capture(); expect("ARK c=a u=12345678 act=drift");
	file = child(internal_dir(), NUWA_ARK_FILE);
	assert(file && open_calls == 1 && existing_lookups == 2);
	preserved(file, fixture_legacy, sizeof(fixture_legacy) - 1);

	for (int compound = 0; compound <= 1; ++compound) {
		reset(); add_target(); file = make_existing(fixture_legacy, sizeof(fixture_legacy) - 1);
		swap_on_open = 1; compound_open = compound;
		capture(); expect("ARK c=a u=12345678 act=err=11");
		vnode_t replacement = child(internal_dir(), NUWA_ARK_FILE);
		assert(!file->exists && replacement && replacement != file);
		preserved(file, fixture_legacy, sizeof(fixture_legacy) - 1);
		assert(replacement->size == 3 && !memcmp(replacement->bytes, "new", 3) && closes == 1);
	}
	reset(); add_target(); file = make_existing(fixture_legacy, sizeof(fixture_legacy) - 1);
	modify_on_open = 1;
	capture(); expect("ARK c=a u=12345678 act=err=11");
	memcpy(changed, fixture_legacy, sizeof(changed)); changed[0] ^= 1;
	preserved(file, changed, sizeof(changed)); assert(existing_reads == 2 && closes == 1);

	reset(); add_target(); file = make_existing(fixture_legacy, sizeof(fixture_legacy) - 1);
	fail_truncate = 1; capture(); expect("ARK c=a u=12345678 act=err=5");
	assert(truncates == 1 && !writes && closes == 1 &&
	    file->size == sizeof(fixture_legacy) - 1 &&
	    !memcmp(file->bytes, fixture_legacy, file->size));
	puts("ARK forced migration: exact legacy only; EEXIST, identity and reread gates self-checked");
#else
	reset(); add_target();
	vnode_t file = make_existing(fixture_legacy, sizeof(fixture_legacy) - 1);
	capture(); expect("ARK c=a u=12345678 act=drift");
	assert(!strcmp(nuwa_ark.why, "m1"));
	preserved(file, fixture_legacy, sizeof(fixture_legacy) - 1);
	assert(nuwa_ark_write(internal_dir(), file, &nodes) == EINVAL && !open_calls);
	preserved(file, fixture_legacy, sizeof(fixture_legacy) - 1);
	puts("ARK forced migration: default disabled; known legacy remains byte-identical");
#endif
}

static void test_width(void) {
	char row[120], small[20];
	reset(); add_target(); capture();
	const char actions[] = { 'c', 'e', 'a', 'd'
#if NUWA_ARK_FORCE_MIGRATE
		, 'm'
#endif
	};
	for (unsigned i = 0; i <= sizeof(actions); ++i) {
		nuwa_ark.error = i == sizeof(actions) ? INT_MAX : 0;
		nuwa_ark.action = i < sizeof(actions) ? actions[i] : 'n';
		nuwa_ark_format(row, sizeof(row));
		assert(strlen(row) <= NUWA_ARK_ROW_LIMIT);
		nuwa_ark_format(small, sizeof(small));
		assert(strlen(small) == sizeof(small) - 1 && !strncmp(small, "ARK act=", 8));
	}
	nuwa_ark.error = 0; nuwa_ark.action = 'd'; nuwa_ark.length_valid = 1;
	nuwa_ark.format = 'b'; nuwa_ark.length = 412;
	strcpy(nuwa_ark.build, "20H392"); strcpy(nuwa_ark.product, "16.7.16");
	strcpy(nuwa_ark.activation, "Activated");
	nuwa_ark_format(row, sizeof(row));
	assert(strstr(row, "act=drift") && strstr(row, "fmt=b") && strstr(row, "len=412"));
	assert(strlen(row) <= 60 && !strstr(row, "pv=") && !strstr(row, "as="));
	puts(row);
	nuwa_ark.error = EIO;
	nuwa_ark_format(row, sizeof(row));
	assert(strstr(row, "act=err=5") && strstr(row, "fmt=b") && strstr(row, "len=412"));
	nuwa_ark.length = UINT64_MAX; nuwa_ark.error = INT_MAX;
	nuwa_ark_format(row, sizeof(row));
	assert(strlen(row) <= 60 && strstr(row, "act=err=") &&
	    strstr(row, "u=12345678") && strstr(row, "ext=?"));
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
	(void)nuwa_container_capture; (void)vnode_setsize;
	test_empty_and_match(); test_existing(); test_values(); test_key_fields(); test_xml_types(); test_failures();
	test_write_failures(); test_file_attrs(); test_force_migration(); test_width();
	puts("ARK actual VFS fixture: exclusive create, readonly drift, attribute healing, races and refs self-checked");
	return 0;
}
