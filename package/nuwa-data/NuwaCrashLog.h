// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef NUWA_CRASH_LOG_H
#define NUWA_CRASH_LOG_H

#define NUWA_CR_READ_LIMIT 65536u
#define NUWA_CR_VALUE_LIMIT 40u
#define NUWA_CR_DEPTH_LIMIT 32u
#define NUWA_CR_FIELD_COUNT 18u
#define NUWA_CR_ENTRY_LIMIT 64u

struct nuwa_cr_result {
	unsigned count, parsed, partial, truncated, sb_found, sb_age_valid;
	uint64_t size, sb_size, sb_age_seconds;
	long sb_age_nanoseconds;
	struct timespec sb_uptime;
	int error;
	char filename[9];
	char field[NUWA_CR_FIELD_COUNT][NUWA_CR_VALUE_LIMIT + 1];
};

struct nuwa_cr_scan {
	vnode_t newest;
	uint64_t size, sb_size;
	struct timespec modified, sb_modified;
	unsigned sb_found;
	int error;
	char filename[9];
};

static struct nuwa_cr_result nuwa_cr;
static char nuwa_cr_bytes[NUWA_CR_READ_LIMIT];

static const char *
nuwa_cr_space(const char *p, const char *end)
{
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
		++p;
	}
	return p;
}

static int
nuwa_cr_hex(unsigned char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static const char *
nuwa_cr_string(const char *p, const char *end, char *out, size_t cap)
{
	size_t n = 0;

	if (p == end || *p++ != '"') return NULL;
	while (p < end) {
		unsigned char c = (unsigned char)*p++;
		if (c == '"') {
			if (cap) out[n] = 0;
			return p;
		}
		if (c == '\\') {
			if (p == end) return NULL;
			c = (unsigned char)*p++;
			if (c == 'u') {
				unsigned value = 0;
				if (end - p < 4) return NULL;
				for (unsigned i = 0; i < 4; ++i) {
					int digit = nuwa_cr_hex((unsigned char)*p++);
					if (digit < 0) return NULL;
					value = (value << 4) | (unsigned)digit;
				}
				c = value >= 32 && value <= 126 ? (unsigned char)value : '?';
			} else if (c == 'n' || c == 'r' || c == 't' || c == 'b' || c == 'f') {
				c = ' ';
			} else if (c != '"' && c != '\\' && c != '/') {
				return NULL;
			}
		}
		if (c < 32 || c > 126) c = '?';
		if (cap && n + 1 < cap) out[n++] = (char)c;
	}
	return NULL;
}

static const char *
nuwa_cr_end_status(const char *p, const char *end, int *incomplete)
{
	char stack[NUWA_CR_DEPTH_LIMIT];
	unsigned depth = 0;

	*incomplete = 0;
	p = nuwa_cr_space(p, end);
	if (p == end) {
		*incomplete = 1;
		return NULL;
	}
	if (*p == '"') {
		const char *next = nuwa_cr_string(p, end, NULL, 0);
		if (!next) *incomplete = 1;
		return next;
	}
	if (*p != '{' && *p != '[') {
		const char *start = p;
		while (p < end && *p != ',' && *p != '}' && *p != ']' &&
		    *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') ++p;
		return p == start ? NULL : p;
	}
	while (p < end) {
		char c = *p++;
		if (c == '"') {
			p = nuwa_cr_string(p - 1, end, NULL, 0);
			if (!p) {
				*incomplete = 1;
				return NULL;
			}
		} else if (c == '{' || c == '[') {
			if (depth == NUWA_CR_DEPTH_LIMIT) return NULL;
			stack[depth++] = c == '{' ? '}' : ']';
		} else if (c == '}' || c == ']') {
			if (!depth || stack[--depth] != c) return NULL;
			if (!depth) return p;
		}
	}
	*incomplete = 1;
	return NULL;
}

static const char *
nuwa_cr_end(const char *p, const char *end)
{
	int incomplete;
	return nuwa_cr_end_status(p, end, &incomplete);
}

static const char *
nuwa_cr_key(const char *p, const char *end, const char *key)
{
	while (p < end) {
		if (*p != '"') {
			++p;
			continue;
		}
		char name[NUWA_CR_VALUE_LIMIT + 1];
		const char *next = nuwa_cr_string(p, end, name, sizeof(name));
		if (!next) return NULL;
		const char *colon = nuwa_cr_space(next, end);
		if (colon < end && *colon == ':' && !strcmp(name, key))
			return nuwa_cr_space(colon + 1, end);
		p = next;
	}
	return NULL;
}

static const char *
nuwa_cr_top_key(const char *p, const char *end, const char *key)
{
	char stack[NUWA_CR_DEPTH_LIMIT];
	unsigned depth = 0;

	while (p < end) {
		char c = *p++;
		if (c == '"') {
			char name[NUWA_CR_VALUE_LIMIT + 1];
			const char *next = nuwa_cr_string(p - 1, end, name, sizeof(name));
			if (!next) return NULL;
			const char *colon = nuwa_cr_space(next, end);
			if (depth == 1 && colon < end && *colon == ':' && !strcmp(name, key))
				return nuwa_cr_space(colon + 1, end);
			p = next;
		} else if (c == '{' || c == '[') {
			if (depth == NUWA_CR_DEPTH_LIMIT) return NULL;
			stack[depth++] = c == '{' ? '}' : ']';
		} else if (c == '}' || c == ']') {
			if (!depth || stack[--depth] != c) return NULL;
		}
	}
	return NULL;
}

static int
nuwa_cr_value(const char *p, const char *end, char out[NUWA_CR_VALUE_LIMIT + 1])
{
	const char *last;
	char value[NUWA_CR_VALUE_LIMIT + 1];
	size_t n = 0;

	if (!p || p >= end) return 0;
	if (*p == '"') {
		if (!nuwa_cr_string(p, end, value, sizeof(value))) return 0;
		snprintf(out, NUWA_CR_VALUE_LIMIT + 1, "%s", value);
		return 1;
	}
	last = nuwa_cr_end(p, end);
	if (!last) return 0;
	while (p < last && n < NUWA_CR_VALUE_LIMIT) {
		unsigned char c = (unsigned char)*p++;
		out[n++] = c >= 32 && c <= 126 ? (char)c : ' ';
	}
	out[n] = 0;
	return n != 0;
}

static int
nuwa_cr_section(const char *p, const char *end, const char *key, char open,
    const char **first, const char **last)
{
	int incomplete;
	p = nuwa_cr_key(p, end, key);
	if (!p || p == end || *p != open) return 0;
	const char *close = nuwa_cr_end_status(p, end, &incomplete);
	if (!close && !(nuwa_cr.partial && incomplete)) return 0;
	*last = close ? close - 1 : end;
	*first = p;
	return 1;
}

static void
nuwa_cr_field(const char *start, const char *end, const char *key, unsigned index)
{
	if (nuwa_cr_value(nuwa_cr_key(start, end, key), end, nuwa_cr.field[index]))
		++nuwa_cr.parsed;
}

static int
nuwa_cr_first_string(const char *p, const char *end, char out[NUWA_CR_VALUE_LIMIT + 1])
{
	char value[NUWA_CR_VALUE_LIMIT + 1];
	while (p < end && *p != '"') ++p;
	if (p == end || !nuwa_cr_string(p, end, value, sizeof(value))) return 0;
	snprintf(out, NUWA_CR_VALUE_LIMIT + 1, "%s", value);
	return 1;
}

static void
nuwa_cr_asi(const char *p, const char *end)
{
	const char *first, *last;
	if (!nuwa_cr_section(p, end, "asi", '{', &first, &last)) return;
	p = first + 1;
	for (unsigned i = 0; i < 2; ++i) {
		char key[NUWA_CR_VALUE_LIMIT + 1];
		p = nuwa_cr_space(p, last);
		if (p < last && *p == ',') p = nuwa_cr_space(p + 1, last);
		if (p >= last || *p != '"') return;
		const char *next = nuwa_cr_string(p, last, key, sizeof(key));
		if (!next) return;
		snprintf(nuwa_cr.field[8 + i * 2], NUWA_CR_VALUE_LIMIT + 1, "%s", key);
		++nuwa_cr.parsed;
		p = nuwa_cr_space(next, last);
		if (p >= last || *p++ != ':') return;
		p = nuwa_cr_space(p, last);
		next = nuwa_cr_end(p, last);
		if (!next) return;
		if ((*p == '[' || *p == '{') ?
		    nuwa_cr_first_string(p + 1, next - 1, nuwa_cr.field[9 + i * 2]) :
		    nuwa_cr_value(p, next, nuwa_cr.field[9 + i * 2])) ++nuwa_cr.parsed;
		p = next;
	}
}

static void
nuwa_cr_frames(const char *p, const char *end)
{
	const char *first, *last;
	unsigned found = 0;

	if (!nuwa_cr_section(p, end, "frames", '[', &first, &last)) return;
	p = first + 1;
	while (p < last && found < 6) {
		p = nuwa_cr_space(p, last);
		if (p < last && *p == ',') p = nuwa_cr_space(p + 1, last);
		if (p >= last) break;
		const char *next = nuwa_cr_end(p, last);
		if (!next) break;
		if (*p == '{') {
			char symbol[NUWA_CR_VALUE_LIMIT + 1], offset[NUWA_CR_VALUE_LIMIT + 1];
			if (nuwa_cr_value(nuwa_cr_key(p, next, "symbol"), next, symbol)) {
				char *out = nuwa_cr.field[12 + found++];
				if (nuwa_cr_value(nuwa_cr_key(p, next, "symbolLocation"), next, offset)) {
					size_t len = strlen(offset);
					if (len > NUWA_CR_VALUE_LIMIT - 2) len = NUWA_CR_VALUE_LIMIT - 2;
					snprintf(out, NUWA_CR_VALUE_LIMIT + 1, "%.*s+%.*s",
					    (int)(NUWA_CR_VALUE_LIMIT - len - 1), symbol, (int)len, offset);
				} else {
					snprintf(out, NUWA_CR_VALUE_LIMIT + 1, "%s", symbol);
				}
				++nuwa_cr.parsed;
			}
		}
		p = next;
	}
}

static void
nuwa_cr_parse(const char *bytes, size_t size)
{
	const char *first, *last, *end = bytes + size;
	for (unsigned i = 0; i < NUWA_CR_FIELD_COUNT; ++i)
		snprintf(nuwa_cr.field[i], sizeof(nuwa_cr.field[i]), "?");
	if (nuwa_cr_value(nuwa_cr_top_key(bytes, end, "name"), end, nuwa_cr.field[0]))
		++nuwa_cr.parsed;
	if (nuwa_cr_section(bytes, end, "exception", '{', &first, &last)) {
		nuwa_cr_field(first, last, "type", 1);
		nuwa_cr_field(first, last, "signal", 2);
		nuwa_cr_field(first, last, "codes", 3);
	}
	if (nuwa_cr_section(bytes, end, "termination", '{', &first, &last)) {
		nuwa_cr_field(first, last, "namespace", 4);
		nuwa_cr_field(first, last, "code", 5);
		nuwa_cr_field(first, last, "indicator", 6);
	}
	if ((nuwa_cr_section(bytes, end, "reasons", '[', &first, &last) ||
	    nuwa_cr_section(bytes, end, "reasons", '{', &first, &last)) &&
	    nuwa_cr_first_string(first + 1, last, nuwa_cr.field[7])) {
		++nuwa_cr.parsed;
	} else {
		const char *reason = nuwa_cr_key(bytes, end, "reasons");
		if (reason && reason < end && *reason == '"' &&
		    nuwa_cr_value(reason, end, nuwa_cr.field[7])) ++nuwa_cr.parsed;
	}
	nuwa_cr_asi(bytes, end);
	nuwa_cr_frames(bytes, end);
}

static void
nuwa_cr_visit(vnode_t parent, const char *name, size_t length, int isdir,
    vfs_context_t ctx, void *arg)
{
	struct nuwa_cr_scan *scan = arg;
	struct vnode_attr va;
	vnode_t vp = NULLVP;
	int error;

	if (isdir || scan->error || length < 4 ||
	    memcmp(name + length - 4, ".ips", 4)) return;
	error = vnode_lookupat(name, VNODE_LOOKUP_NOFOLLOW, &vp, ctx, parent);
	if (!error && vnode_mount(vp) != vnode_mount(parent)) error = EXDEV;
	if (!error && vnode_vtype(vp) != VREG) goto done;
	if (!error) {
		VATTR_INIT(&va);
		VATTR_WANTED(&va, va_data_size);
		VATTR_WANTED(&va, va_modify_time);
		error = vnode_getattr(vp, &va, ctx);
		if (!error && (!VATTR_IS_SUPPORTED(&va, va_data_size) ||
		    !VATTR_IS_SUPPORTED(&va, va_modify_time))) error = ENOTSUP;
	}
	if (!error) {
		++nuwa_cr.count;
		if (length > sizeof("SpringBoard") - 1 &&
		    !memcmp(name, "SpringBoard", sizeof("SpringBoard") - 1) &&
		    (name[sizeof("SpringBoard") - 1] == '-' ||
		    name[sizeof("SpringBoard") - 1] == '_' ||
		    (length == sizeof("SpringBoard") - 1 + 4 &&
		    name[sizeof("SpringBoard") - 1] == '.')) &&
		    (!scan->sb_found || va.va_modify_time.tv_sec > scan->sb_modified.tv_sec ||
		    (va.va_modify_time.tv_sec == scan->sb_modified.tv_sec &&
		    va.va_modify_time.tv_nsec > scan->sb_modified.tv_nsec))) {
			scan->sb_found = 1;
			scan->sb_modified = va.va_modify_time;
			scan->sb_size = va.va_data_size;
		}
		if (!scan->newest || va.va_modify_time.tv_sec > scan->modified.tv_sec ||
		    (va.va_modify_time.tv_sec == scan->modified.tv_sec &&
		    va.va_modify_time.tv_nsec > scan->modified.tv_nsec)) {
			if (scan->newest) vnode_put(scan->newest);
			scan->newest = vp;
			vp = NULLVP;
			scan->modified = va.va_modify_time;
			scan->size = va.va_data_size;
			for (unsigned i = 0; i < 8 && i < length; ++i) {
				unsigned char c = (unsigned char)name[i];
				scan->filename[i] = c >= 33 && c <= 126 ? (char)c : '?';
				scan->filename[i + 1] = 0;
			}
		}
	}
done:
	if (vp) vnode_put(vp);
	if (error && !scan->error) scan->error = error;
}

static void
nuwa_crash_capture(vnode_t root, vfs_context_t ctx)
{
	static const char *const primary[] = { "mobile", "Library", "Logs", "CrashReporter" };
	static const char *const fallback[] = { "mobile", "Library", "Logs", "DiagnosticReports" };
	struct nuwa_cr_scan scan = { 0 };
	vnode_t parent = NULLVP;
	unsigned processed = 0, truncated = 0;
	int error, resid = 0;

	error = nuwa_container_parent(root, ctx, primary, 4, &parent);
	if (error == ENOENT) error = nuwa_container_parent(root, ctx, fallback, 4, &parent);
	if (error == ENOENT) return;
	if (!error) error = nuwa_dir_scan(parent, ctx, NUWA_CR_ENTRY_LIMIT, nuwa_cr_visit, &scan,
	    &processed, &truncated);
	if (parent) vnode_put(parent);
	if (!error) error = scan.error;
	nuwa_cr.truncated = truncated;
	if (!error && !truncated && scan.newest) {
		size_t length = scan.size < NUWA_CR_READ_LIMIT ? (size_t)scan.size : NUWA_CR_READ_LIMIT;
		nuwa_cr.size = scan.size;
		memcpy(nuwa_cr.filename, scan.filename, sizeof(nuwa_cr.filename));
		if (scan.sb_found) {
			struct timespec wall;
			nanotime(&wall);
			nanouptime(&nuwa_cr.sb_uptime);
			nuwa_cr.sb_found = 1;
			nuwa_cr.sb_size = scan.sb_size;
			if (wall.tv_sec >= 0 && scan.sb_modified.tv_sec >= 0 &&
			    wall.tv_nsec >= 0 && wall.tv_nsec < 1000000000L &&
			    scan.sb_modified.tv_nsec >= 0 && scan.sb_modified.tv_nsec < 1000000000L &&
			    (wall.tv_sec > scan.sb_modified.tv_sec ||
			    (wall.tv_sec == scan.sb_modified.tv_sec &&
			    wall.tv_nsec >= scan.sb_modified.tv_nsec))) {
				nuwa_cr.sb_age_valid = 1;
				nuwa_cr.sb_age_seconds = (uint64_t)wall.tv_sec -
				    (uint64_t)scan.sb_modified.tv_sec;
				nuwa_cr.sb_age_nanoseconds = wall.tv_nsec - scan.sb_modified.tv_nsec;
				if (nuwa_cr.sb_age_nanoseconds < 0) {
					--nuwa_cr.sb_age_seconds;
					nuwa_cr.sb_age_nanoseconds += 1000000000L;
				}
			}
		}
		if (length) {
			error = vn_rdwr(UIO_READ, scan.newest, nuwa_cr_bytes, (int)length, 0,
			    UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid, PROC_NULL);
			if (!error && (resid < 0 || (size_t)resid > length)) error = EIO;
			if (!error) {
				nuwa_cr.partial = scan.size > length - (size_t)resid;
				nuwa_cr_parse(nuwa_cr_bytes, length - (size_t)resid);
			}
		}
	}
	if (scan.newest) vnode_put(scan.newest);
	nuwa_cr.error = error;
}

static int
nuwa_cr_sb_age(uint64_t *age)
{
	struct timespec current;
	uint64_t elapsed, extra;
	long nanos;

	if (!nuwa_cr.sb_age_valid) return 0;
	nanouptime(&current);
	if (current.tv_sec < nuwa_cr.sb_uptime.tv_sec ||
	    (current.tv_sec == nuwa_cr.sb_uptime.tv_sec &&
	    current.tv_nsec < nuwa_cr.sb_uptime.tv_nsec)) return 0;
	elapsed = (uint64_t)current.tv_sec - (uint64_t)nuwa_cr.sb_uptime.tv_sec;
	nanos = current.tv_nsec - nuwa_cr.sb_uptime.tv_nsec;
	if (nanos < 0) { --elapsed; nanos += 1000000000L; }
	extra = (uint64_t)(nanos + nuwa_cr.sb_age_nanoseconds >= 1000000000L);
	if (elapsed > ~(uint64_t)0 - nuwa_cr.sb_age_seconds ||
	    extra > ~(uint64_t)0 - nuwa_cr.sb_age_seconds - elapsed) return 0;
	*age = nuwa_cr.sb_age_seconds + elapsed + extra;
	return 1;
}

static void
nuwa_cr_summary(char row[120])
{
	char sb[48], text[160];
	uint64_t age;
	int length;
	const char *parse = nuwa_cr.parsed ? "" : " parse=?";

	if (!nuwa_cr.count) {
		snprintf(row, 61, "CR n=0 sb=-");
		return;
	}
	if (!nuwa_cr.sb_found) {
		snprintf(sb, sizeof(sb), "-");
	} else if (nuwa_cr_sb_age(&age)) {
		snprintf(sb, sizeof(sb), "%llu/%llu", (unsigned long long)nuwa_cr.sb_size,
		    (unsigned long long)age);
	} else {
		snprintf(sb, sizeof(sb), "%llu/?", (unsigned long long)nuwa_cr.sb_size);
	}
	length = snprintf(text, sizeof(text), "CR n=%u sz=%llu f=%.8s sb=%s%s",
	    nuwa_cr.count, (unsigned long long)nuwa_cr.size, nuwa_cr.filename, sb, parse);
	if (length > 60) {
		length = snprintf(text, sizeof(text), "CR n=%u sz=%llu sb=%s%s",
		    nuwa_cr.count, (unsigned long long)nuwa_cr.size, sb, parse);
	}
	if (length > 60 && nuwa_cr.sb_found) {
		snprintf(sb, sizeof(sb), "%llu/?", (unsigned long long)nuwa_cr.sb_size);
		length = snprintf(text, sizeof(text), "CR n=%u sz=%llu sb=%s%s",
		    nuwa_cr.count, (unsigned long long)nuwa_cr.size, sb, parse);
	}
	if (length > 60) {
		snprintf(text, sizeof(text), "CR n=%u sz=%llu sb=%s",
		    nuwa_cr.count, (unsigned long long)nuwa_cr.size, sb);
	}
	snprintf(row, 61, "%.60s", text);
}

unsigned
nuwa_crash_rows(char rows[][120], unsigned cap, unsigned now)
{
	static const char *const labels[NUWA_CR_FIELD_COUNT] = {
		"name", "type", "signal", "codes", "namespace", "code", "indicator",
		"reason", "asi1k", "asi1v", "asi2k", "asi2v",
		"sym1", "sym2", "sym3", "sym4", "sym5", "sym6",
	};
	if (!cap || !__atomic_load_n(&nuwa_container_ready, __ATOMIC_ACQUIRE)) return 0;
	if (nuwa_cr.truncated) {
		if (nuwa_cr.error)
			snprintf(rows[0], 61, "CR n>=%u trunc err=%d", nuwa_cr.count, nuwa_cr.error);
		else
			snprintf(rows[0], 61, "CR n>=%u trunc", nuwa_cr.count);
		return 1;
	}
	if (nuwa_cr.error) {
		snprintf(rows[0], 61, "CR err=%d", nuwa_cr.error);
		return 1;
	}
	nuwa_cr_summary(rows[0]);
	if (!nuwa_cr.count || !nuwa_cr.parsed || cap == 1) return 1;
	unsigned per_page = cap - 1 < 3 ? cap - 1 : 3;
	unsigned pages = (NUWA_CR_FIELD_COUNT + per_page - 1) / per_page;
	unsigned page = (now / 3) % pages;
	unsigned n = 1;
	for (unsigned i = page * per_page; i < NUWA_CR_FIELD_COUNT && n <= per_page; ++i) {
		snprintf(rows[n++], 61, "CR p%u/%u %s=%.40s", page + 1, pages,
		    labels[i], nuwa_cr.field[i]);
	}
	return n;
}
#endif
