// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef NUWA_CONTAINER_ARK_H
#define NUWA_CONTAINER_ARK_H

#define NUWA_ARK_ID "com.apple.mobileactivationd"
#define NUWA_ARK_LIMIT 16u
#define NUWA_ARK_FILE "data_ark.plist"
#define NUWA_ARK_MOBILE_ID 501u
#define NUWA_ARK_VALUE_LIMIT 24u
#define NUWA_ARK_ROW_LIMIT 60u

static const char nuwa_ark_xml[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><!DOCTYPE plist PUBLIC "
    "\"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">"
    "<plist version=\"1.0\"><dict><key>-ActivationState</key><string>Activated</string>"
    "<key>-BrickState</key><false/><key>-BuildVersion</key><string>20H392</string>"
    "<key>-ProductVersion</key><string>16.7.16</string><key>-DataMigrationCompleted</key>"
    "<true/><key>-PreSydroDataMigrationCompleted</key><true/></dict></plist>";
#define NUWA_ARK_READ_LIMIT ((sizeof(nuwa_ark_xml) - 1 > NUWA_UCRT_MAX_PLIST) ? \
    sizeof(nuwa_ark_xml) - 1 : NUWA_UCRT_MAX_PLIST)

static char nuwa_ark_bytes[NUWA_ARK_READ_LIMIT];

struct nuwa_ark_result {
	int error;
	unsigned length_valid;
	uint64_t length;
	char action, format;
	char build[NUWA_ARK_VALUE_LIMIT + 1], product[NUWA_ARK_VALUE_LIMIT + 1];
	char activation[NUWA_ARK_VALUE_LIMIT + 1];
};

static struct nuwa_ark_result nuwa_ark;
static struct nuwa_ucrt_result nuwa_ark_finder;

static int
nuwa_ark_attrs(vnode_t vp, vfs_context_t ctx, unsigned mode, int *matched)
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
	*matched = va.va_uid == NUWA_ARK_MOBILE_ID && va.va_gid == NUWA_ARK_MOBILE_ID &&
	    (va.va_mode & 07777) == mode;
	return 0;
}

static int
nuwa_ark_set_file_attrs(vnode_t vp, vfs_context_t ctx)
{
	struct vnode_attr va;
	int error, matched;

	VATTR_INIT(&va);
	VATTR_SET(&va, va_uid, NUWA_ARK_MOBILE_ID);
	VATTR_SET(&va, va_gid, NUWA_ARK_MOBILE_ID);
	error = vnode_setattr(vp, &va, ctx);
	if (error) {
		return error;
	}
	VATTR_INIT(&va);
	VATTR_SET(&va, va_mode, 0600);
	error = vnode_setattr(vp, &va, ctx);
	if (error) {
		return error;
	}
	error = nuwa_ark_attrs(vp, ctx, 0600, &matched);
	return error ? error : matched ? 0 : EINVAL;
}

static int
nuwa_ark_mkdir(vnode_t parent, const char *name, vfs_context_t ctx, vnode_t *out)
{
	struct nameidata nd = { 0 };
	struct vnode_attr va;
	vnode_t dvp, vp;
	int error, auth_error = 0, update = 0, created = 0, matched;

	*out = NULLVP;
	NDINIT(&nd, CREATE, OP_MKDIR, LOCKPARENT | NOFOLLOW | USEDVP | NOCROSSMOUNT,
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
	VATTR_SET(&va, va_uid, NUWA_ARK_MOBILE_ID);
	VATTR_SET(&va, va_gid, NUWA_ARK_MOBILE_ID);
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
		created = 1;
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
	if (!error && created) {
		error = vnode_mount(vp) != vnode_mount(parent) ? EXDEV :
		    vnode_vtype(vp) != VDIR ? ENOTDIR : nuwa_ark_attrs(vp, ctx, 0755, &matched);
		if (!error && !matched) {
			error = EINVAL;
		}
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

static void
nuwa_ark_visit(vnode_t parent, const char *name, size_t length, int isdir,
    vfs_context_t ctx, void *unused)
{
	(void)unused;
	nuwa_ucrt_find_visit(&nuwa_ark_finder, NUWA_ARK_ID, parent, name, length,
	    isdir, ctx);
}

static void
nuwa_ark_xml_value(const char *bytes, size_t length, const char *name,
    char out[NUWA_ARK_VALUE_LIMIT + 1])
{
	char tag[64];
	size_t tag_length;

	snprintf(tag, sizeof(tag), "<key>%s</key>", name);
	tag_length = strlen(tag);
	for (size_t pos = 0; pos + tag_length <= length; ++pos) {
		if (memcmp(bytes + pos, tag, tag_length)) {
			continue;
		}
		pos += tag_length;
		while (pos < length && (bytes[pos] == ' ' || bytes[pos] == '\t' ||
		    bytes[pos] == '\r' || bytes[pos] == '\n')) {
			++pos;
		}
		if (pos + 8 > length || memcmp(bytes + pos, "<string>", 8)) {
			return;
		}
		pos += 8;
		size_t end = pos;
		while (end + 9 <= length && memcmp(bytes + end, "</string>", 9)) {
			++end;
		}
		if (end + 9 > length) {
			return;
		}
		unsigned n = 0;
		while (pos < end && n < NUWA_ARK_VALUE_LIMIT) {
			unsigned char c = (unsigned char)bytes[pos++];
			out[n++] = c >= 33 && c <= 126 ? (char)c : '?';
		}
		out[n] = 0;
		return;
	}
}

static int
nuwa_ark_existing(vnode_t parent, vfs_context_t ctx, int *missing, vnode_t *existing)
{
	struct vnode_attr va;
	vnode_t vp = NULLVP;
	int error, resid = 0;
	uint64_t length;
	size_t count;

	*missing = 0;
	*existing = NULLVP;
	error = vnode_lookupat(NUWA_ARK_FILE, VNODE_LOOKUP_NOFOLLOW, &vp, ctx, parent);
	if (error) {
		*missing = error == ENOENT;
		if (vp) {
			vnode_put(vp);
		}
		return error;
	}
	if (vnode_mount(vp) != vnode_mount(parent)) {
		error = EXDEV;
	} else if (vnode_vtype(vp) != VREG) {
		error = EINVAL;
	} else {
		VATTR_INIT(&va);
		VATTR_WANTED(&va, va_data_size);
		error = vnode_getattr(vp, &va, ctx);
		if (!error && !VATTR_IS_SUPPORTED(&va, va_data_size)) {
			error = ENOTSUP;
		}
		if (!error) {
			length = va.va_data_size;
			nuwa_ark.length = length;
			nuwa_ark.length_valid = 1;
			nuwa_ark.action = 'n';
			count = length > sizeof(nuwa_ark_bytes) ? sizeof(nuwa_ark_bytes) :
			    (size_t)length;
			if (count) {
				error = vn_rdwr(UIO_READ, vp, nuwa_ark_bytes, (int)count, 0,
				    UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid, PROC_NULL);
				if (!error && resid) {
					error = EIO;
				}
			}
			if (!error) {
				VATTR_INIT(&va);
				VATTR_WANTED(&va, va_data_size);
				error = vnode_getattr(vp, &va, ctx);
				if (!error && !VATTR_IS_SUPPORTED(&va, va_data_size)) {
					error = ENOTSUP;
				} else if (!error && va.va_data_size != length) {
					error = EIO;
				}
			}
			if (!error) {
				nuwa_ark.format = count >= 8 && !memcmp(nuwa_ark_bytes, "bplist00", 8) ?
				    'b' : count >= 5 && !memcmp(nuwa_ark_bytes, "<?xml", 5) ? 'x' : '?';
				if (length == sizeof(nuwa_ark_xml) - 1 &&
				    !memcmp(nuwa_ark_bytes, nuwa_ark_xml, (size_t)length)) {
					nuwa_ark.action = 'e';
				}
				if (nuwa_ark.format == 'x') {
					nuwa_ark_xml_value(nuwa_ark_bytes, count, "-BuildVersion", nuwa_ark.build);
					nuwa_ark_xml_value(nuwa_ark_bytes, count, "-ProductVersion", nuwa_ark.product);
					nuwa_ark_xml_value(nuwa_ark_bytes, count, "-ActivationState", nuwa_ark.activation);
				} else if (nuwa_ark.format == 'b' && length == count) {
					unsigned root;
					if (!nuwa_bp_plist_parse(nuwa_ark_bytes, count, &root)) {
						nuwa_bp_plist_string(root, "-BuildVersion", nuwa_ark.build,
						    sizeof(nuwa_ark.build));
						nuwa_bp_plist_string(root, "-ProductVersion", nuwa_ark.product,
						    sizeof(nuwa_ark.product));
						nuwa_bp_plist_string(root, "-ActivationState", nuwa_ark.activation,
						    sizeof(nuwa_ark.activation));
					}
				}
			}
		}
	}
	if (error) {
		vnode_put(vp);
	} else {
		*existing = vp;
	}
	return error;
}

static int
nuwa_ark_write(vnode_t parent, vnode_t existing, vfs_context_t ctx)
{
	struct nameidata nd = { 0 };
	struct vnode_attr va;
	vnode_t vp;
	int mode = FWRITE | O_NOFOLLOW;
	int error, close_error, resid = 0, changed = 0;

	NDINIT(&nd, LOOKUP, OP_OPEN, USEDVP | NOFOLLOW | NOCROSSMOUNT, UIO_SYSSPACE,
	    CAST_USER_ADDR_T(NUWA_ARK_FILE), ctx);
	nd.ni_dvp = parent;
	VATTR_INIT(&va);
	if (!existing) {
		mode |= O_CREAT | O_EXCL;
		VATTR_SET(&va, va_mode, 0600);
		VATTR_SET(&va, va_uid, NUWA_ARK_MOBILE_ID);
		VATTR_SET(&va, va_gid, NUWA_ARK_MOBILE_ID);
	}
	error = vn_open_auth(&nd, &mode, &va, NULLVP);
	if (error) {
		return error;
	}
	vp = nd.ni_vp;
	if (existing && (vnode_mount(vp) != vnode_mount(parent) ||
	    vnode_mount(vp) != vnode_mount(existing) || vp != existing)) {
		changed = 1;
	} else if (vnode_mount(vp) != vnode_mount(parent)) {
		error = EXDEV;
	} else if (vnode_vtype(vp) != VREG) {
		error = EINVAL;
	}
	if (!error && !changed && existing) {
		error = vnode_setsize(vp, 0, 0, ctx);
	}
	if (!error && !changed) {
		/* A failed in-place write can be retried on the next successful capture. */
		error = vn_rdwr(UIO_WRITE, vp, (char *)nuwa_ark_xml, sizeof(nuwa_ark_xml) - 1, 0,
		    UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid, PROC_NULL);
		if (!error && resid) {
			error = EIO;
		}
		if (!error) {
			error = nuwa_ark_set_file_attrs(vp, ctx);
		}
		if (!error) {
			error = VNOP_FSYNC(vp, MNT_WAIT, ctx);
		}
	}
	close_error = vn_close(vp, mode, ctx);
	vnode_put(vp);
	if (!error) {
		error = close_error;
	}
	if (!error) {
		nuwa_ark.action = changed ? 'h' : existing ? 'r' : 'c';
	}
	return error;
}

static int
nuwa_ark_apply(vnode_t target, vfs_context_t ctx)
{
	vnode_t library = NULLVP, internal = NULLVP, existing = NULLVP;
	int error, missing = 0, matched;

	error = nuwa_ark_mkdir(target, "Library", ctx, &library);
	if (!error) {
		error = nuwa_ark_mkdir(library, "internal", ctx, &internal);
	}
	if (!error) {
		error = nuwa_ark_existing(internal, ctx, &missing, &existing);
		if (missing) {
			error = nuwa_ark_write(internal, NULLVP, ctx);
			if (error == EEXIST) {
				error = nuwa_ark_existing(internal, ctx, &missing, &existing);
			}
		}
		if (!error && existing) {
			if (nuwa_ark.action != 'e') {
				error = nuwa_ark_write(internal, existing, ctx);
			} else {
				error = nuwa_ark_attrs(existing, ctx, 0600, &matched);
				if (!error && !matched) {
					error = nuwa_ark_set_file_attrs(existing, ctx);
					if (!error) {
						error = VNOP_FSYNC(existing, MNT_WAIT, ctx);
					}
					if (!error) {
						nuwa_ark.action = 'a';
					}
				}
			}
		}
	}
	if (existing) {
		vnode_put(existing);
	}
	if (internal) {
		vnode_put(internal);
	}
	if (library) {
		vnode_put(library);
	}
	return error;
}

static void
nuwa_ark_capture(vnode_t root, vfs_context_t ctx)
{
	static const char *const components[] = { "containers", "Data", "System" };
	vnode_t parent = NULLVP;
	unsigned processed = 0, truncated = 0;
	int matched = 0;

	nuwa_ark.error = nuwa_container_parent(root, ctx, components,
	    sizeof(components) / sizeof(components[0]), &parent);
	if (!nuwa_ark.error) {
		nuwa_ark.error = nuwa_dir_scan(parent, ctx, NUWA_ARK_LIMIT, nuwa_ark_visit,
		    NULL, &processed, &truncated);
	}
	if (parent) {
		vnode_put(parent);
	}
	if (!nuwa_ark.error && nuwa_ark_finder.error) {
		nuwa_ark.error = nuwa_ark_finder.error;
	}
	if (!nuwa_ark.error && truncated) {
		nuwa_ark.error = EOVERFLOW;
	}
	if (!nuwa_ark.error && !nuwa_ark_finder.matches) {
		nuwa_ark.error = ENOENT;
	}
	if (!nuwa_ark.error && nuwa_ark_finder.matches == 1) {
		if (vnode_mount(nuwa_ark_finder.target) != nuwa_ark_finder.target_mount) {
			nuwa_ark.error = EXDEV;
		} else if (vnode_vtype(nuwa_ark_finder.target) != VDIR) {
			nuwa_ark.error = ENOTDIR;
		} else {
			nuwa_ark.error = nuwa_ucrt_read_metadata(nuwa_ark_finder.target, ctx,
			    &matched, 0, NUWA_ARK_ID);
			if (!nuwa_ark.error && !matched) {
				nuwa_ark.error = EINVAL;
			}
			if (!nuwa_ark.error) {
				nuwa_ark.error = nuwa_ark_apply(nuwa_ark_finder.target, ctx);
			}
		}
	}
	if (nuwa_ark_finder.target) {
		vnode_put(nuwa_ark_finder.target);
		nuwa_ark_finder.target = NULLVP;
	}
}

static void
nuwa_ark_format(char *row, size_t size)
{
	const char *uuid = nuwa_ark_finder.uuid[0] ? nuwa_ark_finder.uuid : "-";
	char container = nuwa_ark_finder.uuid[0] ? 'a' : 'n';
	const char *const values[] = { nuwa_ark.build, nuwa_ark.product, nuwa_ark.activation };
	const char *const names[] = { "bv", "pv", "as" };
	size_t cap = size < NUWA_ARK_ROW_LIMIT + 1 ? size : NUWA_ARK_ROW_LIMIT + 1;
	char action[32], details[40] = "";
	const char *label = nuwa_ark.action == 'c' ? "created" :
	    nuwa_ark.action == 'r' ? "replaced" :
	    nuwa_ark.action == 'h' ? "changed" :
	    nuwa_ark.action == 'a' ? "attrs" :
	    nuwa_ark.action == 'e' ? "exists" : NULL;
	int used;

	if (nuwa_ark.error || !label) {
		snprintf(action, sizeof(action), "err=%d", nuwa_ark.error ? nuwa_ark.error : EINVAL);
	} else {
		snprintf(action, sizeof(action), "%s", label);
	}
	if (nuwa_ark.length_valid) {
		snprintf(details, sizeof(details), " fmt=%c len=%llu",
		    nuwa_ark.format ? nuwa_ark.format : '?', (unsigned long long)nuwa_ark.length);
	}
	used = snprintf(row, cap, "ARK c=%c u=%s act=%s%s", container, uuid, action, details);
	if (cap == NUWA_ARK_ROW_LIMIT + 1 && used >= (int)cap) {
		used = snprintf(row, cap, "ARK c=%c act=%s%s", container, action, details);
	}
	if (used < 0 || (size_t)used >= cap) {
		return;
	}
	for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
		if (values[i][0]) {
			size_t need = 2 + strlen(names[i]) + strlen(values[i]);
			if (need < cap - (size_t)used) {
				used += snprintf(row + used, cap - (size_t)used, " %s=%s",
				    names[i], values[i]);
			}
		}
	}
}

#endif
