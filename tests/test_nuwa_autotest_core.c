/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan + UBSan unit tests for NuwaAutotestCore (VFS whitelist, HID clamp, CRC32, FrameTrace). */
#define NUWA_HOST_TEST 1
#include "../package/nuwa-usb-debug/NuwaAutotestCore.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_vfs_whitelist(void) {
	/* Valid roots & subpaths */
	assert(nuwa_vfs_path_allowed("/private/var/log"));
	assert(nuwa_vfs_path_allowed("/private/var/log/system.log"));
	assert(nuwa_vfs_path_allowed("/private/var/mobile/Library/Logs"));
	assert(nuwa_vfs_path_allowed("/private/var/mobile/Library/Logs/CrashReporter/PosterBoard.ips"));
	assert(nuwa_vfs_path_allowed("/Library/Logs/CrashReporter"));
	assert(nuwa_vfs_path_allowed("/private/var/db/diagnostics/Persist"));
	/* Filenames containing ".." as substring (not path component) are allowed */
	assert(nuwa_vfs_path_allowed("/private/var/log/foo..bar.log"));

	/* Blocked paths, prefix spoofing, traversal, control chars */
	assert(!nuwa_vfs_path_allowed(NULL));
	assert(!nuwa_vfs_path_allowed(""));
	assert(!nuwa_vfs_path_allowed("private/var/log"));
	assert(!nuwa_vfs_path_allowed("/etc/passwd"));
	assert(!nuwa_vfs_path_allowed("/private/var/log2/secret"));
	assert(!nuwa_vfs_path_allowed("/private/var/log/.."));
	assert(!nuwa_vfs_path_allowed("/private/var/log/../mobile/keychain"));
	assert(!nuwa_vfs_path_allowed("/Library/Logs/../../etc/master.passwd"));
	assert(!nuwa_vfs_path_allowed("/private/var/log/bad\nfile"));
	assert(!nuwa_vfs_path_allowed("/private/var/log/bad\\file"));
	char overlong[300];
	memset(overlong, 'a', sizeof(overlong) - 1);
	memcpy(overlong, "/private/var/log/", 17);
	overlong[sizeof(overlong) - 1] = '\0';
	assert(!nuwa_vfs_path_allowed(overlong));
}

static void test_hid_clamp_scale(void) {
	uint16_t hx = 0, hy = 0;
	nuwa_hid_clamp_scale(-100, -50, &hx, &hy);
	assert(hx == 0 && hy == 0);

	nuwa_hid_clamp_scale(0, 0, &hx, &hy);
	assert(hx == 0 && hy == 0);

	nuwa_hid_clamp_scale(1439, 3199, &hx, &hy);
	assert(hx == NUWA_HID_MAX && hy == NUWA_HID_MAX);

	nuwa_hid_clamp_scale(9999, 9999, &hx, &hy);
	assert(hx == NUWA_HID_MAX && hy == NUWA_HID_MAX);

	nuwa_hid_clamp_scale(720, 1600, &hx, &hy);
	assert(hx >= 16380 && hx <= 16400);
	assert(hy >= 16380 && hy <= 16400);
}

static void test_crc32(void) {
	/* Standard IEEE 802.3 CRC32("123456789") == 0xCBF43926 */
	const char *vec = "123456789";
	uint32_t c = nuwa_crc32_update(0xFFFFFFFFu, vec, 9u);
	assert(nuwa_crc32_finish(c) == 0xCBF43926u);

	/* Incremental split */
	uint32_t c2 = nuwa_crc32_update(0xFFFFFFFFu, vec, 4u);
	c2 = nuwa_crc32_update(c2, vec + 4, 5u);
	assert(nuwa_crc32_finish(c2) == 0xCBF43926u);
}

static void test_frame_trace(void) {
	/* Disabled by default: emits are no-ops */
	nuwa_trace_stop();
	nuwa_trace_emit_ts(100ULL, NUWA_TR_TOUCH, 1u, 10u, 20ULL);
	assert(nuwa_trace_count() == 0u);

	/* Start, emit 5, stop */
	nuwa_trace_start();
	for (uint32_t i = 0u; i < 5u; ++i) {
		nuwa_trace_emit_ts(1000ULL + i, NUWA_TR_DPU, (uint16_t)i, i * 2u, i * 10ULL);
	}
	nuwa_trace_stop();
	nuwa_trace_emit_ts(9999ULL, NUWA_TR_GPU, 9u, 9u, 9ULL); /* ignored after stop */
	assert(nuwa_trace_count() == 5u);

	struct nuwa_trace_entry out[8];
	uint32_t n = nuwa_trace_copy_out(out, 8u);
	assert(n == 5u);
	for (uint32_t i = 0u; i < 5u; ++i) {
		assert(out[i].ts_ticks == 1000ULL + i);
		assert(out[i].cat == NUWA_TR_DPU);
		assert(out[i].op == i);
		assert(out[i].arg0 == i * 2u);
		assert(out[i].arg1 == i * 10ULL);
	}

	/* Wraparound past NUWA_TRACE_CAP (4096) keeps newest 4096 in chronological order */
	nuwa_trace_start();
	for (uint32_t i = 0u; i < NUWA_TRACE_CAP + 37u; ++i) {
		nuwa_trace_emit_ts(50000ULL + i, NUWA_TR_CPU, 1u, i, 0ULL);
	}
	nuwa_trace_stop();
	assert(nuwa_trace_count() == NUWA_TRACE_CAP);
	static struct nuwa_trace_entry full[NUWA_TRACE_CAP];
	uint32_t n2 = nuwa_trace_copy_out(full, NUWA_TRACE_CAP);
	assert(n2 == NUWA_TRACE_CAP);
	assert(full[0].arg0 == 37u);
	assert(full[NUWA_TRACE_CAP - 1u].arg0 == NUWA_TRACE_CAP + 36u);
}

int main(void) {
	test_vfs_whitelist();
	test_hid_clamp_scale();
	test_crc32();
	test_frame_trace();
	printf("test_nuwa_autotest_core: ALL PASS (ASan+UBSan)\n");
	return 0;
}
