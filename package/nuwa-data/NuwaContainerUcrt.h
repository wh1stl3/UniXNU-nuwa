// SPDX-License-Identifier: BSD-2-Clause-Patent
/* Included by nuwa_data_mount.c after the XNU VFS headers. */
#ifndef NUWA_CONTAINER_UCRT_H
#define NUWA_CONTAINER_UCRT_H

#define NUWA_UCRT_METADATA ".com.apple.mobile_container_manager.metadata.plist"
#define NUWA_UCRT_ID "systemgroup.com.apple.mobileactivationd"
#define NUWA_UCRT_MAX_PLIST 4096u

#include "NuwaContainerBplist.h"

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

/*
 * One-component mkdir anchored at a held directory.  This follows xnu-8796's
 * mkdir1at namei/authorization/vn_create sequence, without pathname re-walks
 * from / or changes to an existing vnode.  Caller owns the returned iocount.
 */
static int
nuwa_ucrt_mkdir(vnode_t parent, const char *name, vfs_context_t ctx,
    vnode_t *out, int *created)
{
	struct nameidata nd = { 0 };
	struct vnode_attr va;
	vnode_t dvp, vp;
	int error, auth_error = 0, update = 0;

	*out = NULLVP;
	NDINIT(&nd, CREATE, OP_MKDIR, LOCKPARENT | NOFOLLOW | USEDVP,
	    UIO_SYSSPACE, CAST_USER_ADDR_T(name), ctx);
	nd.ni_cnd.cn_flags |= WILLBEDIR;
	nd.ni_dvp = parent;
	nd.ni_flag = NAMEI_COMPOUNDMKDIR;
continue_lookup:
	error = namei(&nd);
	if (error) {
		return error;
	}
	dvp = nd.ni_dvp;
	vp = nd.ni_vp;
	if (dvp != parent || vnode_mount(dvp) != vnode_mount(parent)) {
		error = EXDEV;
		goto done;
	}
	if (vp) {
		if (vnode_mount(vp) != vnode_mount(parent)) {
			error = EXDEV;
		} else if (vnode_vtype(vp) != VDIR) {
			error = ENOTDIR;
		}
		goto done;
	}

	VATTR_INIT(&va);
	VATTR_SET(&va, va_type, VDIR);
	VATTR_SET(&va, va_mode, 0755);
	VATTR_SET(&va, va_uid, 0);
	VATTR_SET(&va, va_gid, 0);
	error = vn_authorize_mkdir(dvp, &nd.ni_cnd, &va, ctx, NULL);
	if (error == EACCES || error == EPERM) {
		auth_error = error;
	}
	if (!error) {
		error = vn_create(dvp, &vp, &nd, &va, 0, 0, NULL, ctx);
		if (error == EKEEPLOOKING) {
			nd.ni_vp = vp;
			goto continue_lookup;
		}
	}
	if (!error) {
		*created = 1;
		if (vp->v_name == NULL) {
			update |= VNODE_UPDATE_NAME;
		}
		if (vp->v_parent == NULLVP) {
			update |= VNODE_UPDATE_PARENT;
		}
		if (update) {
			vnode_update_identity(vp, dvp, nd.ni_cnd.cn_nameptr,
			    nd.ni_cnd.cn_namelen, nd.ni_cnd.cn_hash, update);
		}
	}
done:
	nameidone(&nd);
	if (dvp) {
		vnode_put(dvp);
	}
	if (error && vp) {
		vnode_put(vp);
		vp = NULLVP;
	}
	if (error == EEXIST || auth_error) {
		int lookup_error = vnode_lookupat(name, VNODE_LOOKUP_NOFOLLOW, &vp, ctx, parent);
		if (!lookup_error && vnode_mount(vp) != vnode_mount(parent)) {
			lookup_error = EXDEV;
		} else if (!lookup_error && vnode_vtype(vp) != VDIR) {
			lookup_error = ENOTDIR;
		}
		if (lookup_error && vp) {
			vnode_put(vp);
			vp = NULLVP;
		}
		error = lookup_error && auth_error ? auth_error : lookup_error;
	}
	*out = vp;
	return error;
}

static int
nuwa_ucrt_make_tree(vnode_t uuid, vfs_context_t ctx, int *created)
{
	static const char *const children[] = { "ucrt", "dcrt", "internal" };
	vnode_t library = NULLVP, child = NULLVP;
	int error;

	error = nuwa_ucrt_mkdir(uuid, "Library", ctx, &library, created);
	if (error) {
		return error;
	}
	for (unsigned i = 0; i < sizeof(children) / sizeof(children[0]); ++i) {
		error = nuwa_ucrt_mkdir(library, children[i], ctx, &child, created);
		if (child) {
			vnode_put(child);
			child = NULLVP;
		}
		if (error) {
			break;
		}
	}
	vnode_put(library);
	return error;
}

/* The scan and the single pre-create check use the same bounded read. */
static int
nuwa_ucrt_read_metadata(vnode_t uuid, vfs_context_t ctx, int *matched, int scan)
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
	error = nuwa_ucrt_plist_match(nuwa_ucrt_bytes, (size_t)va.va_data_size, matched);
done:
	if (plist) {
		vnode_put(plist);
	}
	return error;
}

/* Called for validated SGD records, using the same bounded readdir pass. */
static void
nuwa_ucrt_visit(vnode_t parent, const char *name, size_t length, int isdir,
    vfs_context_t ctx)
{
	vnode_t uuid = NULLVP;
	int error = 0, matched = 0;

	if (!strncmp(name, "systemgroup.", sizeof("systemgroup.") - 1) ||
	    !isdir || !nuwa_ucrt_uuid(name, length)) {
		return;
	}
	error = vnode_lookupat(name, VNODE_LOOKUP_NOFOLLOW, &uuid, ctx, parent);
	if (error) {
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
	error = nuwa_ucrt_read_metadata(uuid, ctx, &matched, 1);
	if (error || !matched) {
		goto done;
	}
	++nuwa_ucrt.matches;
	if (nuwa_ucrt.matches == 1) {
		memcpy(nuwa_ucrt.uuid, name, 8);
		nuwa_ucrt.uuid[8] = 0;
		nuwa_ucrt.target = uuid;
		nuwa_ucrt.target_mount = vnode_mount(uuid);
		uuid = NULLVP;
	} else {
		error = EEXIST;
	}
done:
	nuwa_ucrt_error(error);
	if (uuid) {
		vnode_put(uuid);
	}
}

/* Only after the complete read-only scan may the unique held vnode be changed. */
static void
nuwa_ucrt_finish(vfs_context_t ctx, int scan_error, unsigned truncated,
    unsigned *budget_used, unsigned budget_limit)
{
	int error = 0, created = 0, matched = 0;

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
			error = nuwa_ucrt_read_metadata(nuwa_ucrt.target, ctx, &matched, 0);
		}
		if (error || !matched) {
			nuwa_ucrt.reverify = error ? error : -1;
			nuwa_ucrt_error(error ? error : EINVAL);
		} else {
			error = nuwa_ucrt_make_tree(nuwa_ucrt.target, ctx, &created);
			if (created) {
				nuwa_ucrt.action = 'm';
			} else if (!error) {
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
