// SPDX-License-Identifier: BSD-2-Clause-Patent
/* Included by nuwa_data_mount.c after the XNU VFS headers. */
#ifndef NUWA_CONTAINER_UCRT_H
#define NUWA_CONTAINER_UCRT_H

#define NUWA_UCRT_METADATA ".com.apple.mobile_container_manager.metadata.plist"
#define NUWA_UCRT_ID "systemgroup.com.apple.mobileactivationd"
#define NUWA_UCRT_MAX_PLIST 4096u

#include "NuwaContainerBplist.h"

static int
nuwa_ucrt_plist_match(const char *bytes, size_t size, int *matched)
{
	return nuwa_bp_plist_match(bytes, size, NUWA_UCRT_ID, matched);
}

struct nuwa_ucrt_result {
	unsigned readable, matches;
	int error, reverify;
	char uuid[9];
	char action;
	vnode_t target;
	mount_t target_mount;
};

static struct nuwa_ucrt_result nuwa_ucrt;
/* The enclosing snapshot's one-shot claim serializes this buffer and result. */
static char nuwa_ucrt_bytes[NUWA_UCRT_MAX_PLIST];

static int
nuwa_ucrt_uuid(const char *name, size_t length)
{
	if (length != 36) {
		return 0;
	}
	for (unsigned i = 0; i < 36; ++i) {
		unsigned char c = (unsigned char)name[i];
		if (i == 8 || i == 13 || i == 18 || i == 23) {
			if (c != '-') {
				return 0;
			}
		} else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
		    (c >= 'A' && c <= 'F'))) {
			return 0;
		}
	}
	return 1;
}

static void
nuwa_ucrt_error(int error)
{
	if (error && !nuwa_ucrt.error) {
		nuwa_ucrt.error = error;
	}
}

static int
nuwa_ucrt_check_tree(vnode_t uuid, vfs_context_t ctx)
{
	static const char *const children[] = { "ucrt", "dcrt", "internal" };
	vnode_t library = NULLVP, child = NULLVP;
	int error;

	error = vnode_lookupat("Library", VNODE_LOOKUP_NOFOLLOW, &library, ctx, uuid);
	if (error) {
		if (library) {
			vnode_put(library);
		}
		return error;
	}
	if (vnode_mount(library) != vnode_mount(uuid)) {
		error = EXDEV;
	} else if (vnode_vtype(library) != VDIR) {
		error = ENOTDIR;
	}
	for (unsigned i = 0; !error && i < sizeof(children) / sizeof(children[0]); ++i) {
		error = vnode_lookupat(children[i], VNODE_LOOKUP_NOFOLLOW, &child, ctx, library);
		if (!error && vnode_mount(child) != vnode_mount(uuid)) {
			error = EXDEV;
		} else if (!error && vnode_vtype(child) != VDIR) {
			error = ENOTDIR;
		}
		if (child) {
			vnode_put(child);
			child = NULLVP;
		}
	}
	vnode_put(library);
	return error;
}

/* The scan and the single pre-create check use the same bounded read. */
static int
nuwa_ucrt_read_metadata(vnode_t uuid, vfs_context_t ctx, int *matched, int scan,
    const char *identifier)
{
	struct vnode_attr va;
	vnode_t plist = NULLVP;
	int error, resid = 0;

	*matched = 0;
	error = vnode_lookupat(NUWA_UCRT_METADATA, VNODE_LOOKUP_NOFOLLOW, &plist, ctx, uuid);
	if (error) {
		goto done;
	}
	if (vnode_mount(plist) != vnode_mount(uuid)) {
		error = EXDEV;
		goto done;
	}
	if (vnode_vtype(plist) != VREG) {
		error = EINVAL;
		goto done;
	}
	VATTR_INIT(&va);
	VATTR_WANTED(&va, va_data_size);
	error = vnode_getattr(plist, &va, ctx);
	if (error) {
		goto done;
	}
	if (!VATTR_IS_SUPPORTED(&va, va_data_size)) {
		error = ENOTSUP;
		goto done;
	}
	if (!va.va_data_size || va.va_data_size > NUWA_UCRT_MAX_PLIST) {
		error = va.va_data_size ? EFBIG : EINVAL;
		goto done;
	}
	error = vn_rdwr(UIO_READ, plist, nuwa_ucrt_bytes, (int)va.va_data_size, 0,
	    UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid, PROC_NULL);
	if (error || resid) {
		if (!error) {
			error = EIO;
		}
		goto done;
	}
	if (scan) {
		++nuwa_ucrt.readable;
	}
	if (identifier) {
		error = nuwa_bp_plist_match(nuwa_ucrt_bytes, (size_t)va.va_data_size,
		    identifier, matched);
	} else {
		error = nuwa_ucrt_plist_match(nuwa_ucrt_bytes, (size_t)va.va_data_size, matched);
	}
done:
	if (plist) {
		vnode_put(plist);
	}
	return error;
}

static void
nuwa_ucrt_find_visit(struct nuwa_ucrt_result *result, const char *identifier,
    vnode_t parent, const char *name, size_t length, int isdir, vfs_context_t ctx)
{
	vnode_t uuid = NULLVP;
	int error = 0, matched = 0;

	if (result == &nuwa_ucrt &&
	    (!strncmp(name, "systemgroup.", sizeof("systemgroup.") - 1) ||
	    !isdir || !nuwa_ucrt_uuid(name, length))) {
		return;
	}
	error = vnode_lookupat(name, VNODE_LOOKUP_NOFOLLOW, &uuid, ctx, parent);
	if (error) {
		goto done;
	}
	if (result != &nuwa_ucrt && vnode_vtype(uuid) != VDIR) {
		goto done;
	}
	if (vnode_mount(uuid) != vnode_mount(parent)) {
		error = EXDEV;
		goto done;
	}
	if (vnode_vtype(uuid) != VDIR) {
		error = ENOTDIR;
		goto done;
	}
	error = nuwa_ucrt_read_metadata(uuid, ctx, &matched, result == &nuwa_ucrt,
	    identifier);
	if (error || !matched) {
		goto done;
	}
	if (!nuwa_ucrt_uuid(name, length)) {
		error = EINVAL;
		goto done;
	}
	++result->matches;
	if (result->matches == 1) {
		memcpy(result->uuid, name, 8);
		result->uuid[8] = 0;
		result->target = uuid;
		result->target_mount = vnode_mount(uuid);
		uuid = NULLVP;
	} else {
		error = EEXIST;
	}
done:
	if (error && !result->error) {
		result->error = error;
	}
	if (uuid) {
		vnode_put(uuid);
	}
}

/* Called for validated SGD records, using the same bounded readdir pass. */
static void
nuwa_ucrt_visit(vnode_t parent, const char *name, size_t length, int isdir,
    vfs_context_t ctx)
{
	nuwa_ucrt_find_visit(&nuwa_ucrt, NULL, parent, name, length, isdir, ctx);
}

/* Only after the complete scan may the unique held vnode be inspected. */
static void
nuwa_ucrt_finish(vfs_context_t ctx, int scan_error, unsigned truncated,
    unsigned *budget_used, unsigned budget_limit)
{
	int error = 0, matched = 0;

	nuwa_ucrt_error(scan_error);
	if (truncated) {
		nuwa_ucrt_error(EOVERFLOW);
	}
	if (nuwa_ucrt.matches == 1 && !nuwa_ucrt.error) {
		if (vnode_mount(nuwa_ucrt.target) != nuwa_ucrt.target_mount) {
			error = EXDEV;
		} else if (vnode_vtype(nuwa_ucrt.target) != VDIR) {
			error = ENOTDIR;
		} else if (*budget_used >= budget_limit) {
			error = EOVERFLOW;
		} else {
			/* Count this attempt against the same budget as readdir records. */
			++*budget_used;
			error = nuwa_ucrt_read_metadata(nuwa_ucrt.target, ctx, &matched, 0, NULL);
		}
		if (error || !matched) {
			nuwa_ucrt.reverify = error ? error : -1;
			nuwa_ucrt_error(error ? error : EINVAL);
		} else {
			error = nuwa_ucrt_check_tree(nuwa_ucrt.target, ctx);
			if (!error) {
				nuwa_ucrt.action = 'o';
			}
			nuwa_ucrt_error(error);
		}
	}
	if (nuwa_ucrt.target) {
		vnode_put(nuwa_ucrt.target);
		nuwa_ucrt.target = NULLVP;
	}
}

static void
nuwa_ucrt_format(char *row, size_t size, unsigned extra, unsigned truncated)
{
	if (nuwa_ucrt.reverify < 0) {
		snprintf(row, size, "UCRT uuid=%s reverify=mismatch act=-", nuwa_ucrt.uuid);
	} else if (nuwa_ucrt.reverify > 0) {
		snprintf(row, size, "UCRT uuid=%s reverify=%d act=-", nuwa_ucrt.uuid,
		    nuwa_ucrt.reverify);
	} else if (nuwa_ucrt.uuid[0]) {
		snprintf(row, size, "UCRT uuid=%s plist=%u/%u%s act=%s err=%d",
		    nuwa_ucrt.uuid, nuwa_ucrt.readable, extra, truncated ? "+" : "",
		    nuwa_ucrt.action == 'm' ? "mk" : nuwa_ucrt.action == 'o' ? "ok" : "-",
		    nuwa_ucrt.error);
	} else if (nuwa_ucrt.error) {
		snprintf(row, size, "UCRT uuid=NONE plist=%u/%u%s err=%d",
		    nuwa_ucrt.readable, extra, truncated ? "+" : "", nuwa_ucrt.error);
	} else {
		snprintf(row, size, "UCRT uuid=NONE plist=%u/%u%s",
		    nuwa_ucrt.readable, extra, truncated ? "+" : "");
	}
}
#endif
