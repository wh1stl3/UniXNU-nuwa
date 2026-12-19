/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Dedicated boot-time .plist preference writer for nuwa.
 * Uses the initproc scratch page + in-kernel VFS syscalls (open/write/fchown/fchmod/fsync/rename)
 * to atomically install XML .plist files under /private/var before launchd/SpringBoard start.
 */
#include "NuwaBootPrefs.h"

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/sysproto.h>
#include <sys/fcntl.h>
#include <sys/stat.h>
#include <sys/vnode.h>
#include <sys/vnode_internal.h>
#include <sys/dirent.h>
#include <sys/uio.h>
#include <sys/mount.h>
#include <pexpert/pexpert.h>
#include <libkern/libkern.h>

extern volatile int native_bindfs_boot_mount;
volatile uint32_t nuwa_boot_prefs_diag = 0;
volatile int nuwa_cryptex_os_stage = 0;
volatile int nuwa_cryptex_os_status = -1;

static int
bp_copy_path(user_addr_t dst, const char *path, size_t max_len)
{
	size_t n = strlen(path) + 1;
	if (n > max_len) {
		return ENAMETOOLONG;
	}
	return copyout(path, dst, n);
}

__attribute__((unused)) static int
bp_mkdir_p(proc_t p, user_addr_t scratch, const char *dir, mode_t mode)
{
	char tmp[256];
	size_t len = strlen(dir);
	if (len == 0 || len >= sizeof(tmp)) {
		return EINVAL;
	}
	memcpy(tmp, dir, len + 1);
	for (size_t i = 1; i <= len; ++i) {
		if (tmp[i] == '/' || tmp[i] == '\0') {
			char saved = tmp[i];
			tmp[i] = '\0';
			if (bp_copy_path(scratch, tmp, 0x200) == 0) {
				struct mkdir_args ma = { .path = scratch, .mode = mode };
				int32_t res = 0;
				(void)mkdir(p, &ma, &res);
			}
			tmp[i] = saved;
		}
	}
	return 0;
}

__attribute__((unused)) static int
bp_write_atomic_plist(proc_t p, user_addr_t scratch,
    const char *dir, const char *path, const char *tmp_path,
    const char *xml, uid_t uid, gid_t gid, mode_t mode)
{
	int err = bp_mkdir_p(p, scratch, dir, 0755);
	if (err) {
		return err;
	}

	user_addr_t u_tmp  = scratch;
	user_addr_t u_dst  = scratch + 0x200;
	user_addr_t u_body = scratch + 0x400;
	size_t xml_len = strlen(xml);
	if (xml_len > 0xB00) {
		return EMSGSIZE;
	}

	if ((err = bp_copy_path(u_tmp, tmp_path, 0x200)) != 0 ||
	    (err = bp_copy_path(u_dst, path, 0x200)) != 0 ||
	    (err = copyout(xml, u_body, xml_len)) != 0) {
		return err;
	}

	struct open_args oa = {
		.path = u_tmp,
		.flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW,
		.mode = mode,
	};
	int32_t fd = -1;
	err = open(p, &oa, &fd);
	if (err || fd < 0) {
		return err ? err : EIO;
	}

	struct write_args wa = { .fd = fd, .cbuf = u_body, .nbyte = xml_len };
	user_ssize_t written = 0;
	err = write(p, &wa, &written);
	if (!err && (size_t)written != xml_len) {
		err = EIO;
	}

	if (!err) {
		struct fchown_args ca = { .fd = fd, .uid = (int)uid, .gid = (int)gid };
		int32_t res = 0;
		(void)fchown(p, &ca, &res);
		struct fchmod_args ma = { .fd = fd, .mode = mode };
		(void)fchmod(p, &ma, &res);
		struct fsync_args fa = { .fd = fd };
		(void)fsync(p, &fa, &res);
	}

	struct close_args cla = { .fd = fd };
	int32_t cres = 0;
	(void)sys_close(p, &cla, &cres);

	if (err) {
		return err;
	}

	struct rename_args ra = { .from = u_tmp, .to = u_dst };
	int32_t rres = 0;
	return rename(p, &ra, &rres);
}

static void
bp_clear_stale_wallpaper_cache(proc_t p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	static const char sb_dir[] = "/private/var/mobile/Library/SpringBoard";
	static const char marker[] = "/private/var/mobile/Library/SpringBoard/.nuwa-wp-cleared";
	static const char *const targets[] = {
		"/private/var/mobile/Library/SpringBoard/LockBackground.cpbitmap",
		"/private/var/mobile/Library/SpringBoard/HomeBackground.cpbitmap",
		"/private/var/mobile/Library/SpringBoard/OriginalLockBackground.cpbitmap",
	};

	/* Only act if SpringBoard directory already exists (never create mobile dirs as root). */
	if (bp_copy_path(scratch, sb_dir, 0x200) != 0) {
		(*failed)++;
		return;
	}
	struct open_args dir_oa = { .path = scratch, .flags = O_RDONLY | O_DIRECTORY, .mode = 0 };
	int32_t dfd = -1;
	if (open(p, &dir_oa, &dfd) != 0 || dfd < 0) {
		(*skipped)++;
		return;
	}
	struct close_args dcl = { .fd = dfd };
	int32_t dres = 0;
	(void)sys_close(p, &dcl, &dres);

	if (bp_copy_path(scratch, marker, 0x200) != 0) {
		(*failed)++;
		return;
	}
	struct open_args check_oa = { .path = scratch, .flags = O_RDONLY | O_NOFOLLOW, .mode = 0 };
	int32_t fd = -1;
	if (open(p, &check_oa, &fd) == 0 && fd >= 0) {
		struct close_args cla = { .fd = fd };
		int32_t cres = 0;
		(void)sys_close(p, &cla, &cres);
		(*skipped)++;
		return;
	}

	for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i) {
		if (bp_copy_path(scratch, targets[i], 0x200) == 0) {
			struct unlink_args ua = { .path = scratch };
			int32_t ures = 0;
			(void)unlink(p, &ua, &ures);
		}
	}

	if (bp_copy_path(scratch, marker, 0x200) == 0) {
		struct open_args moa = {
			.path = scratch,
			.flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW,
			.mode = 0644,
		};
		fd = -1;
		if (open(p, &moa, &fd) == 0 && fd >= 0) {
			struct fchown_args ca = { .fd = fd, .uid = 501, .gid = 501 };
			int32_t cres = 0;
			(void)fchown(p, &ca, &cres);
			struct close_args cla = { .fd = fd };
			(void)sys_close(p, &cla, &cres);
			(*written)++;
		} else {
			(*failed)++;
		}
	} else {
		(*failed)++;
	}
}

static void
bp_clear_stale_icons_cache(proc_t p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	static const char sb_dir[] = "/private/var/mobile/Library/SpringBoard";
	static const char marker[] = "/private/var/mobile/Library/SpringBoard/.nuwa-icons-cleared";
	static const struct {
		const char *src;
		const char *dst;
	} moves[] = {
		{
			"/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.lsd.iconscache/Library/Caches/com.apple.IconsCache",
			"/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.lsd.iconscache/Library/Caches/com.apple.IconsCache.stale",
		},
		{
			"/private/var/mobile/Library/Caches/com.apple.IconsCache",
			"/private/var/mobile/Library/Caches/com.apple.IconsCache.stale",
		},
	};

	/* Only act if SpringBoard directory already exists (never create mobile dirs as root). */
	if (bp_copy_path(scratch, sb_dir, 0x200) != 0) {
		(*failed)++;
		return;
	}
	struct open_args dir_oa = { .path = scratch, .flags = O_RDONLY | O_DIRECTORY, .mode = 0 };
	int32_t dfd = -1;
	if (open(p, &dir_oa, &dfd) != 0 || dfd < 0) {
		(*skipped)++;
		return;
	}
	struct close_args dcl = { .fd = dfd };
	int32_t dres = 0;
	(void)sys_close(p, &dcl, &dres);

	if (bp_copy_path(scratch, marker, 0x200) != 0) {
		(*failed)++;
		return;
	}
	struct open_args check_oa = { .path = scratch, .flags = O_RDONLY | O_NOFOLLOW, .mode = 0 };
	int32_t fd = -1;
	if (open(p, &check_oa, &fd) == 0 && fd >= 0) {
		struct close_args cla = { .fd = fd };
		int32_t cres = 0;
		(void)sys_close(p, &cla, &cres);
		(*skipped)++;
		return;
	}

	for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); ++i) {
		if (bp_copy_path(scratch, moves[i].src, 0x200) == 0 &&
		    bp_copy_path(scratch + 0x200, moves[i].dst, 0x200) == 0) {
			struct rename_args ra = { .from = scratch, .to = scratch + 0x200 };
			int32_t rres = 0;
			(void)rename(p, &ra, &rres);
		}
	}

	if (bp_copy_path(scratch, marker, 0x200) == 0) {
		struct open_args moa = {
			.path = scratch,
			.flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW,
			.mode = 0644,
		};
		fd = -1;
		if (open(p, &moa, &fd) == 0 && fd >= 0) {
			struct fchown_args ca = { .fd = fd, .uid = 501, .gid = 501 };
			int32_t cres = 0;
			(void)fchown(p, &ca, &cres);
			struct close_args cla = { .fd = fd };
			(void)sys_close(p, &cla, &cres);
			(*written)++;
		} else {
			(*failed)++;
		}
	} else {
		(*failed)++;
	}
}

static void
bp_clear_stale_posterboard_cache(proc_t p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	static const char sb_dir[] = "/private/var/mobile/Library/SpringBoard";
	static const char marker[] = "/private/var/mobile/Library/SpringBoard/.nuwa-pb-cleared-v7";
	static const char src[]    = "/private/var/mobile/Library/PosterBoard";
	static const char dst[]    = "/private/var/mobile/Library/PosterBoard.stale-v7";

	if (bp_copy_path(scratch, sb_dir, 0x200) != 0) { (*failed)++; return; }
	struct open_args dir_oa = { .path = scratch, .flags = O_RDONLY | O_DIRECTORY, .mode = 0 };
	int32_t dfd = -1;
	if (open(p, &dir_oa, &dfd) != 0 || dfd < 0) { (*skipped)++; return; }
	struct close_args dcl = { .fd = dfd };
	int32_t dres = 0;
	(void)sys_close(p, &dcl, &dres);

	if (bp_copy_path(scratch, marker, 0x200) != 0) { (*failed)++; return; }
	struct open_args check_oa = { .path = scratch, .flags = O_RDONLY | O_NOFOLLOW, .mode = 0 };
	int32_t fd = -1;
	if (open(p, &check_oa, &fd) == 0 && fd >= 0) {
		struct close_args cla = { .fd = fd };
		int32_t cres = 0;
		(void)sys_close(p, &cla, &cres);
		(*skipped)++;
		return;
	}
	if (bp_copy_path(scratch, src, 0x200) == 0 &&
	    bp_copy_path(scratch + 0x200, dst, 0x200) == 0) {
		struct rename_args ra = { .from = scratch, .to = scratch + 0x200 };
		int32_t rres = 0;
		(void)rename(p, &ra, &rres);
	}
	if (bp_copy_path(scratch, marker, 0x200) == 0) {
		struct open_args moa = {
			.path = scratch,
			.flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW,
			.mode = 0644,
		};
		fd = -1;
		if (open(p, &moa, &fd) == 0 && fd >= 0) {
			struct fchown_args ca = { .fd = fd, .uid = 501, .gid = 501 };
			int32_t cres = 0;
			(void)fchown(p, &ca, &cres);
			struct close_args cla = { .fd = fd };
			(void)sys_close(p, &cla, &cres);
			(*written)++;
		} else {
			(*failed)++;
		}
	} else {
		(*failed)++;
	}
}

static void
bp_clear_posterboard_container_store(proc_t p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	static const char sb_dir[] = "/private/var/mobile/Library/SpringBoard";
	static const char marker[] = "/private/var/mobile/Library/SpringBoard/.nuwa-pb-store-cleared-v9";
	static const char apps_dir[] = "/private/var/mobile/Containers/Data/Application";

	if (bp_copy_path(scratch, sb_dir, 0x200) != 0) { (*failed)++; return; }
	struct open_args dir_oa = { .path = scratch, .flags = O_RDONLY | O_DIRECTORY, .mode = 0 };
	int32_t dfd = -1;
	if (open(p, &dir_oa, &dfd) != 0 || dfd < 0) { (*skipped)++; return; }
	struct close_args dcl = { .fd = dfd };
	int32_t dres = 0;
	(void)sys_close(p, &dcl, &dres);

	if (bp_copy_path(scratch, marker, 0x200) != 0) { (*failed)++; return; }
	struct open_args check_oa = { .path = scratch, .flags = O_RDONLY | O_NOFOLLOW, .mode = 0 };
	int32_t fd = -1;
	if (open(p, &check_oa, &fd) == 0 && fd >= 0) {
		struct close_args cla = { .fd = fd };
		int32_t cres = 0;
		(void)sys_close(p, &cla, &cres);
		(*skipped)++;
		return;
	}

	/* Iterate /private/var/mobile/Containers/Data/Application/<UUID> and rename
	 * Library/Application Support/PRBPosterExtensionDataStore -> .stale (ENOENT ignored). */
	vfs_context_t ctx = vfs_context_current();
	vnode_t dvp = NULLVP;
	if (vnode_lookup(apps_dir, VNODE_LOOKUP_NOFOLLOW, &dvp, ctx) == 0 && dvp != NULLVP) {
		if (VNOP_OPEN(dvp, FREAD, ctx) == 0) {
			static uint8_t entries[4096];
			off_t offset = 0;
			for (int eof = 0; !eof;) {
				uio_t uio = uio_create(1, offset, UIO_SYSSPACE, UIO_READ);
				if (!uio) break;
				uio_addiov(uio, CAST_USER_ADDR_T(entries), sizeof(entries));
				int count = 0;
				int err = vnode_readdir64(dvp, uio, VNODE_READDIR_EXTENDED, &eof, &count, ctx);
				uint32_t filled = (uint32_t)sizeof(entries) - (uint32_t)uio_resid(uio);
				offset = uio_offset(uio);
				uio_free(uio);
				if (err || !filled) break;
				for (uint32_t at = 0; at + offsetof(struct direntry, d_name) < filled;) {
					struct direntry *ent = (struct direntry *)(entries + at);
					if (!ent->d_reclen || at + ent->d_reclen > filled) break;
					at += ent->d_reclen;
					const char *name = ent->d_name;
					if (!ent->d_ino || name[0] == '.') continue;
					char src[256], dst[256];
					snprintf(src, sizeof(src), "%s/%s/Library/Application Support/PRBPosterExtensionDataStore", apps_dir, name);
					snprintf(dst, sizeof(dst), "%s/%s/Library/Application Support/PRBPosterExtensionDataStore.stale-v9", apps_dir, name);
					if (bp_copy_path(scratch, src, 0x200) == 0 &&
					    bp_copy_path(scratch + 0x200, dst, 0x200) == 0) {
						struct rename_args ra = { .from = scratch, .to = scratch + 0x200 };
						int32_t rres = 0;
						(void)rename(p, &ra, &rres);
					}
				}
			}
			VNOP_CLOSE(dvp, FREAD, ctx);
		}
		vnode_put(dvp);
	}
	/* Also unlink stale SpringBoard cpbitmaps so SpringBoard re-renders wallpaper from PosterBoard. */
	static const char *const cps[] = {
		"/private/var/mobile/Library/SpringBoard/LockBackground.cpbitmap",
		"/private/var/mobile/Library/SpringBoard/HomeBackground.cpbitmap",
		"/private/var/mobile/Library/SpringBoard/OriginalLockBackground.cpbitmap",
	};
	for (size_t i = 0; i < sizeof(cps) / sizeof(cps[0]); ++i) {
		if (bp_copy_path(scratch, cps[i], 0x200) == 0) {
			struct unlink_args ua = { .path = scratch };
			int32_t ures = 0;
			(void)unlink(p, &ua, &ures);
		}
	}
	/* MobileInstallation LastBuildInfo/SystemAppInstallState were already refreshed in v6;
	 * skip renaming them in v7 so PosterBoard-only reset does not trigger a full installd rescan. */

	if (bp_copy_path(scratch, marker, 0x200) == 0) {
		struct open_args moa = { .path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644 };
		fd = -1;
		if (open(p, &moa, &fd) == 0 && fd >= 0) {
			struct fchown_args ca = { .fd = fd, .uid = 501, .gid = 501 };
			int32_t cres = 0;
			(void)fchown(p, &ca, &cres);
			struct close_args cla = { .fd = fd };
			(void)sys_close(p, &cla, &cres);
			(*written)++;
		} else { (*failed)++; }
	} else { (*failed)++; }
}

static void
bp_ensure_no_surface_flush(proc_t p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	/*
	 * R102: NativeBridgeMetalFrontend now uses safe ARM64 DC CVAC (commit-only, skips
	 * kIOSurfacePurgeableEmpty & >=16MB scanout surfaces) instead of trapping DC CIVAC.
	 * Remove any legacy no-surface-flush marker so CPU-written IOSurfaces (Safari/Settings/Phone)
	 * flush cleanly to PoC without 64-byte cache-line black dashes.
	 */
	static const char flag_path[] = "/private/var/ngpu/debug/no-surface-flush";
	if (bp_copy_path(scratch, flag_path, 0x200) != 0) {
		(*failed)++;
		return;
	}
	struct unlink_args ua = { .path = scratch };
	int32_t ures = 0;
	if (unlink(p, &ua, &ures) == 0) {
		(*written)++;
	} else {
		(*skipped)++;
	}
}

static void
bp_clear_stale_splashboard_snapshots(proc_t p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	/*
	 * R107: Rename pre-R102 SplashBoard launch snapshots once so SpringBoard
	 * regenerates clean transition snapshots instead of replaying old black-blotch
	 * cached .ktx images during app launch animations.
	 */
	static const char sb_dir[] = "/private/var/mobile/Library/SplashBoard";
	static const char marker[] = "/private/var/mobile/Library/SplashBoard/.nuwa-sb-cleared-r108-1284";
	static const char src[]    = "/private/var/mobile/Library/SplashBoard/Snapshots";
	static const char dst[]    = "/private/var/mobile/Library/SplashBoard/Snapshots.stale-r108-1284";

	if (bp_copy_path(scratch, sb_dir, 0x200) != 0) { (*failed)++; return; }
	struct open_args dir_oa = { .path = scratch, .flags = O_RDONLY | O_DIRECTORY, .mode = 0 };
	int32_t dfd = -1;
	if (open(p, &dir_oa, &dfd) != 0 || dfd < 0) { (*skipped)++; return; }
	struct close_args dcl = { .fd = dfd };
	int32_t dres = 0;
	(void)sys_close(p, &dcl, &dres);

	if (bp_copy_path(scratch, marker, 0x200) != 0) { (*failed)++; return; }
	struct open_args check_oa = { .path = scratch, .flags = O_RDONLY | O_NOFOLLOW, .mode = 0 };
	int32_t fd = -1;
	if (open(p, &check_oa, &fd) == 0 && fd >= 0) {
		struct close_args cla = { .fd = fd };
		int32_t cres = 0;
		(void)sys_close(p, &cla, &cres);
		(*skipped)++;
		return;
	}
	if (bp_copy_path(scratch, src, 0x200) == 0 &&
	    bp_copy_path(scratch + 0x200, dst, 0x200) == 0) {
		struct rename_args ra = { .from = scratch, .to = scratch + 0x200 };
		int32_t rres = 0;
		(void)rename(p, &ra, &rres);
	}
	if (bp_copy_path(scratch, marker, 0x200) == 0) {
		struct open_args moa = { .path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644 };
		fd = -1;
		if (open(p, &moa, &fd) == 0 && fd >= 0) {
			struct fchown_args ca = { .fd = fd, .uid = 501, .gid = 501 };
			int32_t cres = 0;
			(void)fchown(p, &ca, &cres);
			struct close_args cla = { .fd = fd };
			(void)sys_close(p, &cla, &cres);
			(*written)++;
		} else { (*failed)++; }
	} else { (*failed)++; }
}

/*
 * Restore any /private/var/db/lsd/*.csstore.stale-w2 back to *.csstore (R72 proved
 * removing iOS 16 20H392's csstore causes SpringBoard sig=6 on boot). Keep the
 * bindfs /Applications union-mount (sau=5/0) and chronod/IconsCache/PosterBoard reset.
 */
static void
bp_clear_stale_widgets_and_ls_cache(struct proc *p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	static const char lsd_dir[] = "/private/var/db/lsd";
	static const char suffix[] = ".csstore.stale-w2";
	const size_t suflen = sizeof(suffix) - 1;
	(void)failed;

	vfs_context_t ctx = vfs_context_current();
	vnode_t dvp = NULLVP;
	int restored = 0;
	if (vnode_lookup(lsd_dir, VNODE_LOOKUP_NOFOLLOW, &dvp, ctx) == 0 && dvp != NULLVP) {
		if (VNOP_OPEN(dvp, FREAD, ctx) == 0) {
			static uint8_t entries[4096];
			off_t offset = 0;
			for (int eof = 0; !eof;) {
				uio_t uio = uio_create(1, offset, UIO_SYSSPACE, UIO_READ);
				if (!uio) break;
				uio_addiov(uio, CAST_USER_ADDR_T(entries), sizeof(entries));
				int count = 0;
				int err = vnode_readdir64(dvp, uio, VNODE_READDIR_EXTENDED, &eof, &count, ctx);
				uint32_t filled = (uint32_t)sizeof(entries) - (uint32_t)uio_resid(uio);
				offset = uio_offset(uio);
				uio_free(uio);
				if (err || !filled) break;
				for (uint32_t at = 0; at + offsetof(struct direntry, d_name) < filled;) {
					struct direntry *ent = (struct direntry *)(entries + at);
					if (!ent->d_reclen || at + ent->d_reclen > filled) break;
					at += ent->d_reclen;
					const char *name = ent->d_name;
					size_t nlen = strlen(name);
					if (!ent->d_ino || nlen <= suflen || strcmp(name + nlen - suflen, suffix) != 0) continue;
					char src[256], dst[256];
					size_t keep = nlen - (sizeof(".stale-w2") - 1);
					if (keep >= 200) continue;
					snprintf(src, sizeof(src), "%s/%s", lsd_dir, name);
					snprintf(dst, sizeof(dst), "%s/%.*s", lsd_dir, (int)keep, name);
					if (bp_copy_path(scratch, src, 0x200) == 0 &&
					    bp_copy_path(scratch + 0x200, dst, 0x200) == 0) {
						struct rename_args ra = { .from = scratch, .to = scratch + 0x200 };
						int32_t rres = 0;
						if (rename(p, &ra, &rres) == 0) restored++;
					}
				}
			}
			VNOP_CLOSE(dvp, FREAD, ctx);
		}
		vnode_put(dvp);
	}
	if (restored) (*written)++;
	else (*skipped)++;
}

/*
 * One-shot MobileGestalt cache clear (matching enuma_clear_stale_mg_cache) so
 * MobileGestalt re-reads /chosen/mac-address-wifi0 and enables Wi-Fi in Settings.
 */
static void
bp_clear_stale_mg_cache(struct proc *p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	static const char sb_dir[] = "/private/var/mobile/Library/SpringBoard";
	static const char marker[] = "/private/var/mobile/Library/SpringBoard/.nuwa-mg-wifi-cleared-v4";
	static const char src[] =
	    "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist";
	static const char dst[] =
	    "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist.stale";

	if (bp_copy_path(scratch, sb_dir, 0x200) != 0) { (*failed)++; return; }
	struct open_args dir_oa = { .path = scratch, .flags = O_RDONLY | O_DIRECTORY, .mode = 0 };
	int32_t dfd = -1;
	if (open(p, &dir_oa, &dfd) != 0 || dfd < 0) { (*skipped)++; return; }
	struct close_args dcl = { .fd = dfd };
	int32_t dres = 0;
	(void)sys_close(p, &dcl, &dres);

	if (bp_copy_path(scratch, marker, 0x200) != 0) { (*failed)++; return; }
	struct open_args check_oa = { .path = scratch, .flags = O_RDONLY | O_NOFOLLOW, .mode = 0 };
	int32_t fd = -1;
	if (open(p, &check_oa, &fd) == 0 && fd >= 0) {
		struct close_args cla = { .fd = fd };
		int32_t cres = 0;
		(void)sys_close(p, &cla, &cres);
		(*skipped)++;
		return;
	}

	if (bp_copy_path(scratch, src, 0x200) == 0 &&
	    bp_copy_path(scratch + 0x200, dst, 0x200) == 0) {
		struct rename_args ra = { .from = scratch, .to = scratch + 0x200 };
		int32_t rres = 0;
		(void)rename(p, &ra, &rres);
	}

	if (bp_copy_path(scratch, marker, 0x200) == 0) {
		struct open_args moa = { .path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644 };
		fd = -1;
		if (open(p, &moa, &fd) == 0 && fd >= 0) {
			struct fchown_args ca = { .fd = fd, .uid = 501, .gid = 501 };
			int32_t cres = 0;
			(void)fchown(p, &ca, &cres);
			struct close_args cla = { .fd = fd };
			(void)sys_close(p, &cla, &cres);
			(*written)++;
		} else {
			(*failed)++;
		}
	} else {
		(*failed)++;
	}
}

static int
bp_cryptex_os_bind(struct proc *p, user_addr_t scratch, const char *source, const char *point, int flags)
{
	struct mount_args request = {
		.type = scratch + 0xa00,
		.path = scratch + 0xa20,
		.flags = MNT_RDONLY | flags,
		.data = scratch + 0xb00,
	};
	int32_t result = 0;
	int error;
	if ((error = copyout("bindfs", request.type, 7)) ||
	    (error = copyout(point, request.path, strlen(point) + 1)) ||
	    (error = copyout(source, request.data, strlen(source) + 1))) {
		return error;
	}
	native_bindfs_boot_mount = 1;
	error = mount(p, &request, &result);
	native_bindfs_boot_mount = 0;
	return error;
}

/*
 * Mount /private/preboot/Cryptexes/OS/{System,usr} via read-only bindfs so
 * /System/Cryptexes/OS -> ../../private/preboot/Cryptexes/OS resolves to the
 * SystemOS volume (unblocking WebKit.framework / JavaScriptCore.framework /
 * SafariServices.framework CFBundle lookups in WebKit.WebContent & Networking).
 */
static void
bp_mount_cryptex_os_view(struct proc *p, user_addr_t scratch)
{
	vnode_t probe = NULLVP;
	int error;

	error = bp_mkdir_p(p, scratch, "/private/var/ngpu/preboot/Cryptexes/OS/System", 0755);
	if (!error) {
		error = bp_mkdir_p(p, scratch, "/private/var/ngpu/preboot/Cryptexes/OS/usr", 0755);
	}
	if (error) {
		nuwa_cryptex_os_status = error;
		return;
	}
	nuwa_cryptex_os_stage = 1;
	if ((error = bp_cryptex_os_bind(p, scratch, "/private/var/ngpu/preboot", "/private/preboot", MNT_UNION))) {
		nuwa_cryptex_os_status = error;
		return;
	}
	nuwa_cryptex_os_stage = 2;
	if ((error = bp_cryptex_os_bind(p, scratch, "/System", "/private/preboot/Cryptexes/OS/System", 0))) {
		nuwa_cryptex_os_status = error;
		return;
	}
	nuwa_cryptex_os_stage = 3;
	if ((error = bp_cryptex_os_bind(p, scratch, "/usr", "/private/preboot/Cryptexes/OS/usr", 0))) {
		nuwa_cryptex_os_status = error;
		return;
	}
	nuwa_cryptex_os_stage = 4;
	error = vnode_lookup("/System/Cryptexes/OS/System/Library/Frameworks/WebKit.framework/Info.plist",
	    0, &probe, vfs_context_current());
	if (!error) {
		vnode_put(probe);
		nuwa_cryptex_os_stage = 5;
	}
	nuwa_cryptex_os_status = error;
	/* Pre-create /private/var/ngpu/{xpc,wifi-bin} and union-bind them over /System/Library/xpc
	 * and /usr/libexec before native_gpu_addon_prepare() extracts into them, so even a fresh
	 * Data volume picks up org.unixnu.wifi.supplicant on the very first boot. */
	if (bp_mkdir_p(p, scratch, "/private/var/ngpu/xpc", 0755) == 0) {
		(void)bp_cryptex_os_bind(p, scratch, "/private/var/ngpu/xpc", "/System/Library/xpc", MNT_UNION);
	}
	if (bp_mkdir_p(p, scratch, "/private/var/ngpu/wifi-bin", 0755) == 0) {
		(void)bp_cryptex_os_bind(p, scratch, "/private/var/ngpu/wifi-bin", "/usr/libexec", MNT_UNION);
	}
	if (bp_mkdir_p(p, scratch, "/private/var/ngpu/sbin", 0755) == 0) {
		(void)bp_cryptex_os_bind(p, scratch, "/private/var/ngpu/sbin", "/usr/sbin", MNT_UNION);
	}
	uint32_t appsync_en = 1;
	(void)PE_parse_boot_argn("appsync", &appsync_en, sizeof(appsync_en));
	if (appsync_en != 0) {
		if (bp_mkdir_p(p, scratch, "/private/var/ngpu/appsync/lib", 0755) == 0) {
			(void)bp_cryptex_os_bind(p, scratch, "/private/var/ngpu/appsync/lib", "/usr/lib", MNT_UNION);
		}
		if (bp_mkdir_p(p, scratch, "/private/var/ngpu/appsync/libexec", 0755) == 0) {
			(void)bp_cryptex_os_bind(p, scratch, "/private/var/ngpu/appsync/libexec", "/usr/libexec", MNT_UNION);
		}
		if (bp_mkdir_p(p, scratch, "/private/var/ngpu/appsync/helper", 0755) == 0) {
			(void)bp_cryptex_os_bind(p, scratch, "/private/var/ngpu/appsync/helper",
			    "/System/Library/PrivateFrameworks/MobileInstallation.framework/XPCServices/com.apple.MobileInstallationHelperService.xpc",
			    MNT_UNION);
		}
		if (bp_mkdir_p(p, scratch, "/private/var/ngpu/appsync/springboard", 0755) == 0) {
			(void)bp_cryptex_os_bind(p, scratch, "/private/var/ngpu/appsync/springboard",
			    "/System/Library/CoreServices/SpringBoard.app", MNT_UNION);
		}
		if (bp_mkdir_p(p, scratch, "/private/var/ngpu/appsync/applications", 0755) == 0) {
			(void)bp_cryptex_os_bind(p, scratch, "/private/var/ngpu/appsync/applications",
			    "/Applications", MNT_UNION);
		}
	}
}

/*
 * Drop only the mobile user-domain LaunchServices cache under InternalDaemon
 * (matching upstream zzyb-native-cryptex-os-view.patch native_ls_store_drop)
 * without touching /private/var/db/lsd/*.csstore. Lets lsd re-register
 * ExtensionKit / PlugInKit poster & widget extensions now that Cryptexes/OS
 * and union getattrlistbulk are mounted.
 */
static void
bp_drop_user_ls_store(struct proc *p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	static const char sb_dir[] = "/private/var/mobile/Library/SpringBoard";
	static const char marker[] = "/private/var/mobile/Library/SpringBoard/.nuwa-ls-staged-v1";
	static const char daemon_dir[] = "/private/var/mobile/Containers/Data/InternalDaemon";
	static const char prefix[] = "com.apple.LaunchServices-";

	if (bp_copy_path(scratch, sb_dir, 0x200) != 0) { (*failed)++; return; }
	struct open_args dir_oa = { .path = scratch, .flags = O_RDONLY | O_DIRECTORY, .mode = 0 };
	int32_t dfd = -1;
	if (open(p, &dir_oa, &dfd) != 0 || dfd < 0) { (*skipped)++; return; }
	struct close_args dcl = { .fd = dfd };
	int32_t dres = 0;
	(void)sys_close(p, &dcl, &dres);

	if (bp_copy_path(scratch, marker, 0x200) != 0) { (*failed)++; return; }
	struct open_args check_oa = { .path = scratch, .flags = O_RDONLY | O_NOFOLLOW, .mode = 0 };
	int32_t fd = -1;
	if (open(p, &check_oa, &fd) == 0 && fd >= 0) {
		struct close_args cla = { .fd = fd };
		int32_t cres = 0;
		(void)sys_close(p, &cla, &cres);
		(*skipped)++;
		return;
	}

	vfs_context_t ctx = vfs_context_current();
	vnode_t dvp = NULLVP;
	if (vnode_lookup(daemon_dir, VNODE_LOOKUP_NOFOLLOW, &dvp, ctx) == 0 && dvp != NULLVP) {
		if (VNOP_OPEN(dvp, FREAD, ctx) == 0) {
			static uint8_t d_entries[4096];
			static uint8_t c_entries[4096];
			off_t doff = 0;
			for (int deof = 0; !deof;) {
				uio_t duio = uio_create(1, doff, UIO_SYSSPACE, UIO_READ);
				if (!duio) break;
				uio_addiov(duio, CAST_USER_ADDR_T(d_entries), sizeof(d_entries));
				int dcnt = 0;
				int derr = vnode_readdir64(dvp, duio, VNODE_READDIR_EXTENDED, &deof, &dcnt, ctx);
				uint32_t dfilled = (uint32_t)sizeof(d_entries) - (uint32_t)uio_resid(duio);
				doff = uio_offset(duio);
				uio_free(duio);
				if (derr || !dfilled) break;
				for (uint32_t dat = 0; dat + offsetof(struct direntry, d_name) < dfilled;) {
					struct direntry *dent = (struct direntry *)(d_entries + dat);
					if (!dent->d_reclen || dat + dent->d_reclen > dfilled) break;
					dat += dent->d_reclen;
					if (!dent->d_ino || dent->d_name[0] == '.') continue;
					char cdir[256];
					snprintf(cdir, sizeof(cdir), "%s/%s/Library/Caches", daemon_dir, dent->d_name);
					vnode_t cvp = NULLVP;
					if (vnode_lookup(cdir, VNODE_LOOKUP_NOFOLLOW, &cvp, ctx) != 0 || cvp == NULLVP) continue;
					if (VNOP_OPEN(cvp, FREAD, ctx) == 0) {
						char victims[8][96];
						unsigned nv = 0;
						off_t coff = 0;
						for (int ceof = 0; !ceof && nv < 8;) {
							uio_t cuio = uio_create(1, coff, UIO_SYSSPACE, UIO_READ);
							if (!cuio) break;
							uio_addiov(cuio, CAST_USER_ADDR_T(c_entries), sizeof(c_entries));
							int ccnt = 0;
							int cerr = vnode_readdir64(cvp, cuio, VNODE_READDIR_EXTENDED, &ceof, &ccnt, ctx);
							uint32_t cfilled = (uint32_t)sizeof(c_entries) - (uint32_t)uio_resid(cuio);
							coff = uio_offset(cuio);
							uio_free(cuio);
							if (cerr || !cfilled) break;
							for (uint32_t cat = 0; cat + offsetof(struct direntry, d_name) < cfilled && nv < 8;) {
								struct direntry *cent = (struct direntry *)(c_entries + cat);
								if (!cent->d_reclen || cat + cent->d_reclen > cfilled) break;
								cat += cent->d_reclen;
								if (!cent->d_ino || cent->d_name[0] == '.') continue;
								if (strncmp(cent->d_name, prefix, sizeof(prefix) - 1) == 0) {
									strlcpy(victims[nv], cent->d_name, sizeof(victims[nv]));
									nv++;
								}
							}
						}
						VNOP_CLOSE(cvp, FREAD, ctx);
						for (unsigned i = 0; i < nv; ++i) {
							char full[384];
							snprintf(full, sizeof(full), "%s/%s", cdir, victims[i]);
							if (bp_copy_path(scratch, full, 0x200) == 0) {
								struct unlink_args ua = { .path = scratch };
								int32_t ures = 0;
								(void)unlink(p, &ua, &ures);
							}
						}
					}
					vnode_put(cvp);
				}
			}
			VNOP_CLOSE(dvp, FREAD, ctx);
		}
		vnode_put(dvp);
	}

	if (bp_copy_path(scratch, marker, 0x200) == 0) {
		struct open_args moa = { .path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644 };
		fd = -1;
		if (open(p, &moa, &fd) == 0 && fd >= 0) {
			struct fchown_args ca = { .fd = fd, .uid = 501, .gid = 501 };
			int32_t cres = 0;
			(void)fchown(p, &ca, &cres);
			struct close_args cla = { .fd = fd };
			(void)sys_close(p, &cla, &cres);
			(*written)++;
		} else {
			(*failed)++;
		}
	} else {
		(*failed)++;
	}
}

static void
bp_disable_keyboard_prediction(proc_t p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	/*
	 * Disable QuickType prediction/autocorrection/spellcheck once so kbd avoids
	 * synchronous XPC stalls against disabled Siri/CoreDuet daemons while typing.
	 */
	static const char marker[] = "/private/var/mobile/Library/Preferences/.nuwa-kbd-pref-v1";
	static const char pref_dir[] = "/private/var/mobile/Library/Preferences";
	static const char plist_path[] = "/private/var/mobile/Library/Preferences/com.apple.Preferences.plist";
	static const char plist_xml[] =
		"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		"<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
		"<plist version=\"1.0\"><dict>\n"
		"<key>KeyboardPrediction</key><false/>\n"
		"<key>KeyboardShowPredictionBar</key><false/>\n"
		"<key>KeyboardAutocorrection</key><false/>\n"
		"<key>KeyboardCheckSpelling</key><false/>\n"
		"<key>KeyboardAutoDotShortcut</key><false/>\n"
		"</dict></plist>\n";

	if (bp_copy_path(scratch, marker, 0x200) != 0) { (*failed)++; return; }
	struct open_args check_oa = { .path = scratch, .flags = O_RDONLY | O_NOFOLLOW, .mode = 0 };
	int32_t fd = -1;
	if (open(p, &check_oa, &fd) == 0 && fd >= 0) {
		struct close_args cla = { .fd = fd };
		int32_t cres = 0;
		(void)sys_close(p, &cla, &cres);
		(*skipped)++;
		return;
	}
	(void)bp_mkdir_p(p, scratch, pref_dir, 0755);
	const size_t body_len = sizeof(plist_xml) - 1;
	if (bp_copy_path(scratch, plist_path, 0x200) != 0 ||
	    copyout(plist_xml, scratch + 0x200, body_len) != 0) {
		(*failed)++;
		return;
	}
	struct open_args woa = { .path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644 };
	fd = -1;
	if (open(p, &woa, &fd) == 0 && fd >= 0) {
		struct write_args wa = { .fd = fd, .cbuf = scratch + 0x200, .nbyte = body_len };
		user_ssize_t wres = 0;
		(void)write(p, &wa, &wres);
		struct fchown_args ca = { .fd = fd, .uid = 501, .gid = 501 };
		int32_t cres = 0;
		(void)fchown(p, &ca, &cres);
		struct close_args cla = { .fd = fd };
		(void)sys_close(p, &cla, &cres);
		(*written)++;
	} else {
		(*failed)++;
	}
	if (bp_copy_path(scratch, marker, 0x200) == 0) {
		struct open_args moa = { .path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644 };
		fd = -1;
		if (open(p, &moa, &fd) == 0 && fd >= 0) {
			struct fchown_args ca = { .fd = fd, .uid = 501, .gid = 501 };
			int32_t cres = 0;
			(void)fchown(p, &ca, &cres);
			struct close_args cla = { .fd = fd };
			(void)sys_close(p, &cla, &cres);
		}
	}
}

static void
bp_unlink_ls_csstores_in_dir(struct proc *p, user_addr_t scratch, vfs_context_t ctx,
    const char *dir, uint32_t *unlinked)
{
	static const char p1[] = "com.apple.LaunchServices-";
	static const char p2[] = "SystemDataOnly-com.apple.LaunchServices-";
	static uint8_t c_entries[4096];
	vnode_t cvp = NULLVP;
	if (vnode_lookup(dir, VNODE_LOOKUP_NOFOLLOW, &cvp, ctx) != 0 || cvp == NULLVP) {
		return;
	}
	if (VNOP_OPEN(cvp, FREAD, ctx) == 0) {
		char victims[16][128];
		unsigned nv = 0;
		off_t coff = 0;
		for (int ceof = 0; !ceof && nv < 16;) {
			uio_t cuio = uio_create(1, coff, UIO_SYSSPACE, UIO_READ);
			if (!cuio) break;
			uio_addiov(cuio, CAST_USER_ADDR_T(c_entries), sizeof(c_entries));
			int ccnt = 0;
			int cerr = vnode_readdir64(cvp, cuio, VNODE_READDIR_EXTENDED, &ceof, &ccnt, ctx);
			uint32_t cfilled = (uint32_t)sizeof(c_entries) - (uint32_t)uio_resid(cuio);
			coff = uio_offset(cuio);
			uio_free(cuio);
			if (cerr || !cfilled) break;
			for (uint32_t cat = 0; cat + offsetof(struct direntry, d_name) < cfilled && nv < 16;) {
				struct direntry *cent = (struct direntry *)(c_entries + cat);
				if (!cent->d_reclen || cat + cent->d_reclen > cfilled) break;
				cat += cent->d_reclen;
				if (!cent->d_ino || cent->d_name[0] == '.') continue;
				if (strncmp(cent->d_name, p1, sizeof(p1) - 1) == 0 ||
				    strncmp(cent->d_name, p2, sizeof(p2) - 1) == 0) {
					strlcpy(victims[nv], cent->d_name, sizeof(victims[nv]));
					nv++;
				}
			}
		}
		VNOP_CLOSE(cvp, FREAD, ctx);
		for (unsigned i = 0; i < nv; ++i) {
			char full[384];
			snprintf(full, sizeof(full), "%s/%s", dir, victims[i]);
			if (bp_copy_path(scratch, full, 0x200) == 0) {
				struct unlink_args ua = { .path = scratch };
				int32_t ures = 0;
				if (unlink(p, &ua, &ures) == 0) {
					(*unlinked)++;
				}
			}
		}
	}
	vnode_put(cvp);
}

static void
bp_trigger_mi_rescan_v2(struct proc *p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	/*
	 * Every-boot LaunchServices csstore drop: bindfs /Applications union-mount
	 * requires SystemDataOnly-* and com.apple.LaunchServices-* rebuild on boot
	 * so all 32 staged apps stay registered. Opt-out: ls-store=0.
	 */
	uint32_t ls_opt = 1;
	if (PE_parse_boot_argn("ls-store", &ls_opt, sizeof(ls_opt)) && ls_opt == 0) {
		(*skipped)++;
		return;
	}
	static const char sb_dir[] = "/private/var/mobile/Library/SpringBoard";
	static const char *const parents[] = {
		"/private/var/mobile/Containers/Data/InternalDaemon",
		"/private/var/containers/Data/InternalDaemon",
		"/private/var/containers/Data/System",
	};

	if (bp_copy_path(scratch, sb_dir, 0x200) != 0) { (*failed)++; return; }
	struct open_args dir_oa = { .path = scratch, .flags = O_RDONLY | O_DIRECTORY, .mode = 0 };
	int32_t dfd = -1;
	if (open(p, &dir_oa, &dfd) != 0 || dfd < 0) { (*skipped)++; return; }
	struct close_args dcl = { .fd = dfd };
	int32_t dres = 0;
	(void)sys_close(p, &dcl, &dres);

	vfs_context_t ctx = vfs_context_current();
	uint32_t cs_unlinked = 0;
	bp_unlink_ls_csstores_in_dir(p, scratch, ctx, "/private/var/db/lsd", &cs_unlinked);
	static uint8_t d_entries[4096];
	for (size_t pi = 0; pi < sizeof(parents) / sizeof(parents[0]); ++pi) {
		vnode_t dvp = NULLVP;
		if (vnode_lookup(parents[pi], VNODE_LOOKUP_NOFOLLOW, &dvp, ctx) != 0 || dvp == NULLVP) {
			continue;
		}
		if (VNOP_OPEN(dvp, FREAD, ctx) == 0) {
			off_t doff = 0;
			for (int deof = 0; !deof;) {
				uio_t duio = uio_create(1, doff, UIO_SYSSPACE, UIO_READ);
				if (!duio) break;
				uio_addiov(duio, CAST_USER_ADDR_T(d_entries), sizeof(d_entries));
				int dcnt = 0;
				int derr = vnode_readdir64(dvp, duio, VNODE_READDIR_EXTENDED, &deof, &dcnt, ctx);
				uint32_t dfilled = (uint32_t)sizeof(d_entries) - (uint32_t)uio_resid(duio);
				doff = uio_offset(duio);
				uio_free(duio);
				if (derr || !dfilled) break;
				for (uint32_t dat = 0; dat + offsetof(struct direntry, d_name) < dfilled;) {
					struct direntry *dent = (struct direntry *)(d_entries + dat);
					if (!dent->d_reclen || dat + dent->d_reclen > dfilled) break;
					dat += dent->d_reclen;
					if (!dent->d_ino || dent->d_name[0] == '.') continue;
					char cdir[256];
					snprintf(cdir, sizeof(cdir), "%s/%s/Library/Caches", parents[pi], dent->d_name);
					bp_unlink_ls_csstores_in_dir(p, scratch, ctx, cdir, &cs_unlinked);
				}
			}
			VNOP_CLOSE(dvp, FREAD, ctx);
		}
		vnode_put(dvp);
	}
	printf("nuwa: ls-store-drop csstore=%u\n", cs_unlinked);
	(*written)++;
}

static void
bp_ensure_dir_owner(proc_t p, user_addr_t scratch, const char *dir,
    uid_t uid, gid_t gid, mode_t mode,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	if (bp_mkdir_p(p, scratch, dir, mode) != 0 ||
	    bp_copy_path(scratch, dir, 0x200) != 0) {
		(*failed)++;
		return;
	}
	vnode_t vp = NULLVP;
	vfs_context_t ctx = vfs_context_current();
	if (vnode_lookup(dir, 0, &vp, ctx) != 0 || !vp) {
		(*failed)++;
		return;
	}
	struct vnode_attr va;
	VATTR_INIT(&va);
	VATTR_WANTED(&va, va_uid);
	VATTR_WANTED(&va, va_gid);
	VATTR_WANTED(&va, va_mode);
	int need_chown = 0, need_chmod = 0;
	if (vnode_getattr(vp, &va, ctx) == 0) {
		if (VATTR_IS_SUPPORTED(&va, va_uid) && VATTR_IS_SUPPORTED(&va, va_gid) &&
		    (va.va_uid != uid || va.va_gid != gid)) {
			need_chown = 1;
		}
		if (VATTR_IS_SUPPORTED(&va, va_mode) && (va.va_mode & 0777) != mode) {
			need_chmod = 1;
		}
	}
	vnode_put(vp);
	if (!need_chown && !need_chmod) {
		(*skipped)++;
		return;
	}
	struct open_args oa = { .path = scratch, .flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW, .mode = 0 };
	int32_t fd = -1;
	if (open(p, &oa, &fd) != 0 || fd < 0) {
		(*failed)++;
		return;
	}
	if (need_chown) {
		struct fchown_args ca = { .fd = fd, .uid = (int)uid, .gid = (int)gid };
		int32_t cres = 0;
		(void)fchown(p, &ca, &cres);
	}
	if (need_chmod) {
		struct fchmod_args ma = { .fd = fd, .mode = mode };
		int32_t mres = 0;
		(void)fchmod(p, &ma, &mres);
	}
	struct close_args cla = { .fd = fd };
	int32_t clres = 0;
	(void)sys_close(p, &cla, &clres);
	(*written)++;
}

static void
bp_ensure_wifi_persist_dirs(proc_t p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	bp_ensure_dir_owner(p, scratch, "/private/var/Keychains", 64, 64, 0755, written, skipped, failed);
	bp_ensure_dir_owner(p, scratch, "/private/var/preferences/SystemConfiguration", 0, 0, 0755, written, skipped, failed);
	bp_ensure_dir_owner(p, scratch, "/private/var/db/dhcpclient", 0, 0, 0755, written, skipped, failed);
	bp_ensure_dir_owner(p, scratch, "/private/var/db/dhcpclient/leases", 0, 0, 0755, written, skipped, failed);
}

static void
bp_ensure_installd_dirs(proc_t p, user_addr_t scratch,
    uint32_t *written, uint32_t *skipped, uint32_t *failed)
{
	bp_ensure_dir_owner(p, scratch, "/private/var/installd", 33, 33, 0755, written, skipped, failed);
	bp_ensure_dir_owner(p, scratch, "/private/var/installd/Library", 33, 33, 0755, written, skipped, failed);
	bp_ensure_dir_owner(p, scratch, "/private/var/installd/Library/Caches", 33, 33, 0755, written, skipped, failed);
	bp_ensure_dir_owner(p, scratch, "/private/var/installd/Library/Caches/com.apple.mobile.installd.staging",
	    33, 33, 0755, written, skipped, failed);
}

void
nuwa_boot_prefs_apply(struct proc *p, user_addr_t scratch, int data_readonly)
{
	uint32_t written = 0, skipped = 0, failed = 0;
	if (!p || !scratch || data_readonly) {
		skipped++;
		nuwa_boot_prefs_diag = (failed << 16) | (skipped << 8) | written;
		return;
	}

	/*
	 * Hook point for nuwa boot-time .plist preferences (e.g. text-fixup -> plist
	 * convergence, SpringBoard/Audio/Display preferences). Keep launchd disabled.plist
	 * in package/nuwa-watchdog/nuwa_watchdog_policy.c.
	 */
	/* Keep skip_setup seed's native Apple com.apple.purplebuddy.plist intact. */
	bp_mount_cryptex_os_view(p, scratch);
	bp_ensure_wifi_persist_dirs(p, scratch, &written, &skipped, &failed);
	bp_ensure_installd_dirs(p, scratch, &written, &skipped, &failed);
	bp_drop_user_ls_store(p, scratch, &written, &skipped, &failed);
	bp_clear_stale_wallpaper_cache(p, scratch, &written, &skipped, &failed);
	bp_clear_stale_icons_cache(p, scratch, &written, &skipped, &failed);
	bp_clear_stale_posterboard_cache(p, scratch, &written, &skipped, &failed);
	bp_clear_posterboard_container_store(p, scratch, &written, &skipped, &failed);
	bp_clear_stale_widgets_and_ls_cache(p, scratch, &written, &skipped, &failed);
	bp_clear_stale_mg_cache(p, scratch, &written, &skipped, &failed);
	bp_ensure_no_surface_flush(p, scratch, &written, &skipped, &failed);
	bp_clear_stale_splashboard_snapshots(p, scratch, &written, &skipped, &failed);
	bp_disable_keyboard_prediction(p, scratch, &written, &skipped, &failed);
	bp_trigger_mi_rescan_v2(p, scratch, &written, &skipped, &failed);
	/* One-shot clear of pre-cprotect chronod snapshot-cache so widgets regenerate cleanly. */
	{
		static const char cmark[] = "/private/var/mobile/Library/SpringBoard/.nuwa-chrono-cprotect-v3";
		static const char csrc[]  = "/private/var/mobile/Library/Caches/com.apple.chrono/snapshot-cache";
		static const char cdst[]  = "/private/var/mobile/Library/Caches/com.apple.chrono/snapshot-cache.stale-cp3";
		if (bp_copy_path(scratch, cmark, 0x200) == 0) {
			struct open_args coa = { .path = scratch, .flags = O_RDONLY | O_NOFOLLOW, .mode = 0 };
			int32_t cfd = -1;
			if (open(p, &coa, &cfd) == 0 && cfd >= 0) {
				struct close_args ccl = { .fd = cfd };
				int32_t cres = 0;
				(void)sys_close(p, &ccl, &cres);
				skipped++;
			} else {
				if (bp_copy_path(scratch, csrc, 0x200) == 0 &&
				    bp_copy_path(scratch + 0x200, cdst, 0x200) == 0) {
					struct rename_args ra = { .from = scratch, .to = scratch + 0x200 };
					int32_t rres = 0;
					(void)rename(p, &ra, &rres);
				}
				if (bp_copy_path(scratch, cmark, 0x200) == 0) {
					struct open_args moa = { .path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644 };
					cfd = -1;
					if (open(p, &moa, &cfd) == 0 && cfd >= 0) {
						struct fchown_args fca = { .fd = cfd, .uid = 501, .gid = 501 };
						int32_t cres = 0;
						(void)fchown(p, &fca, &cres);
						struct close_args ccl = { .fd = cfd };
						(void)sys_close(p, &ccl, &cres);
						written++;
					}
				}
			}
		}
	}

	nuwa_boot_prefs_diag = (failed << 16) | (skipped << 8) | written;
}
