// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef NUWA_CONTAINER_ARK_H
#define NUWA_CONTAINER_ARK_H

#define NUWA_ARK_ID "com.apple.mobileactivationd"
#define NUWA_ARK_LIMIT 16u
#define NUWA_ARK_FILE "data_ark.plist"
#define NUWA_ARK_MOBILE_ID 501u
#define NUWA_ARK_VALUE_LIMIT 24u
#define NUWA_ARK_ROW_LIMIT 60u
#define NUWA_ARK_KEY_COUNT 6u
#define NUWA_ARK_EXTRA_LIMIT 12u
#define NUWA_ARK_XML_DEPTH 128u

#ifndef NUWA_ARK_FORCE_MIGRATE
#define NUWA_ARK_FORCE_MIGRATE 0
#endif

#if NUWA_ARK_FORCE_MIGRATE
static const char nuwa_ark_legacy_xml[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><!DOCTYPE plist PUBLIC "
    "\"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">"
    "<plist version=\"1.0\"><dict><key>-BuildVersion</key><string>20H392</string>"
    "<key>-ProductVersion</key><string>16.7.16</string></dict></plist>";
#endif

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
static char nuwa_ark_xml_decoded[NUWA_ARK_READ_LIMIT + 1];

struct nuwa_ark_result {
	int error;
	unsigned length_valid, extra_known, extra_count;
#if NUWA_ARK_FORCE_MIGRATE
	unsigned legacy_match;
#endif
	uint64_t length;
	char action, format;
	char why[3], extra[NUWA_ARK_EXTRA_LIMIT + 1];
	char build[NUWA_ARK_VALUE_LIMIT + 1], product[NUWA_ARK_VALUE_LIMIT + 1];
	char activation[NUWA_ARK_VALUE_LIMIT + 1];
};

struct nuwa_ark_fields {
	unsigned seen, matched, total;
	char extra[NUWA_ARK_EXTRA_LIMIT + 1];
};

static const char *const nuwa_ark_keys[NUWA_ARK_KEY_COUNT] = {
	"-ActivationState", "-BrickState", "-BuildVersion", "-ProductVersion",
	"-DataMigrationCompleted", "-PreSydroDataMigrationCompleted",
};
static const char *const nuwa_ark_expected[NUWA_ARK_KEY_COUNT] = {
	"Activated", NULL, "20H392", "16.7.16", NULL, NULL,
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

enum nuwa_ark_xml_kind {
	NUWA_XML_PLIST = 1, NUWA_XML_DICT, NUWA_XML_ARRAY, NUWA_XML_KEY,
	NUWA_XML_STRING, NUWA_XML_DATA, NUWA_XML_DATE, NUWA_XML_INTEGER,
	NUWA_XML_REAL, NUWA_XML_TRUE, NUWA_XML_FALSE,
};

struct nuwa_ark_xml_cursor {
	const char *next, *end;
};

struct nuwa_ark_xml_tag {
	unsigned kind, closing, empty;
};

static int
nuwa_ark_xml_utf8(const char *bytes, size_t size)
{
	size_t i = 0;

	while (i < size) {
		unsigned ch = (unsigned char)bytes[i++], count, value, minimum;
		if (ch < 0x80) {
			if (ch < 32 && ch != '\t' && ch != '\n' && ch != '\r') return EINVAL;
			continue;
		}
		if (ch >= 0xc2 && ch <= 0xdf) { count = 1; value = ch & 0x1f; minimum = 0x80; }
		else if (ch >= 0xe0 && ch <= 0xef) { count = 2; value = ch & 0x0f; minimum = 0x800; }
		else if (ch >= 0xf0 && ch <= 0xf4) { count = 3; value = ch & 0x07; minimum = 0x10000; }
		else return EINVAL;
		if (count > size - i) return EINVAL;
		while (count--) {
			ch = (unsigned char)bytes[i++];
			if ((ch & 0xc0) != 0x80) return EINVAL;
			value = (value << 6) | (ch & 0x3f);
		}
		if (value < minimum || value > 0x10ffff ||
		    (value >= 0xd800 && value <= 0xdfff) || value == 0xfffe || value == 0xffff) {
			return EINVAL;
		}
	}
	return 0;
}

static int
nuwa_ark_xml_starts(struct nuwa_ark_xml_cursor *c, const char *text)
{
	size_t length = strlen(text);
	return (size_t)(c->end - c->next) >= length && !memcmp(c->next, text, length);
}

static int
nuwa_ark_xml_skip(struct nuwa_ark_xml_cursor *c)
{
	for (;;) {
		while (c->next < c->end && (*c->next == ' ' || *c->next == '\t' ||
		    *c->next == '\r' || *c->next == '\n')) ++c->next;
		if (!nuwa_ark_xml_starts(c, "<!--")) return 0;
		c->next += 4;
		while (c->next < c->end && !nuwa_ark_xml_starts(c, "-->")) ++c->next;
		if (c->next == c->end) return EINVAL;
		c->next += 3;
	}
}

static int
nuwa_ark_xml_declaration(struct nuwa_ark_xml_cursor *c)
{
	unsigned seen = 0;

	c->next += 5;
	for (;;) {
		const char *before = c->next, *name, *value;
		size_t name_length, value_length;
		unsigned bit;
		int quote;

		while (c->next < c->end && (*c->next == ' ' || *c->next == '\t' ||
		    *c->next == '\r' || *c->next == '\n')) ++c->next;
		if (nuwa_ark_xml_starts(c, "?>")) {
			c->next += 2;
			return seen & 1 ? 0 : EINVAL;
		}
		if (c->next == before) return EINVAL;
		name = c->next;
		while (c->next < c->end && *c->next >= 'a' && *c->next <= 'z') ++c->next;
		name_length = (size_t)(c->next - name);
		bit = name_length == 7 && !memcmp(name, "version", 7) ? 1 :
		    name_length == 8 && !memcmp(name, "encoding", 8) ? 2 :
		    name_length == 10 && !memcmp(name, "standalone", 10) ? 4 : 0;
		if (!bit || (seen & bit) || (!seen && bit != 1) ||
		    ((seen & 4) && bit != 4)) return EINVAL;
		while (c->next < c->end && (*c->next == ' ' || *c->next == '\t' ||
		    *c->next == '\r' || *c->next == '\n')) ++c->next;
		if (c->next == c->end || *c->next++ != '=') return EINVAL;
		while (c->next < c->end && (*c->next == ' ' || *c->next == '\t' ||
		    *c->next == '\r' || *c->next == '\n')) ++c->next;
		if (c->next == c->end || (*c->next != '"' && *c->next != '\'')) return EINVAL;
		quote = *c->next++;
		value = c->next;
		while (c->next < c->end && *c->next != quote) ++c->next;
		if (c->next == c->end) return EINVAL;
		value_length = (size_t)(c->next++ - value);
		if (bit == 1 && (value_length != 3 || memcmp(value, "1.0", 3))) return EINVAL;
		if (bit == 2 && (value_length != 5 || (value[0] | 32) != 'u' ||
		    (value[1] | 32) != 't' || (value[2] | 32) != 'f' ||
		    value[3] != '-' || value[4] != '8')) return EINVAL;
		if (bit == 4 && !((value_length == 3 && !memcmp(value, "yes", 3)) ||
		    (value_length == 2 && !memcmp(value, "no", 2)))) return EINVAL;
		seen |= bit;
	}
}

static int
nuwa_ark_xml_plist_open(struct nuwa_ark_xml_cursor *c)
{
	int version = 0;

	if (!nuwa_ark_xml_starts(c, "<plist")) return EINVAL;
	c->next += 6;
	while (c->next < c->end) {
		const char *before = c->next;
		while (c->next < c->end && (*c->next == ' ' || *c->next == '\t' ||
		    *c->next == '\r' || *c->next == '\n')) ++c->next;
		if (c->next < c->end && *c->next == '>') { ++c->next; return 0; }
		if (before == c->next || version || !nuwa_ark_xml_starts(c, "version")) return EINVAL;
		c->next += 7;
		while (c->next < c->end && (*c->next == ' ' || *c->next == '\t' ||
		    *c->next == '\r' || *c->next == '\n')) ++c->next;
		if (c->next == c->end || *c->next++ != '=') return EINVAL;
		while (c->next < c->end && (*c->next == ' ' || *c->next == '\t' ||
		    *c->next == '\r' || *c->next == '\n')) ++c->next;
		if ((size_t)(c->end - c->next) < 5 ||
		    (*c->next != '"' && *c->next != '\'') ||
		    memcmp(c->next + 1, "1.0", 3) || c->next[4] != *c->next) return EINVAL;
		c->next += 5;
		version = 1;
	}
	return EINVAL;
}

static int
nuwa_ark_xml_tag(struct nuwa_ark_xml_cursor *c, struct nuwa_ark_xml_tag *tag)
{
	static const char *const names[] = {
		"plist", "dict", "array", "key", "string", "data", "date",
		"integer", "real", "true", "false",
	};
	const char *first;
	size_t length;

	memset(tag, 0, sizeof(*tag));
	if (c->next == c->end || *c->next++ != '<') return EINVAL;
	if (c->next < c->end && *c->next == '/') { tag->closing = 1; ++c->next; }
	first = c->next;
	while (c->next < c->end && *c->next >= 'a' && *c->next <= 'z') ++c->next;
	length = (size_t)(c->next - first);
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
		if (strlen(names[i]) == length && !memcmp(first, names[i], length)) {
			tag->kind = i + 1;
			break;
		}
	}
	if (!tag->kind) return EINVAL;
	while (c->next < c->end && (*c->next == ' ' || *c->next == '\t' ||
	    *c->next == '\r' || *c->next == '\n')) ++c->next;
	if (c->next < c->end && *c->next == '/') { tag->empty = 1; ++c->next; }
	if (c->next == c->end || *c->next++ != '>' || (tag->closing && tag->empty)) {
		return EINVAL;
	}
	return 0;
}

static int
nuwa_ark_xml_text(struct nuwa_ark_xml_cursor *c, const struct nuwa_ark_xml_tag *tag,
    const char **first, const char **last)
{
	struct nuwa_ark_xml_tag close;

	*first = *last = c->next;
	if (tag->empty) return 0;
	while (c->next < c->end) {
		if (nuwa_ark_xml_starts(c, "<![CDATA[")) {
			c->next += 9;
			while (c->next < c->end && !nuwa_ark_xml_starts(c, "]]>")) ++c->next;
			if (c->next == c->end) return EINVAL;
			c->next += 3;
		} else if (nuwa_ark_xml_starts(c, "<!--")) {
			if (nuwa_ark_xml_skip(c)) return EINVAL;
		} else if (*c->next == '<') {
			break;
		} else {
			++c->next;
		}
	}
	*last = c->next;
	if (nuwa_ark_xml_tag(c, &close) || !close.closing || close.kind != tag->kind) {
		return EINVAL;
	}
	return 0;
}

static int
nuwa_ark_xml_decode(const char *first, const char *last, char *out, size_t cap,
    size_t *length, int display)
{
	size_t n = 0;

	while (first < last) {
		if ((size_t)(last - first) >= 4 && !memcmp(first, "<!--", 4)) {
			first += 4;
			while ((size_t)(last - first) >= 3 && memcmp(first, "-->", 3)) ++first;
			if ((size_t)(last - first) < 3) return EINVAL;
			first += 3;
			continue;
		}
		if ((size_t)(last - first) >= 9 && !memcmp(first, "<![CDATA[", 9)) {
			first += 9;
			while ((size_t)(last - first) >= 3 && memcmp(first, "]]>", 3)) {
				unsigned char c = (unsigned char)*first++;
				if (cap && n + 1 < cap) {
					out[n] = c >= (display ? 33 : 1) && c <= 126 ? (char)c : '?';
				}
				++n;
			}
			if ((size_t)(last - first) < 3) return EINVAL;
			first += 3;
			continue;
		}
		unsigned value = (unsigned char)*first++;
		if (value == '&') {
			const char *start = first;
			while (first < last && *first != ';') ++first;
			if (first == last) return EINVAL;
			size_t len = (size_t)(first++ - start);
			if (len == 3 && !memcmp(start, "amp", 3)) value = '&';
			else if (len == 2 && !memcmp(start, "lt", 2)) value = '<';
			else if (len == 2 && !memcmp(start, "gt", 2)) value = '>';
			else if (len == 4 && !memcmp(start, "quot", 4)) value = '"';
			else if (len == 4 && !memcmp(start, "apos", 4)) value = '\'';
			else if (len > 1 && start[0] == '#') {
				unsigned base = 10, digit;
				size_t i = 1;
				value = 0;
				if (i < len && start[i] == 'x') { base = 16; ++i; }
				if (i == len) return EINVAL;
				for (; i < len; ++i) {
					unsigned char ch = (unsigned char)start[i];
					if (ch >= '0' && ch <= '9') digit = ch - '0';
					else if (base == 16 && ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
					else if (base == 16 && ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
					else return EINVAL;
					if (digit >= base || value > (0x10ffffu - digit) / base) return EINVAL;
					value = value * base + digit;
				}
			} else return EINVAL;
		}
		if ((value < 32 && value != '\t' && value != '\n' && value != '\r') ||
		    (value >= 0xd800 && value <= 0xdfff) || value == 0xfffe || value == 0xffff) {
			return EINVAL;
		}
		if (cap && n + 1 < cap) {
			out[n] = value >= (display ? 33u : 1u) && value <= 126 ? (char)value : '?';
		}
		++n;
	}
	if (cap) out[n < cap ? n : cap - 1] = 0;
	*length = n;
	return 0;
}

static int
nuwa_ark_xml_integer(const char *first, const char *last)
{
	char text[64];
	size_t length, i = 0;
	unsigned base = 10, digits = 0;

	if (nuwa_ark_xml_decode(first, last, text, sizeof(text), &length, 0) ||
	    length >= sizeof(text)) return EINVAL;
	while (i < length && (text[i] == ' ' || text[i] == '\t' ||
	    text[i] == '\r' || text[i] == '\n')) ++i;
	if (i < length && (text[i] == '-' || text[i] == '+')) ++i;
	if (i + 1 < length && text[i] == '0' && (text[i + 1] == 'x' || text[i + 1] == 'X')) {
		base = 16;
		i += 2;
	}
	while (i < length) {
		unsigned char ch = (unsigned char)text[i];
		if ((ch >= '0' && ch <= '9') ||
		    (base == 16 && ((ch >= 'a' && ch <= 'f') ||
		    (ch >= 'A' && ch <= 'F')))) {
			++digits;
			++i;
		} else {
			break;
		}
	}
	while (i < length && (text[i] == ' ' || text[i] == '\t' ||
	    text[i] == '\r' || text[i] == '\n')) ++i;
	return digits && i == length ? 0 : EINVAL;
}

static int
nuwa_ark_xml_real(const char *first, const char *last)
{
	char text[64];
	size_t length, i = 0;
	unsigned digits = 0, exponent = 0;

	if (nuwa_ark_xml_decode(first, last, text, sizeof(text), &length, 0) ||
	    length >= sizeof(text)) return EINVAL;
	while (i < length && (text[i] == ' ' || text[i] == '\t' ||
	    text[i] == '\r' || text[i] == '\n')) ++i;
	if (i < length && (text[i] == '-' || text[i] == '+')) ++i;
	if (i < length && ((text[i] | 32) == 'i' || (text[i] | 32) == 'n')) {
		const char *word = (text[i] | 32) == 'n' ? "nan" : "inf";
		for (unsigned j = 0; word[j]; ++j) {
			if (i == length || (text[i++] | 32) != word[j]) return EINVAL;
		}
		if (word[0] == 'i' && i < length && (text[i] | 32) == 'i') {
			const char *suffix = "inity";
			for (unsigned j = 0; suffix[j]; ++j) {
				if (i == length || (text[i++] | 32) != suffix[j]) return EINVAL;
			}
		}
		while (i < length && (text[i] == ' ' || text[i] == '\t' ||
		    text[i] == '\r' || text[i] == '\n')) ++i;
		return i == length ? 0 : EINVAL;
	}
	while (i < length && text[i] >= '0' && text[i] <= '9') { ++i; ++digits; }
	if (i < length && text[i] == '.') {
		++i;
		while (i < length && text[i] >= '0' && text[i] <= '9') { ++i; ++digits; }
	}
	if (digits && i < length && (text[i] == 'e' || text[i] == 'E')) {
		++i;
		if (i < length && (text[i] == '-' || text[i] == '+')) ++i;
		while (i < length && text[i] >= '0' && text[i] <= '9') { ++i; ++exponent; }
		if (!exponent) return EINVAL;
	}
	while (i < length && (text[i] == ' ' || text[i] == '\t' ||
	    text[i] == '\r' || text[i] == '\n')) ++i;
	return digits && i == length ? 0 : EINVAL;
}

static int
nuwa_ark_xml_date(const char *first, const char *last)
{
	static const unsigned days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	char text[32];
	size_t length;
	unsigned year, month, day, hour, minute, second, maxday;

	if (nuwa_ark_xml_decode(first, last, text, sizeof(text), &length, 0) ||
	    length != 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
	    text[13] != ':' || text[16] != ':' || text[19] != 'Z') return EINVAL;
	for (unsigned i = 0; i < 19; ++i) {
		if (i == 4 || i == 7 || i == 10 || i == 13 || i == 16) continue;
		if (text[i] < '0' || text[i] > '9') return EINVAL;
	}
	year = (text[0] - '0') * 1000 + (text[1] - '0') * 100 +
	    (text[2] - '0') * 10 + text[3] - '0';
	month = (text[5] - '0') * 10 + text[6] - '0';
	day = (text[8] - '0') * 10 + text[9] - '0';
	hour = (text[11] - '0') * 10 + text[12] - '0';
	minute = (text[14] - '0') * 10 + text[15] - '0';
	second = (text[17] - '0') * 10 + text[18] - '0';
	if (!year || !month || month > 12 || hour > 23 || minute > 59 || second > 59) return EINVAL;
	maxday = days[month - 1] + (month == 2 && !(year % 4) &&
	    (year % 100 || !(year % 400)));
	return day && day <= maxday ? 0 : EINVAL;
}

static int
nuwa_ark_xml_data(const char *first, const char *last)
{
	size_t length;
	unsigned count = 0, padding = 0;

	if (nuwa_ark_xml_decode(first, last, nuwa_ark_xml_decoded,
	    sizeof(nuwa_ark_xml_decoded), &length, 0) ||
	    length >= sizeof(nuwa_ark_xml_decoded)) return EINVAL;
	for (size_t i = 0; i < length; ++i) {
		unsigned char ch = (unsigned char)nuwa_ark_xml_decoded[i];
		if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
		if (ch == '=') {
			if (++padding > 2) return EINVAL;
		} else if (padding || !((ch >= 'A' && ch <= 'Z') ||
		    (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
		    ch == '+' || ch == '/')) return EINVAL;
		++count;
	}
	return !(count % 4) && (!padding || count >= 4) ? 0 : EINVAL;
}

static int
nuwa_ark_xml_scalar(struct nuwa_ark_xml_cursor *c, const struct nuwa_ark_xml_tag *tag,
    const char **first, const char **last)
{
	size_t ignored;

	if (nuwa_ark_xml_text(c, tag, first, last)) return EINVAL;
	if ((tag->kind == NUWA_XML_TRUE || tag->kind == NUWA_XML_FALSE) &&
	    *first != *last) return EINVAL;
	if (tag->kind == NUWA_XML_INTEGER) return nuwa_ark_xml_integer(*first, *last);
	if (tag->kind == NUWA_XML_REAL) return nuwa_ark_xml_real(*first, *last);
	if (tag->kind == NUWA_XML_DATE) return nuwa_ark_xml_date(*first, *last);
	if (tag->kind == NUWA_XML_DATA) return nuwa_ark_xml_data(*first, *last);
	return nuwa_ark_xml_decode(*first, *last, NULL, 0, &ignored, 0);
}

static int
nuwa_ark_xml_element(struct nuwa_ark_xml_cursor *c, struct nuwa_ark_xml_tag *tag,
    const char **first, const char **last)
{
	struct { unsigned char kind, value; } stack[NUWA_ARK_XML_DEPTH];
	unsigned depth = 0;
	struct nuwa_ark_xml_tag nested;
	const char *nested_first, *nested_last;

	if (nuwa_ark_xml_tag(c, tag) || tag->closing ||
	    tag->kind == NUWA_XML_PLIST || tag->kind == NUWA_XML_KEY) return EINVAL;
	if (tag->kind != NUWA_XML_DICT && tag->kind != NUWA_XML_ARRAY)
		return nuwa_ark_xml_scalar(c, tag, first, last);
	*first = *last = c->next;
	if (tag->empty) return 0;
	stack[depth].kind = (unsigned char)tag->kind;
	stack[depth++].value = 0;
	while (depth) {
		if (nuwa_ark_xml_skip(c) || nuwa_ark_xml_tag(c, &nested) ||
		    nested.kind == NUWA_XML_PLIST) return EINVAL;
		if (nested.closing) {
			if (stack[depth - 1].kind != nested.kind || stack[depth - 1].value) return EINVAL;
			--depth;
		} else if (stack[depth - 1].kind == NUWA_XML_DICT && !stack[depth - 1].value) {
			if (nested.kind != NUWA_XML_KEY ||
			    nuwa_ark_xml_scalar(c, &nested, &nested_first, &nested_last)) return EINVAL;
			stack[depth - 1].value = 1;
		} else {
			if (nested.kind == NUWA_XML_KEY) return EINVAL;
			if (stack[depth - 1].kind == NUWA_XML_DICT) stack[depth - 1].value = 0;
			if (nested.kind == NUWA_XML_DICT || nested.kind == NUWA_XML_ARRAY) {
				if (nested.empty) continue;
				if (depth == NUWA_ARK_XML_DEPTH) return EINVAL;
				stack[depth].kind = (unsigned char)nested.kind;
				stack[depth++].value = 0;
			} else if (nuwa_ark_xml_scalar(c, &nested, &nested_first, &nested_last)) return EINVAL;
		}
	}
	return 0;
}

static int
nuwa_ark_xml_fields(const char *bytes, size_t size, struct nuwa_ark_fields *fields)
{
	struct nuwa_ark_xml_cursor c = { bytes, bytes + size };
	struct nuwa_ark_xml_tag tag, value;
	const char *first, *last;
	int quote = 0;

	if (nuwa_ark_xml_utf8(bytes, size)) return EINVAL;
	if (size >= 3 && !memcmp(c.next, "\xef\xbb\xbf", 3)) c.next += 3;
	if (nuwa_ark_xml_skip(&c)) return EINVAL;
	if (nuwa_ark_xml_starts(&c, "<?xml") && nuwa_ark_xml_declaration(&c)) return EINVAL;
	if (nuwa_ark_xml_skip(&c)) return EINVAL;
	if (nuwa_ark_xml_starts(&c, "<!DOCTYPE")) {
		c.next += 9;
		while (c.next < c.end) {
			int ch = *c.next++;
			if (quote) { if (ch == quote) quote = 0; }
			else if (ch == '"' || ch == '\'') quote = ch;
			else if (ch == '[') return EINVAL;
			else if (ch == '>') break;
		}
		if (c.next == c.end && c.next[-1] != '>') return EINVAL;
	}
	if (nuwa_ark_xml_skip(&c) || nuwa_ark_xml_plist_open(&c)) return EINVAL;
	if (nuwa_ark_xml_skip(&c) || nuwa_ark_xml_tag(&c, &tag) ||
	    tag.kind != NUWA_XML_DICT || tag.closing) return EINVAL;
	if (!tag.empty) {
		for (;;) {
			char key[64], text[64];
			size_t key_length, text_length;
			unsigned index;
			if (nuwa_ark_xml_skip(&c) || nuwa_ark_xml_tag(&c, &tag)) return EINVAL;
			if (tag.closing && tag.kind == NUWA_XML_DICT) break;
			if (tag.closing || tag.kind != NUWA_XML_KEY ||
			    nuwa_ark_xml_text(&c, &tag, &first, &last) ||
			    nuwa_ark_xml_decode(first, last, key, sizeof(key), &key_length, 1) ||
			    nuwa_ark_xml_skip(&c) ||
			    nuwa_ark_xml_element(&c, &value, &first, &last)) return EINVAL;
			++fields->total;
			for (index = 0; index < NUWA_ARK_KEY_COUNT; ++index) {
				if (key_length == strlen(nuwa_ark_keys[index]) &&
				    !strcmp(key, nuwa_ark_keys[index])) break;
			}
			if (index == NUWA_ARK_KEY_COUNT) {
				if (!fields->extra[0]) {
					snprintf(fields->extra, sizeof(fields->extra), "%.12s", key[0] ? key : "?");
				}
				continue;
			}
			if (fields->seen & (1u << index)) return EINVAL;
			fields->seen |= 1u << index;
			if (nuwa_ark_expected[index]) {
				if (value.kind == NUWA_XML_STRING) {
					if (nuwa_ark_xml_decode(first, last, text, sizeof(text), &text_length, 1)) {
						return EINVAL;
					}
					if (text_length == strlen(nuwa_ark_expected[index]) &&
					    !strcmp(text, nuwa_ark_expected[index])) fields->matched |= 1u << index;
				}
			} else if (value.empty && ((index == 1 && value.kind == NUWA_XML_FALSE) ||
			    (index != 1 && value.kind == NUWA_XML_TRUE))) fields->matched |= 1u << index;
		}
	}
	if (nuwa_ark_xml_skip(&c) || nuwa_ark_xml_tag(&c, &tag) ||
	    !tag.closing || tag.kind != NUWA_XML_PLIST ||
	    nuwa_ark_xml_skip(&c) || c.next != c.end) return EINVAL;
	return 0;
}

static int
nuwa_ark_bplist_fields(const char *bytes, size_t size, struct nuwa_ark_fields *fields)
{
	unsigned top;
	if (nuwa_bp_plist_parse(bytes, size, &top)) return EINVAL;
	const struct nuwa_bp_object *root = &nuwa_bp.object[top];
	nuwa_bp_plist_string(top, "-BuildVersion", nuwa_ark.build, sizeof(nuwa_ark.build));
	nuwa_bp_plist_string(top, "-ProductVersion", nuwa_ark.product, sizeof(nuwa_ark.product));
	nuwa_bp_plist_string(top, "-ActivationState", nuwa_ark.activation, sizeof(nuwa_ark.activation));
	fields->total = root->count;
	for (unsigned i = 0; i < root->count; ++i) {
		unsigned key, value, index;
		if (nuwa_bp_ref(&nuwa_bp, root, i, &key) ||
		    nuwa_bp_ref(&nuwa_bp, root, root->count + i, &value)) return EINVAL;
		for (index = 0; index < NUWA_ARK_KEY_COUNT; ++index) {
			if (nuwa_bp_literal(&nuwa_bp, key, nuwa_ark_keys[index],
			    strlen(nuwa_ark_keys[index]))) break;
		}
		if (index == NUWA_ARK_KEY_COUNT) {
			if (!fields->extra[0]) {
				nuwa_bp_copy_string(key, fields->extra, sizeof(fields->extra));
				if (!fields->extra[0]) snprintf(fields->extra, sizeof(fields->extra), "?");
			}
			continue;
		}
		fields->seen |= 1u << index;
		if (nuwa_ark_expected[index]) {
			if (nuwa_bp_literal(&nuwa_bp, value, nuwa_ark_expected[index],
			    strlen(nuwa_ark_expected[index]))) fields->matched |= 1u << index;
		} else {
			int boolean;
			if (nuwa_bp_boolean(value, &boolean) &&
			    boolean == (index != 1)) fields->matched |= 1u << index;
		}
	}
	return 0;
}

static void
nuwa_ark_check_fields(const char *bytes, size_t size, char format)
{
	struct nuwa_ark_fields fields = { 0 };
	int error = format == 'b' ? nuwa_ark_bplist_fields(bytes, size, &fields) :
	    format == 'x' ? nuwa_ark_xml_fields(bytes, size, &fields) : EINVAL;

	if (error) {
		snprintf(nuwa_ark.why, sizeof(nuwa_ark.why), "p");
		return;
	}
	nuwa_ark.extra_known = 1;
	nuwa_ark.extra_count = fields.total - __builtin_popcount(fields.seen);
	memcpy(nuwa_ark.extra, fields.extra, sizeof(nuwa_ark.extra));
	for (unsigned i = 0; i < NUWA_ARK_KEY_COUNT; ++i) {
		if (!(fields.seen & (1u << i)) || !(fields.matched & (1u << i))) {
			snprintf(nuwa_ark.why, sizeof(nuwa_ark.why), "%c%u",
			    fields.seen & (1u << i) ? 'v' : 'm', i + 1);
			return;
		}
	}
	nuwa_ark.action = 'e';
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
			nuwa_ark.action = 'd';
			nuwa_ark.extra_known = nuwa_ark.extra_count = 0;
			nuwa_ark.why[0] = nuwa_ark.extra[0] = 0;
#if NUWA_ARK_FORCE_MIGRATE
			nuwa_ark.legacy_match = 0;
#endif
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
#if NUWA_ARK_FORCE_MIGRATE
				nuwa_ark.legacy_match = length == sizeof(nuwa_ark_legacy_xml) - 1 &&
				    !memcmp(nuwa_ark_bytes, nuwa_ark_legacy_xml, (size_t)length);
#endif
				struct nuwa_ark_xml_cursor cursor = { nuwa_ark_bytes, nuwa_ark_bytes + count };
				if (count >= 3 && !memcmp(cursor.next, "\xef\xbb\xbf", 3)) cursor.next += 3;
				(void)nuwa_ark_xml_skip(&cursor);
				nuwa_ark.format = count >= 8 && !memcmp(nuwa_ark_bytes, "bplist00", 8) ?
				    'b' : cursor.next < cursor.end && *cursor.next == '<' ? 'x' : '?';
				if (nuwa_ark.format == 'x') {
					nuwa_ark_xml_value(nuwa_ark_bytes, count, "-BuildVersion", nuwa_ark.build);
					nuwa_ark_xml_value(nuwa_ark_bytes, count, "-ProductVersion", nuwa_ark.product);
					nuwa_ark_xml_value(nuwa_ark_bytes, count, "-ActivationState", nuwa_ark.activation);
				}
				if (length == count) nuwa_ark_check_fields(nuwa_ark_bytes, count, nuwa_ark.format);
				else snprintf(nuwa_ark.why, sizeof(nuwa_ark.why), "p");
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
	int error, close_error, resid = 0;

#if !NUWA_ARK_FORCE_MIGRATE
	if (existing) return EINVAL;
#endif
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
#if NUWA_ARK_FORCE_MIGRATE
	if (existing && (vnode_mount(vp) != vnode_mount(parent) ||
	    vnode_mount(vp) != vnode_mount(existing) || vp != existing)) {
		error = EAGAIN;
	} else if (vnode_mount(vp) != vnode_mount(parent)) {
#else
	if (vnode_mount(vp) != vnode_mount(parent)) {
#endif
		error = EXDEV;
	} else if (vnode_vtype(vp) != VREG) {
		error = EINVAL;
	}
#if NUWA_ARK_FORCE_MIGRATE
	if (!error && existing) {
		VATTR_INIT(&va);
		VATTR_WANTED(&va, va_data_size);
		error = vnode_getattr(vp, &va, ctx);
		if (!error && !VATTR_IS_SUPPORTED(&va, va_data_size)) error = ENOTSUP;
		if (!error && va.va_data_size != sizeof(nuwa_ark_legacy_xml) - 1) error = EAGAIN;
		if (!error) {
			error = vn_rdwr(UIO_READ, vp, nuwa_ark_bytes, sizeof(nuwa_ark_legacy_xml) - 1,
			    0, UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid, PROC_NULL);
			if (!error && resid) error = EIO;
			if (!error && memcmp(nuwa_ark_bytes, nuwa_ark_legacy_xml,
			    sizeof(nuwa_ark_legacy_xml) - 1)) error = EAGAIN;
		}
	}
	if (!error && existing) {
		error = vnode_setsize(vp, 0, 0, ctx);
	}
#endif
	if (!error) {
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
#if NUWA_ARK_FORCE_MIGRATE
		nuwa_ark.action = existing ? 'm' : 'c';
#else
		nuwa_ark.action = 'c';
#endif
	}
	return error;
}

static int
nuwa_ark_apply(vnode_t target, vfs_context_t ctx)
{
	vnode_t library = NULLVP, internal = NULLVP, existing = NULLVP;
	int error, missing = 0, matched, raced = 0;

	error = nuwa_ark_mkdir(target, "Library", ctx, &library);
	if (!error) {
		error = nuwa_ark_mkdir(library, "internal", ctx, &internal);
	}
	if (!error) {
		error = nuwa_ark_existing(internal, ctx, &missing, &existing);
		if (missing) {
			error = nuwa_ark_write(internal, NULLVP, ctx);
			if (error == EEXIST) {
				raced = 1;
				error = nuwa_ark_existing(internal, ctx, &missing, &existing);
			}
		}
		if (!error && existing) {
#if NUWA_ARK_FORCE_MIGRATE
			if (!raced && nuwa_ark.action == 'd' && nuwa_ark.legacy_match) {
				error = nuwa_ark_write(internal, existing, ctx);
			} else
#endif
			if (!raced && nuwa_ark.action == 'e') {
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
	char action[32], details[40] = "", extra[20] = "";
	const char *label = nuwa_ark.action == 'c' ? "created" :
	    nuwa_ark.action == 'd' ? "drift" :
#if NUWA_ARK_FORCE_MIGRATE
	    nuwa_ark.action == 'm' ? "migrated" :
#endif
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
	used = snprintf(row, cap, "ARK act=%s u=%s", action, uuid);
	if (used < 0 || (size_t)used >= cap) {
		return;
	}
	if (nuwa_ark.length_valid) {
		int n = nuwa_ark.extra_known ?
		    snprintf(row + used, cap - (size_t)used, " ext=%u", nuwa_ark.extra_count) :
		    snprintf(row + used, cap - (size_t)used, " ext=?");
		if (n < 0 || (size_t)n >= cap - (size_t)used) return;
		used += n;
	}
	if (nuwa_ark.why[0]) {
		int n = snprintf(row + used, cap - (size_t)used, " why=%s", nuwa_ark.why);
		if (n < 0 || (size_t)n >= cap - (size_t)used) return;
		used += n;
	}
	if (nuwa_ark.extra[0]) snprintf(extra, sizeof(extra), " k=%.12s", nuwa_ark.extra);
	if (extra[0] && strlen(extra) < cap - (size_t)used) {
		used += snprintf(row + used, cap - (size_t)used, "%s", extra);
	}
	if (strlen(details) < cap - (size_t)used) {
		used += snprintf(row + used, cap - (size_t)used, "%s", details);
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
	if (4 < cap - (size_t)used) snprintf(row + used, cap - (size_t)used, " c=%c", container);
}

#endif
