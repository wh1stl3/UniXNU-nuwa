// SPDX-License-Identifier: BSD-2-Clause-Patent
#define main nuwa_ark_fixture_original_main
#include "NuwaContainerArkFixture.c"
#undef main

struct crash_sample {
	const char *content;
	size_t size;
	long seconds, nanoseconds;
	int error, unsupported, short_read;
};
static struct crash_sample samples[80];
static unsigned crash_reads, max_crash_read, crash_attrs;
static char large_content[70032];
static struct timespec crash_wall, crash_uptime;

static void nanotime(struct timespec *time) { *time = crash_wall; }
static void nanouptime(struct timespec *time) { *time = crash_uptime; }

static int crash_getattr(vnode_t vp, struct vnode_attr *va, vfs_context_t ctx) {
	struct crash_sample *s = &samples[vp - nodes];
	assert(ctx == &nodes);
	++crash_attrs;
	if (s->error) return s->error;
	va->supported = !s->unsupported;
	va->va_data_size = s->size;
	va->va_modify_time.tv_sec = s->seconds;
	va->va_modify_time.tv_nsec = s->nanoseconds;
	return 0;
}
static int crash_rdwr(int rw, vnode_t vp, char *buf, int len, off_t offset, int seg,
    int flags, void *cred, int *resid, void *proc) {
	struct crash_sample *s = &samples[vp - nodes];
	assert(rw == UIO_READ && !offset && seg == UIO_SYSSPACE && !flags &&
	    cred == &count && !proc && len >= 0);
	++crash_reads;
	if ((unsigned)len > max_crash_read) max_crash_read = (unsigned)len;
	size_t n = s->size < (size_t)len ? s->size : (size_t)len;
	if (s->short_read && n) --n;
	memcpy(buf, s->content, n);
	*resid = len - (int)n;
	return 0;
}
#define vnode_getattr crash_getattr
#define vn_rdwr crash_rdwr
#include "../package/nuwa-data/NuwaCrashLog.h"
#undef vnode_getattr
#undef vn_rdwr

static void cr_reset(void) {
	memset(nodes, 0, sizeof(nodes));
	memset(samples, 0, sizeof(samples));
	memset(&nuwa_cr, 0, sizeof(nuwa_cr));
	memset(nuwa_cr_bytes, 0, sizeof(nuwa_cr_bytes));
	count = gets = puts_count = writes = syncs = closes = open_calls = mkdirs = nameis = readdirs = 0;
	chowns = chmods = truncates = 0;
	fail_readdir = 0;
	crash_reads = max_crash_read = crash_attrs = 0;
	readdir_limit = readdir_last_eof = 0;
	crash_wall = (struct timespec){ 2000, 900000000 };
	crash_uptime = (struct timespec){ 100, 100000000 };
	nuwa_container_ready = 1;
	root = add(NULLVP, "var", VDIR);
}

static vnode_t cr_dir(const char *leaf) {
	vnode_t mobile = child(root, "mobile");
	if (!mobile) mobile = add(root, "mobile", VDIR);
	vnode_t library = child(mobile, "Library");
	if (!library) library = add(mobile, "Library", VDIR);
	vnode_t logs = child(library, "Logs");
	if (!logs) logs = add(library, "Logs", VDIR);
	return add(logs, leaf, VDIR);
}

static vnode_t cr_file(vnode_t dir, const char *name, const char *content,
    size_t size, long seconds, long nanoseconds) {
	vnode_t file = add(dir, name, VREG);
	samples[file - nodes] = (struct crash_sample){
		.content = content, .size = size, .seconds = seconds, .nanoseconds = nanoseconds,
	};
	return file;
}

static void cr_capture(void) {
	nuwa_crash_capture(root, &nodes);
	assert(gets == puts_count);
	assert(!writes && !syncs && !closes && !open_calls && !mkdirs && !nameis);
	assert(!chowns && !chmods && !truncates);
}

static void cr_row(char rows[][120], unsigned cap, unsigned now, unsigned expected) {
	assert(nuwa_crash_rows(rows, cap, now) == expected);
	for (unsigned i = 0; i < expected; ++i) assert(strlen(rows[i]) <= 60);
}

int main(void) {
	char rows[4][120] = {{0}};
	const char report[] =
	    "{\"header\":\"first\"}\n"
	    "{\"name\":\"Spring\\\"Board\",\"exception\":{\"type\":\"EXC_CRASH\","
	    "\"signal\":\"SIGABRT\",\"codes\":\"0x0\"},"
	    "\"termination\":{\"namespace\":\"SIGNAL\",\"code\":6,"
	    "\"indicator\":\"Abort trap: 6\"},\"reasons\":[\"why \\\"quoted\\\"\"],"
	    "\"asi\":{\"libsystem_c.dylib\":[\"abort() called\"],\"other\":[\"line\\nnext\"]},"
	    "\"frames\":[{\"symbol\":\"__pthread_kill\",\"symbolLocation\":8},"
	    "{\"symbol\":\"abort\",\"symbolLocation\":123},"
	    "{\"symbol\":\"s3\"},{\"symbol\":\"s4\"},{\"symbol\":\"s5\"},"
	    "{\"symbol\":\"s6\"},{\"symbol\":\"s7\"}]}";

	cr_reset(); cr_capture(); cr_row(rows, 4, 0, 1);
	assert(!strcmp(rows[0], "CR n=0 sb=-") && !crash_reads);

	cr_reset(); cr_dir("CrashReporter"); cr_capture(); cr_row(rows, 4, 0, 1);
	assert(!strcmp(rows[0], "CR n=0 sb=-") && !crash_reads);

	cr_reset();
	vnode_t fallback = cr_dir("DiagnosticReports");
	cr_file(fallback, "fallback.ips", report, sizeof(report) - 1, 3, 0);
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(strstr(rows[0], "CR n=1") && strstr(rows[0], "f=fallback") &&
	    strstr(rows[0], "sb=-"));
	printf("CR fixture without SB: %s\n", rows[0]);
	assert(!strcmp(rows[1], "CR p1/6 name=Spring\"Board"));
	assert(!strcmp(rows[2], "CR p1/6 type=EXC_CRASH"));
	assert(!strcmp(rows[3], "CR p1/6 signal=SIGABRT"));
	cr_row(rows, 4, 3, 4);
	assert(!strcmp(rows[1], "CR p2/6 codes=0x0"));
	assert(!strcmp(rows[2], "CR p2/6 namespace=SIGNAL"));
	assert(!strcmp(rows[3], "CR p2/6 code=6"));
	cr_row(rows, 4, 6, 4);
	assert(!strcmp(rows[1], "CR p3/6 indicator=Abort trap: 6"));
	assert(!strcmp(rows[2], "CR p3/6 reason=why \"quoted\""));
	assert(!strcmp(rows[3], "CR p3/6 asi1k=libsystem_c.dylib"));
	cr_row(rows, 4, 9, 4);
	assert(!strcmp(rows[1], "CR p4/6 asi1v=abort() called"));
	assert(!strcmp(rows[2], "CR p4/6 asi2k=other"));
	assert(!strcmp(rows[3], "CR p4/6 asi2v=line next"));
	cr_row(rows, 4, 12, 4);
	assert(!strcmp(rows[1], "CR p5/6 sym1=__pthread_kill+8"));
	assert(!strcmp(rows[2], "CR p5/6 sym2=abort+123"));
	assert(!strcmp(rows[3], "CR p5/6 sym3=s3"));
	cr_row(rows, 4, 15, 4);
	assert(!strcmp(rows[1], "CR p6/6 sym4=s4") &&
	    !strcmp(rows[2], "CR p6/6 sym5=s5") &&
	    !strcmp(rows[3], "CR p6/6 sym6=s6"));
	cr_row(rows, 4, 18, 4);
	assert(!strcmp(rows[1], "CR p1/6 name=Spring\"Board"));
	assert(crash_reads == 1);

	cr_reset();
	vnode_t dir = cr_dir("CrashReporter");
	cr_file(dir, "old.ips", "{\"name\":\"old\"}", 14, 10, 1);
	cr_file(dir, "newest.ips", report, sizeof(report) - 1, 10, 2);
	cr_file(dir, "older.ips", "{\"name\":\"older\"}", 16, 9, 999);
	add(dir, "nested", VDIR);
	add(dir, "link.ips", VLNK);
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(nuwa_cr.count == 3 && strstr(rows[0], "f=newest.i") &&
	    !strcmp(rows[1], "CR p1/6 name=Spring\"Board") && crash_reads == 1);

	cr_reset(); dir = cr_dir("CrashReporter");
	const char sb_old[] = "{\"name\":\"old\"}";
	const char sb_new[] = "{\"name\":\"new SB\"}";
	const char latest[] = "{\"name\":\"Latest\"}";
	cr_file(dir, "SpringBoard-old.ips", sb_old, sizeof(sb_old) - 1, 1900, 200000000);
	cr_file(dir, "SpringBoard-new.ips", sb_new, sizeof(sb_new) - 1, 1900, 800000000);
	cr_file(dir, "latest.ips", latest, sizeof(latest) - 1, 1999, 0);
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(nuwa_cr.count == 3 && nuwa_cr.sb_found && nuwa_cr.sb_size == sizeof(sb_new) - 1 &&
	    strstr(rows[0], "f=latest.i") && strstr(rows[0], "sb=17/100") &&
	    !strcmp(rows[1], "CR p1/6 name=Latest") && crash_reads == 1);
	printf("CR fixture latest with SB: %s\n", rows[0]);
	crash_uptime = (struct timespec){ 103, 300000000 };
	cr_row(rows, 4, 3, 4);
	assert(strstr(rows[0], "sb=17/103"));
	printf("CR fixture aged: %s\n", rows[0]);

	cr_reset(); dir = cr_dir("CrashReporter");
	crash_wall = (struct timespec){ 100, 0 };
	cr_file(dir, "SpringBoard-future.ips", sb_new, sizeof(sb_new) - 1, 101, 0);
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(strstr(rows[0], "sb=17/?") && !nuwa_cr.sb_age_valid);

	cr_reset(); dir = cr_dir("CrashReporter");
	cr_file(dir, "SpringBoardHelper-older.ips", sb_new, sizeof(sb_new) - 1, 1900, 0);
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(!nuwa_cr.sb_found && strstr(rows[0], "sb=-"));

	cr_reset(); dir = cr_dir("CrashReporter");
	cr_file(dir, "SpringBoard.ips", sb_new, sizeof(sb_new) - 1, 1900, 0);
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(nuwa_cr.sb_found && strstr(rows[0], "sb=17/100"));

	nuwa_cr.count = 64;
	nuwa_cr.size = nuwa_cr.sb_size = UINT64_MAX;
	nuwa_cr.sb_age_valid = 1;
	nuwa_cr.sb_age_seconds = UINT64_MAX;
	nuwa_cr.sb_age_nanoseconds = 0;
	nuwa_cr.sb_uptime = crash_uptime;
	cr_row(rows, 4, 0, 4);
	assert(strlen(rows[0]) <= 60 && strstr(rows[0], "n=64") &&
	    strstr(rows[0], "sz=18446744073709551615") &&
	    strstr(rows[0], "sb=18446744073709551615/?") && !strstr(rows[0], " f="));

	cr_reset(); dir = cr_dir("CrashReporter");
	cr_file(dir, "old.ips", "{\"name\":\"old\"}", 14, 1, 0);
	vnode_t newer_text = cr_file(dir, "newer.txt", report, sizeof(report) - 1, 99, 0);
	vnode_t newer_upper = cr_file(dir, "newer.IPS", report, sizeof(report) - 1, 100, 0);
	vnode_t newer_mixed = cr_file(dir, "newer.Ips", report, sizeof(report) - 1, 101, 0);
	samples[newer_text - nodes].error = EACCES;
	samples[newer_upper - nodes].error = EACCES;
	samples[newer_mixed - nodes].error = EACCES;
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(nuwa_cr.count == 1 && strstr(rows[0], "f=old.ips") &&
	    !strcmp(rows[1], "CR p1/6 name=old") && crash_attrs == 1 && crash_reads == 1);

	cr_reset(); dir = cr_dir("CrashReporter");
	cr_file(dir, "report.IPS", report, sizeof(report) - 1, 1, 0);
	cr_file(dir, "SpringBoard-ignore.IPS", report, sizeof(report) - 1, 3, 0);
	cr_file(dir, "report.txt", report, sizeof(report) - 1, 2, 0);
	add(dir, "folder.ips", VDIR);
	add(dir, "link.ips", VLNK);
	cr_capture(); cr_row(rows, 4, 0, 1);
	assert(!strcmp(rows[0], "CR n=0 sb=-") && !crash_attrs && !crash_reads);

	for (unsigned extra = 0; extra <= 2; ++extra) {
		cr_reset(); dir = cr_dir("CrashReporter");
		vnode_t first = cr_file(dir, "old.ips", "{\"name\":\"old\"}", 14, 1, 0);
		if (extra == 2) samples[first - nodes].error = EACCES;
		for (unsigned i = 0; i < NUWA_CR_ENTRY_LIMIT - 1; ++i) {
			char name[80];
			snprintf(name, sizeof(name), "skip-%02u-abcdefghijklmnopqrstuvwxyz.txt", i);
			cr_file(dir, name, "", 0, 2, 0);
		}
		if (extra) {
			vnode_t beyond = cr_file(dir, "latest.ips", report, sizeof(report) - 1, 99, 0);
			samples[beyond - nodes].error = EACCES;
		}
		cr_capture();
		assert(readdirs >= 2 && readdirs <= NUWA_CR_ENTRY_LIMIT && crash_attrs == 1);
		if (extra == 2) {
			cr_row(rows, 4, 0, 1);
			assert(!strcmp(rows[0], "CR n>=0 trunc err=13") && nuwa_cr.truncated &&
			    nuwa_cr.error == EACCES && !crash_reads);
		} else if (extra) {
			cr_row(rows, 4, 0, 1);
			assert(!strcmp(rows[0], "CR n>=1 trunc") && nuwa_cr.truncated &&
			    !nuwa_cr.error && !crash_reads);
		} else {
			cr_row(rows, 4, 0, 4);
			assert(!nuwa_cr.truncated && nuwa_cr.count == 1 &&
			    strstr(rows[0], "f=old.ips") && crash_reads == 1);
		}
	}

	for (unsigned extra = 0; extra <= 1; ++extra) {
		cr_reset(); dir = cr_dir("CrashReporter");
		for (unsigned i = 0; i < NUWA_CR_ENTRY_LIMIT - 1; ++i) {
			char name[32];
			snprintf(name, sizeof(name), "report-%02u.ips", i);
			cr_file(dir, name, "{\"name\":\"old\"}", 14, 1, 0);
		}
		vnode_t boundary = cr_file(dir, "boundary.ips", report, sizeof(report) - 1, 2, 0);
		boundary->dirent_unknown = 1;
		boundary->lookup_error = EACCES;
		if (extra) cr_file(dir, "later.ips", report, sizeof(report) - 1, 3, 0);
		readdir_limit = 1;
		cr_capture(); cr_row(rows, 4, 0, 1);
		assert(readdirs == NUWA_CR_ENTRY_LIMIT && readdir_last_eof == !extra);
		assert(nuwa_cr.count == 63 && crash_attrs == 63 && !crash_reads);
		if (extra) {
			assert(!strcmp(rows[0], "CR n>=63 trunc err=13") &&
			    nuwa_cr.truncated && nuwa_cr.error == EACCES);
		} else {
			assert(!strcmp(rows[0], "CR err=13") &&
			    !nuwa_cr.truncated && nuwa_cr.error == EACCES);
		}
	}

	cr_reset(); dir = cr_dir("CrashReporter");
	cr_file(dir, "empty.ips", "plain text", 10, 1, 0);
	cr_capture(); cr_row(rows, 4, 0, 1);
	assert(!strcmp(rows[0], "CR n=1 sz=10 f=empty.ip sb=- parse=?"));

	cr_reset(); dir = cr_dir("CrashReporter");
	const char sparse[] = "{\"threads\":[{\"name\":\"wrong\"}],\"na\\u006de\":\"A\\\"B\","
	    "\"message\":\"\\\"signal\\\":\\\"BAD\\\"\"}";
	cr_file(dir, "sparse.ips", sparse, sizeof(sparse) - 1, 1, 0);
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(!strcmp(rows[1], "CR p1/6 name=A\"B") &&
	    !strcmp(rows[2], "CR p1/6 type=?") &&
	    !strcmp(rows[3], "CR p1/6 signal=?"));
	cr_row(rows, 2, 3, 2);
	assert(!strcmp(rows[1], "CR p2/18 type=?"));

	cr_reset(); dir = cr_dir("CrashReporter");
	const char reason_string[] = "{\"reasons\":\"single \\\"reason\\\"\"}";
	cr_file(dir, "reason.ips", reason_string, sizeof(reason_string) - 1, 1, 0);
	cr_capture(); cr_row(rows, 4, 6, 4);
	assert(!strcmp(rows[2], "CR p3/6 reason=single \"reason\""));

	cr_reset(); dir = cr_dir("CrashReporter");
	const char long_value[] =
	    "{\"name\":\"123456789012345678901234567890123456789012345\","
	    "\"frames\":[{\"symbol\":\"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV\","
	    "\"symbolLocation\":123}]}";
	cr_file(dir, "long.ips", long_value, sizeof(long_value) - 1, 1, 0);
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(strlen(nuwa_cr.field[0]) == 40);
	assert(strlen(nuwa_cr.field[12]) == 40 && strstr(nuwa_cr.field[12], "+123"));

	cr_reset(); dir = cr_dir("CrashReporter");
	memset(large_content, ' ', sizeof(large_content));
	const char prefix[] = "{\"name\":\"large\",\"frames\":[{\"symbol\":\"first\",\"symbolLocation\":42},";
	memcpy(large_content, prefix, sizeof(prefix) - 1);
	cr_file(dir, "large.ips", large_content, sizeof(large_content), 1, 0);
	cr_capture(); cr_row(rows, 4, 12, 4);
	assert(max_crash_read == 65536 && crash_reads == 1 && nuwa_cr.partial);
	assert(!strcmp(rows[1], "CR p5/6 sym1=first+42"));

	cr_reset(); dir = cr_dir("CrashReporter");
	const char short_report[] = "{\"name\":\"short\"}";
	vnode_t short_file = cr_file(dir, "short.ips", short_report, sizeof(short_report) - 1, 1, 0);
	samples[short_file - nodes].short_read = 1;
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(nuwa_cr.partial && !strcmp(rows[1], "CR p1/6 name=short"));

	cr_reset(); dir = cr_dir("CrashReporter");
	char deep[256];
	size_t pos = (size_t)snprintf(deep, sizeof(deep), "{\"name\":\"depth\",\"exception\":");
	for (unsigned i = 0; i < 33; ++i) { memcpy(deep + pos, "{\"x\":", 5); pos += 5; }
	memcpy(deep + pos, "{\"type\":\"BAD\"}", 14); pos += 14;
	for (unsigned i = 0; i < 33; ++i) deep[pos++] = '}';
	deep[pos++] = '}';
	cr_file(dir, "deep.ips", deep, pos, 1, 0);
	cr_capture(); cr_row(rows, 4, 0, 4);
	assert(!strcmp(rows[1], "CR p1/6 name=depth") && !strcmp(rows[2], "CR p1/6 type=?"));

	cr_reset(); dir = cr_dir("CrashReporter");
	vnode_t fallback_unused = cr_dir("DiagnosticReports");
	cr_file(fallback_unused, "not-selected.ips", report, sizeof(report) - 1, 1, 0);
	cr_capture(); cr_row(rows, 4, 0, 1);
	assert(!strcmp(rows[0], "CR n=0 sb=-"));

	cr_reset(); dir = cr_dir("CrashReporter");
	vnode_t denied = cr_file(dir, "denied.ips", report, sizeof(report) - 1, 1, 0);
	samples[denied - nodes].error = EACCES;
	cr_capture(); cr_row(rows, 4, 0, 1);
	assert(!strcmp(rows[0], "CR err=13") && !crash_reads);

	cr_reset(); dir = cr_dir("CrashReporter");
	vnode_t unsupported = cr_file(dir, "unknown.ips", report, sizeof(report) - 1, 1, 0);
	samples[unsupported - nodes].unsupported = 1;
	cr_capture(); cr_row(rows, 4, 0, 1);
	assert(nuwa_cr.error == ENOTSUP && !crash_reads);

	cr_reset(); dir = cr_dir("CrashReporter");
	vnode_t foreign = cr_file(dir, "foreign.ips", report, sizeof(report) - 1, 1, 0);
	foreign->mount = 2;
	cr_capture(); cr_row(rows, 4, 0, 1);
	assert(nuwa_cr.error == EXDEV && !crash_reads);

	puts("CR VFS: .ips bounds, latest/SpringBoard selection, age, escaping and pagination self-checked");
	return 0;
}
