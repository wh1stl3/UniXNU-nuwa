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
#include <libkern/libkern.h>

volatile uint32_t nuwa_boot_prefs_diag = 0;

static int
bp_copy_path(user_addr_t dst, const char *path, size_t max_len)
{
	size_t n = strlen(path) + 1;
	if (n > max_len) {
		return ENAMETOOLONG;
	}
	return copyout(path, dst, n);
}

static int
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
				(void)sys_mkdir(p, &ma, &res);
			}
			tmp[i] = saved;
		}
	}
	return 0;
}

static int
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
		.flags = O_WRONLY | O_CREAT | O_TRUNC,
		.mode = mode,
	};
	int32_t fd = -1;
	err = sys_open(p, &oa, &fd);
	if (err || fd < 0) {
		return err ? err : EIO;
	}

	struct write_args wa = { .fd = fd, .cbuf = u_body, .nbyte = xml_len };
	user_ssize_t written = 0;
	err = sys_write(p, &wa, &written);
	if (!err && (size_t)written != xml_len) {
		err = EIO;
	}

	if (!err) {
		struct fchown_args ca = { .fd = fd, .uid = (int)uid, .gid = (int)gid };
		int32_t res = 0;
		(void)sys_fchown(p, &ca, &res);
		struct fchmod_args ma = { .fd = fd, .mode = mode };
		(void)sys_fchmod(p, &ma, &res);
		struct fsync_args fa = { .fd = fd };
		(void)sys_fsync(p, &fa, &res);
	}

	struct close_args cla = { .fd = fd };
	int32_t cres = 0;
	(void)sys_close(p, &cla, &cres);

	if (err) {
		return err;
	}

	struct rename_args ra = { .from = u_tmp, .to = u_dst };
	int32_t rres = 0;
	return sys_rename(p, &ra, &rres);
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
	(void)bp_write_atomic_plist;

	nuwa_boot_prefs_diag = (failed << 16) | (skipped << 8) | written;
}
