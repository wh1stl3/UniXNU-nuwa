// SPDX-License-Identifier: BSD-2-Clause-Patent
/* Included by nuwa_data_mount.c after the XNU VFS headers. */
#ifndef NUWA_CONTAINER_SNAPSHOT_H
#define NUWA_CONTAINER_SNAPSHOT_H

#define NUWA_SG_COUNT 34u
#define NUWA_SG_PARENT "/private/var/containers/Shared/SystemGroup"
#define NUWA_SG_PREFIX NUWA_SG_PARENT "/systemgroup.com.apple."
#define NUWA_SG_LEAF_PREFIX "systemgroup.com.apple."
#define NUWA_SG_MOBILE 22u
#define NUWA_SGD_LIMIT 128u
#define NUWA_SGD_BUF 2048u

/* The order is the 2026-11-22 SystemGroup seed inventory, not an MCM ABI. */
static const char *const nuwa_sg_suffix[NUWA_SG_COUNT] = {
	"AssetCacheServices.diskCache", "DeviceActivity", "ReportMemoryException",
	"WiFiAssist", "appstored", "bluetooth", "cfpreferences.managed",
	"configurationprofiles", "coreanalytics", "dt.previews", "geod",
	"icloud.findmydevice.managed", "icloud.ifccd",
	"icloud.searchpartyd.sharedsettings", "installcoordinationd",
	"logd_helper.FTABHarvest", "lsd", "lsd.iconscache", "lskdrl",
	"media.books.managed", "media.shared.books", "mobile.installationhelperlogs",
	"mobileactivationd", "mobilegestaltcache", "mobilestorageproxy",
	"nearbyd.datastore", "nsurlstoragedresources", "ondemandresources",
	"osanalytics", "pisco.suinfo", "powerlog", "regulatory_images",
	"sharedpclogging", "userimagecache",
};
static const char nuwa_sg_ids[] = "0123456789abcdefghijklmnopqrstuvwx";

struct nuwa_sg_item {
	int error;                 /* lookup errno; zero means lookup succeeded */
	int attr_error;            /* getattr/unsupported attributes, separately */
	uint32_t uid, gid, mode;
};

struct nuwa_sgd_result {
	int error;
	unsigned total, extra, truncated, budget_used;
	uint32_t uid, gid, mode;
	char example[13];
};

struct nuwa_sg_item nuwa_sg_items[NUWA_SG_COUNT];
static struct nuwa_sgd_result nuwa_sgd;
static int nuwa_sgt_value = -1;
static int nuwa_sgt_error;
static unsigned nuwa_sg_hits;
static uint32_t nuwa_container_claim;
/* The release store publishes the immutable results, including all 34 items. */
volatile uint32_t nuwa_container_ready;
unsigned nuwa_container_snapshot_row(unsigned, char [120]);

static int
nuwa_sg_attrs(vnode_t vp, vfs_context_t ctx, uint32_t *uid, uint32_t *gid, uint32_t *mode)
{
	struct vnode_attr va;
	int error;

	VATTR_INIT(&va);
	VATTR_WANTED(&va, va_uid);
	VATTR_WANTED(&va, va_gid);
	VATTR_WANTED(&va, va_mode);
	error = vnode_getattr(vp, &va, ctx);
	if (error) {
		return error;
	}
	if (!VATTR_IS_SUPPORTED(&va, va_uid) || !VATTR_IS_SUPPORTED(&va, va_gid) ||
	    !VATTR_IS_SUPPORTED(&va, va_mode)) {
		return ENOTSUP;
	}
	*uid = (uint32_t)va.va_uid;
	*gid = (uint32_t)va.va_gid;
	*mode = (uint32_t)va.va_mode;
	return 0;
}

static int
nuwa_sg_seed_name(const char *name)
{
	const size_t prefix = sizeof(NUWA_SG_LEAF_PREFIX) - 1;

	if (strncmp(name, NUWA_SG_LEAF_PREFIX, prefix)) {
		return 0;
	}
	for (unsigned i = 0; i < NUWA_SG_COUNT; ++i) {
		if (!strcmp(name + prefix, nuwa_sg_suffix[i])) {
			return 1;
		}
	}
	return 0;
}

/* root is borrowed: every component obtained here has its own matching put. */
static int
nuwa_container_parent(vnode_t root, vfs_context_t ctx, const char *const *components,
    size_t count, vnode_t *out)
{
	vnode_t parent = root;
	mount_t mp = vnode_mount(root);
	int error = 0, owned = 0;

	*out = NULLVP;
	if (vnode_vtype(root) != VDIR) {
		return ENOTDIR;
	}
	for (size_t i = 0; i < count; ++i) {
		vnode_t child = NULLVP;
		error = vnode_lookupat(components[i], VNODE_LOOKUP_NOFOLLOW, &child, ctx, parent);
		if (error) {
			break;
		}
		if (owned) {
			vnode_put(parent);
		}
		parent = child;
		owned = 1;
		if (vnode_vtype(parent) != VDIR) {
			error = ENOTDIR;
			break;
		}
		if (vnode_mount(parent) != mp) {
			error = EXDEV;
			break;
		}
	}
	if (error) {
		if (owned) {
			vnode_put(parent);
		}
		return error;
	}
	*out = parent;
	return 0;
}

static int
nuwa_sgd_parent(vnode_t root, vfs_context_t ctx, vnode_t *out)
{
	static const char *const components[] = { "containers", "Shared", "SystemGroup" };
	return nuwa_container_parent(root, ctx, components,
	    sizeof(components) / sizeof(components[0]), out);
}

/* A DT_UNKNOWN record is resolved without following its link; another mount is rejected. */
static int
nuwa_sgd_isdir(vnode_t parent, const char *name, unsigned type, vfs_context_t ctx, int *isdir)
{
	vnode_t vp = NULLVP;
	int error;

	*isdir = type == DT_DIR;
	if (type != DT_UNKNOWN) {
		return 0;
	}
	error = vnode_lookupat(name, VNODE_LOOKUP_NOFOLLOW, &vp, ctx, parent);
	if (error) {
		return error;
	}
	if (vnode_mount(vp) != vnode_mount(parent)) {
		error = EXDEV;
	} else {
		*isdir = vnode_vtype(vp) == VDIR;
	}
	vnode_put(vp);
	return error;
}

typedef void (*nuwa_dir_visitor)(vnode_t, const char *, size_t, int, vfs_context_t,
    void *);

static void
nuwa_sgd_visit(vnode_t parent, const char *name, size_t length, int isdir,
    vfs_context_t ctx, void *unused)
{
	(void)unused;
	nuwa_sgd.total += (unsigned)isdir;
	if (!nuwa_sg_seed_name(name)) {
		++nuwa_sgd.extra;
		if (!nuwa_sgd.example[0]) {
			unsigned i = 0;
			while (i < 12 && i < length) {
				unsigned char c = (unsigned char)name[i];
				nuwa_sgd.example[i++] = c >= 33 && c <= 126 ? (char)c : '?';
			}
			nuwa_sgd.example[i] = 0;
		}
	}
#ifdef NUWA_UCRT_VISIT
	NUWA_UCRT_VISIT(parent, name, length, isdir, ctx);
#else
	(void)parent;
	(void)ctx;
#endif
}

static int
nuwa_dir_records(vnode_t parent, vfs_context_t ctx, const char *buf, size_t bytes,
    unsigned *processed, int eof, unsigned limit, nuwa_dir_visitor visit, void *arg,
    unsigned *truncated)
{
	size_t at = 0;
	const size_t head = __builtin_offsetof(struct dirent, d_name);

	while (at < bytes && *processed < limit) {
		__typeof__(((struct dirent *)0)->d_ino) ino;
		__typeof__(((struct dirent *)0)->d_reclen) reclen;
		__typeof__(((struct dirent *)0)->d_namlen) namlen;
		__typeof__(((struct dirent *)0)->d_type) type;
		const char *name;
		size_t step, length;
		int isdir, error;

		if (bytes - at < head) {
			return EIO;
		}
		/* A four-byte dirent step need not align the next 64-bit inode. */
		memcpy(&ino, buf + at + __builtin_offsetof(struct dirent, d_ino), sizeof(ino));
		memcpy(&reclen, buf + at + __builtin_offsetof(struct dirent, d_reclen), sizeof(reclen));
		memcpy(&namlen, buf + at + __builtin_offsetof(struct dirent, d_namlen), sizeof(namlen));
		memcpy(&type, buf + at + __builtin_offsetof(struct dirent, d_type), sizeof(type));
		name = buf + at + head;
		step = reclen;
		length = namlen;
		if (step < head + 1 || (step & 3u) || step > bytes - at ||
		    length == 0 || length >= sizeof(((struct dirent *)0)->d_name) ||
		    length + 1 > step - head || name[length] != 0 ||
		    memchr(name, 0, length) || memchr(name, '/', length)) {
			return EIO;
		}
		++*processed;
		at += step;
		if (*processed == limit && (at < bytes || !eof)) {
			*truncated = 1;
		}
		if (!ino || !strcmp(name, ".") || !strcmp(name, "..")) {
			continue;
		}
		error = nuwa_sgd_isdir(parent, name, type, ctx, &isdir);
		if (error) {
			return error;
		}
		visit(parent, name, length, isdir, ctx, arg);
	}
	return 0;
}

static int
nuwa_dir_scan(vnode_t parent, vfs_context_t ctx, unsigned limit,
    nuwa_dir_visitor visit, void *arg, unsigned *processed, unsigned *truncated)
{
	union { uint64_t align; char data[NUWA_SGD_BUF]; } buffer;
	UIO_STACKBUF(uio_buffer, 1);
	uio_t uio = NULL;
	off_t offset = 0;
	int error, eof = 0;

	uio = uio_createwithbuffer(1, 0, UIO_SYSSPACE, UIO_READ,
	    &uio_buffer[0], sizeof(uio_buffer));
	if (!uio) {
		error = ENOMEM;
		goto done;
	}
	while (!eof && *processed < limit) {
		int nentries = 0;
		user_ssize_t resid;
		size_t bytes;

		uio_reset(uio, offset, UIO_SYSSPACE, UIO_READ);
		error = uio_addiov(uio, CAST_USER_ADDR_T(buffer.data), sizeof(buffer.data));
		if (error) {
			break;
		}
		error = VNOP_READDIR(parent, uio, 0, &eof, &nentries, ctx);
		if (error) {
			break;
		}
		resid = uio_resid(uio);
		if (resid < 0 || (size_t)resid > sizeof(buffer.data)) {
			error = EIO;
			break;
		}
		bytes = sizeof(buffer.data) - (size_t)resid;
		if ((!bytes && !eof) || (!eof && uio_offset(uio) == offset)) {
			error = EIO;
			break;
		}
		offset = uio_offset(uio);
		error = nuwa_dir_records(parent, ctx, buffer.data, bytes, processed, eof,
		    limit, visit, arg, truncated);
		if (error) {
			break;
		}
	}
done:
	if (uio) {
		uio_free(uio);
	}
	return error;
}

static void
nuwa_sgd_capture(vnode_t root, vfs_context_t ctx)
{
	vnode_t parent = NULLVP;
	int error = nuwa_sgd_parent(root, ctx, &parent);

	if (!error) {
		error = nuwa_sg_attrs(parent, ctx, &nuwa_sgd.uid, &nuwa_sgd.gid,
		    &nuwa_sgd.mode);
	}
	if (!error) {
		error = nuwa_dir_scan(parent, ctx, NUWA_SGD_LIMIT, nuwa_sgd_visit, NULL,
		    &nuwa_sgd.budget_used, &nuwa_sgd.truncated);
	}
	if (parent) {
		vnode_put(parent);
	}
	nuwa_sgd.error = error;
}

/* The mountpoint is still held and its APFS/device/direction already verified. */
static void
nuwa_container_capture(vnode_t root)
{
	vfs_context_t ctx = vfs_context_kernel();
	mount_t mp = vnode_mount(root);
	uint32_t expected = 0;
	char path[256];

	if (!__atomic_compare_exchange_n(&nuwa_container_claim, &expected, 1, 0,
	    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
		return;
	}
	for (unsigned i = 0; i < NUWA_SG_COUNT; ++i) {
		struct nuwa_sg_item *item = &nuwa_sg_items[i];
		vnode_t vp = NULLVP;

		snprintf(path, sizeof(path), "%s%s", NUWA_SG_PREFIX, nuwa_sg_suffix[i]);
		item->error = vnode_lookup(path, VNODE_LOOKUP_NOFOLLOW, &vp, ctx);
		if (!item->error && vnode_mount(vp) != mp) {
			item->error = EXDEV;
		}
		if (!item->error) {
			++nuwa_sg_hits;
			item->attr_error = nuwa_sg_attrs(vp, ctx, &item->uid, &item->gid, &item->mode);
			if (item->attr_error) {
				printf("nuwa: SGM %c attr_err=%d\n", nuwa_sg_ids[i], item->attr_error);
			} else {
				printf("nuwa: SGM %c u=%u:%u/%04o\n", nuwa_sg_ids[i],
				    item->uid, item->gid, item->mode);
			}
		} else {
			printf("nuwa: SGM %c err=%d\n", nuwa_sg_ids[i], item->error);
		}
		if (vp) {
			vnode_put(vp);
		}
	}
	if (!nuwa_sg_items[NUWA_SG_MOBILE].error) {
		vnode_t vp = NULLVP;
		snprintf(path, sizeof(path), "%s%s/Library/ucrt",
		    NUWA_SG_PREFIX, nuwa_sg_suffix[NUWA_SG_MOBILE]);
		nuwa_sgt_error = vnode_lookup(path, VNODE_LOOKUP_NOFOLLOW, &vp, ctx);
		if (!nuwa_sgt_error && vnode_mount(vp) != mp) {
			nuwa_sgt_error = EXDEV;
		}
		if (!nuwa_sgt_error) {
			nuwa_sgt_value = 1;
		} else if (nuwa_sgt_error == ENOENT) {
			nuwa_sgt_value = 0;
			nuwa_sgt_error = 0;
		}
		if (vp) {
			vnode_put(vp);
		}
	} else if (nuwa_sg_items[NUWA_SG_MOBILE].error != ENOENT) {
		nuwa_sgt_error = nuwa_sg_items[NUWA_SG_MOBILE].error;
	}
	nuwa_sgd_capture(root, ctx);
#ifdef NUWA_UCRT_FINISH
	NUWA_UCRT_FINISH(ctx, nuwa_sgd.error, nuwa_sgd.truncated,
	    &nuwa_sgd.budget_used, NUWA_SGD_LIMIT);
#endif
#ifdef NUWA_ARK_CAPTURE
	NUWA_ARK_CAPTURE(root, ctx);
#endif
#ifdef NUWA_CRASH_CAPTURE
	NUWA_CRASH_CAPTURE(root, ctx);
#endif
	__atomic_store_n(&nuwa_container_ready, 1, __ATOMIC_RELEASE);
}

/* Four indexed cached rows; never enters VFS from the renderer. */
unsigned
nuwa_container_snapshot_row(unsigned index, char row[120])
{
	unsigned misses = 0, shown = 0;
	size_t used;

	if (index >= 4 || !__atomic_load_n(&nuwa_container_ready, __ATOMIC_ACQUIRE)) {
		return 0;
	}
	if (index == 0) {
		snprintf(row, 120, "SGM hit=%u/34", nuwa_sg_hits);
		return 1;
	}
	if (index == 2) {
		if (nuwa_sgt_error) {
			snprintf(row, 120, "SGT err=%d", nuwa_sgt_error);
		} else {
			snprintf(row, 120, "SGT ucrt=%c",
			    nuwa_sgt_value < 0 ? '-' : nuwa_sgt_value ? '1' : '0');
		}
		return 1;
	}
	if (index == 3) {
		if (nuwa_sgd.error) {
			snprintf(row, 120, "SGD err=%d", nuwa_sgd.error);
		} else {
			snprintf(row, 120, "SGD tot=%u%s ext=%u u=%u:%u/%04o ex=%s",
			    nuwa_sgd.total, nuwa_sgd.truncated ? "+" : "", nuwa_sgd.extra,
			    nuwa_sgd.uid, nuwa_sgd.gid, nuwa_sgd.mode,
			    nuwa_sgd.example[0] ? nuwa_sgd.example : "-");
		}
		return 1;
	}
	used = (size_t)snprintf(row, 120, "miss");
	for (unsigned i = 0; i < NUWA_SG_COUNT; ++i) {
		if (!nuwa_sg_items[i].error) {
			continue;
		}
		++misses;
		if (shown < 4) {
			used += (size_t)snprintf(row + used, 120 - used, " %c=%d",
			    nuwa_sg_ids[i], nuwa_sg_items[i].error);
			++shown;
		}
	}
	if (!misses) {
		snprintf(row + used, 120 - used, " -");
	} else if (misses > shown) {
		snprintf(row + used, 120 - used, " +%u", misses - shown);
	}
	return 1;
}
#endif
