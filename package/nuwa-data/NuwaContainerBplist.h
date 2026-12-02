// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * Bounded bplist00 validation for one root-dictionary field, not a plist API.
 * Format reference: Apple CF-744.18 CFBinaryPList.c and CPython 3.11 plistlib.
 * The caller's one-shot claim serializes this static scratch state.
 */
#ifndef NUWA_CONTAINER_BPLIST_H
#define NUWA_CONTAINER_BPLIST_H

#define NUWA_BP_MAX_OBJECTS 256u
#define NUWA_BP_KEY "MCMMetadataIdentifier"

struct nuwa_bp_object {
	uint16_t offset, end, payload, count;
	uint8_t kind;
};

struct nuwa_bp_parser {
	const unsigned char *data;
	size_t table;
	unsigned objects, refsize;
	struct nuwa_bp_object object[NUWA_BP_MAX_OBJECTS];
	uint8_t state[NUWA_BP_MAX_OBJECTS];
	uint16_t stack[NUWA_BP_MAX_OBJECTS], next[NUWA_BP_MAX_OBJECTS];
};

static struct nuwa_bp_parser nuwa_bp;

static int
nuwa_bp_uint(const unsigned char *data, size_t pos, unsigned width, size_t limit,
    uint64_t *out)
{
	uint64_t value = 0;
	if (!width || width > 8 || pos > limit || width > limit - pos) {
		return EINVAL;
	}
	for (unsigned i = 0; i < width; ++i) {
		value = (value << 8) | data[pos + i];
	}
	*out = value;
	return 0;
}

static int
nuwa_bp_length(struct nuwa_bp_parser *p, unsigned nibble, size_t *pos, uint64_t *out)
{
	unsigned marker, width;

	if (nibble != 15) {
		*out = nibble;
		return 0;
	}
	if (*pos >= p->table) {
		return EINVAL;
	}
	marker = p->data[(*pos)++];
	if ((marker >> 4) != 1 || (marker & 15) > 3) {
		return EINVAL;
	}
	width = 1u << (marker & 15);
	if (nuwa_bp_uint(p->data, *pos, width, p->table, out)) {
		return EINVAL;
	}
	*pos += width;
	return 0;
}

static int
nuwa_bp_object_parse(struct nuwa_bp_parser *p, unsigned index)
{
	struct nuwa_bp_object *o = &p->object[index];
	size_t pos = (size_t)o->offset + 1;
	uint64_t count = 0, bytes = 0;
	unsigned marker = p->data[o->offset], low = marker & 15;

	o->kind = (uint8_t)(marker >> 4);
	switch (o->kind) {
	case 0:
		if (marker != 0x00 && marker != 0x08 && marker != 0x09) {
			return EINVAL;
		}
		break;
	case 1:
		if (low > 4) {
			return EINVAL;
		}
		bytes = 1u << low;
		break;
	case 2:
		if (marker != 0x22 && marker != 0x23) {
			return EINVAL;
		}
		bytes = 1u << low;
		break;
	case 3:
		if (marker != 0x33) {
			return EINVAL;
		}
		bytes = 8;
		break;
	case 8:
		if (low >= 8) {
			return EINVAL;
		}
		bytes = low + 1;
		break;
	case 4: case 5: case 6: case 10: case 13:
		if (nuwa_bp_length(p, low, &pos, &count) || count > NUWA_UCRT_MAX_PLIST) {
			return EINVAL;
		}
		if (o->kind == 13 && count > p->objects) {
			return EINVAL;
		}
		bytes = count * (o->kind == 6 ? 2u :
		    o->kind == 10 ? p->refsize : o->kind == 13 ? 2u * p->refsize : 1u);
		break;
	default:
		return EINVAL;
	}
	if (pos > p->table || bytes > p->table - pos) {
		return EINVAL;
	}
	o->payload = (uint16_t)pos;
	o->count = (uint16_t)count;
	o->end = (uint16_t)(pos + (size_t)bytes);
	if (o->kind == 5) {
		for (unsigned i = 0; i < o->count; ++i) {
			if (p->data[pos + i] & 0x80) {
				return EINVAL;
			}
		}
	} else if (o->kind == 6) {
		for (unsigned i = 0; i < o->count; ++i) {
			unsigned ch = ((unsigned)p->data[pos + 2u * i] << 8) |
			    p->data[pos + 2u * i + 1];
			if (ch >= 0xd800 && ch <= 0xdbff) {
				unsigned next;
				if (++i >= o->count) {
					return EINVAL;
				}
				next = ((unsigned)p->data[pos + 2u * i] << 8) |
				    p->data[pos + 2u * i + 1];
				if (next < 0xdc00 || next > 0xdfff) {
					return EINVAL;
				}
			} else if (ch >= 0xdc00 && ch <= 0xdfff) {
				return EINVAL;
			}
		}
	}
	return 0;
}

static unsigned
nuwa_bp_refs(const struct nuwa_bp_object *o)
{
	return o->kind == 10 ? o->count : o->kind == 13 ? 2u * o->count : 0;
}

static int
nuwa_bp_ref(struct nuwa_bp_parser *p, const struct nuwa_bp_object *o,
    unsigned index, unsigned *out)
{
	uint64_t ref;
	if (index >= nuwa_bp_refs(o) ||
	    nuwa_bp_uint(p->data, (size_t)o->payload + index * p->refsize,
	    p->refsize, o->end, &ref) || ref >= p->objects) {
		return EINVAL;
	}
	*out = (unsigned)ref;
	return 0;
}

static int
nuwa_bp_string(const struct nuwa_bp_object *o)
{
	return o->kind == 5 || o->kind == 6;
}

static unsigned
nuwa_bp_char(struct nuwa_bp_parser *p, const struct nuwa_bp_object *o, unsigned i)
{
	size_t pos = (size_t)o->payload + i * (o->kind == 6 ? 2u : 1u);
	return o->kind == 6 ? ((unsigned)p->data[pos] << 8) | p->data[pos + 1] :
	       p->data[pos];
}

static int
nuwa_bp_equal(struct nuwa_bp_parser *p, unsigned a, unsigned b)
{
	const struct nuwa_bp_object *x = &p->object[a], *y = &p->object[b];
	if (!nuwa_bp_string(x) || !nuwa_bp_string(y) || x->count != y->count) {
		return 0;
	}
	for (unsigned i = 0; i < x->count; ++i) {
		if (nuwa_bp_char(p, x, i) != nuwa_bp_char(p, y, i)) {
			return 0;
		}
	}
	return 1;
}

static int
nuwa_bp_literal(struct nuwa_bp_parser *p, unsigned index, const char *text, size_t length)
{
	const struct nuwa_bp_object *o = &p->object[index];
	if (!nuwa_bp_string(o) || o->count != length) {
		return 0;
	}
	for (unsigned i = 0; i < o->count; ++i) {
		if (nuwa_bp_char(p, o, i) != (unsigned char)text[i]) {
			return 0;
		}
	}
	return 1;
}

static inline int
nuwa_bp_boolean(unsigned index, int *value)
{
	const struct nuwa_bp_object *o = &nuwa_bp.object[index];
	unsigned marker = nuwa_bp.data[o->offset];

	if (o->kind != 0 || (marker != 0x08 && marker != 0x09)) {
		return 0;
	}
	*value = marker == 0x09;
	return 1;
}

static inline void
nuwa_bp_copy_string(unsigned index, char *out, size_t size)
{
	const struct nuwa_bp_object *o = &nuwa_bp.object[index];
	unsigned i = 0;

	if (!size) return;
	if (nuwa_bp_string(o)) {
		while (i < o->count && i < size - 1) {
			unsigned c = nuwa_bp_char(&nuwa_bp, o, i);
			out[i++] = c >= 33 && c <= 126 ? (char)c : '?';
		}
	}
	out[i] = 0;
}

/* Complete structural validation, with an iterative bounded cycle check. */
static int
nuwa_bp_validate(struct nuwa_bp_parser *p)
{
	for (unsigned i = 0; i < p->objects; ++i) {
		const struct nuwa_bp_object *o = &p->object[i];
		for (unsigned j = 0; j < nuwa_bp_refs(o); ++j) {
			unsigned ref;
			if (nuwa_bp_ref(p, o, j, &ref) ||
			    (o->kind == 13 && j < o->count && !nuwa_bp_string(&p->object[ref]))) {
				return EINVAL;
			}
		}
		if (o->kind == 13) {
			for (unsigned j = 0; j < o->count; ++j) {
				unsigned key;
				(void)nuwa_bp_ref(p, o, j, &key);
				for (unsigned k = 0; k < j; ++k) {
					unsigned previous;
					(void)nuwa_bp_ref(p, o, k, &previous);
					if (nuwa_bp_equal(p, key, previous)) {
						return EINVAL;
					}
				}
			}
		}
	}
	for (unsigned start = 0; start < p->objects; ++start) {
		unsigned depth = 0;
		if (p->state[start]) {
			continue;
		}
		p->stack[depth] = (uint16_t)start;
		p->next[depth] = 0;
		p->state[start] = 1;
		++depth;
		while (depth) {
			unsigned index = p->stack[depth - 1], ref;
			const struct nuwa_bp_object *o = &p->object[index];
			if (p->next[depth - 1] == nuwa_bp_refs(o)) {
				p->state[index] = 2;
				--depth;
				continue;
			}
			(void)nuwa_bp_ref(p, o, p->next[depth - 1]++, &ref);
			if (p->state[ref] == 1) {
				return EINVAL;
			}
			if (!p->state[ref]) {
				if (depth >= p->objects) {
					return EINVAL;
				}
				p->stack[depth] = (uint16_t)ref;
				p->next[depth] = 0;
				p->state[ref] = 1;
				++depth;
			}
		}
	}
	return 0;
}

static int
nuwa_bp_plist_parse(const char *bytes, size_t size, unsigned *root_index)
{
	struct nuwa_bp_parser *p = &nuwa_bp;
	uint64_t count, top, table, offset;
	size_t trailer;
	unsigned offsize, refsize;

	if (size < 42 || size > NUWA_UCRT_MAX_PLIST || memcmp(bytes, "bplist00", 8)) {
		return EINVAL;
	}
	memset(p, 0, sizeof(*p));
	p->data = (const unsigned char *)bytes;
	trailer = size - 32;
	for (unsigned i = 0; i < 6; ++i) {
		if (p->data[trailer + i]) {
			return EINVAL;
		}
	}
	offsize = p->data[trailer + 6];
	refsize = p->data[trailer + 7];
	if ((offsize != 1 && offsize != 2 && offsize != 4 && offsize != 8) ||
	    (refsize != 1 && refsize != 2 && refsize != 4 && refsize != 8) ||
	    nuwa_bp_uint(p->data, trailer + 8, 8, size, &count) ||
	    nuwa_bp_uint(p->data, trailer + 16, 8, size, &top) ||
	    nuwa_bp_uint(p->data, trailer + 24, 8, size, &table) ||
	    !count || count > NUWA_BP_MAX_OBJECTS || top >= count ||
	    table < 8 || table > trailer || count * offsize != trailer - table) {
		return EINVAL;
	}
	p->objects = (unsigned)count;
	p->refsize = refsize;
	p->table = (size_t)table;
	for (unsigned i = 0; i < p->objects; ++i) {
		if (nuwa_bp_uint(p->data, p->table + i * offsize, offsize, trailer, &offset) ||
		    offset < 8 || offset >= table) {
			return EINVAL;
		}
		p->object[i].offset = (uint16_t)offset;
		if (nuwa_bp_object_parse(p, i)) {
			return EINVAL;
		}
		for (unsigned j = 0; j < i; ++j) {
			if (p->object[i].offset < p->object[j].end &&
			    p->object[j].offset < p->object[i].end) {
				return EINVAL;
			}
		}
	}
	if (p->object[top].kind != 13 || nuwa_bp_validate(p)) {
		return EINVAL;
	}
	*root_index = (unsigned)top;
	return 0;
}

static inline void
nuwa_bp_plist_string(unsigned root_index, const char *name, char *out, size_t size)
{
	struct nuwa_bp_parser *p = &nuwa_bp;
	const struct nuwa_bp_object *root = &p->object[root_index];

	if (!size) {
		return;
	}
	out[0] = 0;
	for (unsigned i = 0; i < root->count; ++i) {
		unsigned key, value;
		(void)nuwa_bp_ref(p, root, i, &key);
		if (!nuwa_bp_literal(p, key, name, strlen(name))) {
			continue;
		}
		(void)nuwa_bp_ref(p, root, root->count + i, &value);
		nuwa_bp_copy_string(value, out, size);
		return;
	}
}

/* Return zero only for a supported unambiguous plist with a string identifier. */
static int
nuwa_bp_plist_match(const char *bytes, size_t size, const char *identifier, int *matched)
{
	struct nuwa_bp_parser *p = &nuwa_bp;
	unsigned top, found = 0;

	*matched = 0;
	if (nuwa_bp_plist_parse(bytes, size, &top)) {
		return EINVAL;
	}
	const struct nuwa_bp_object *root = &p->object[top];
	for (unsigned i = 0; i < root->count; ++i) {
		unsigned key, value;
		(void)nuwa_bp_ref(p, root, i, &key);
		if (!nuwa_bp_literal(p, key, NUWA_BP_KEY, sizeof(NUWA_BP_KEY) - 1)) {
			continue;
		}
		(void)nuwa_bp_ref(p, root, root->count + i, &value);
		if (++found != 1 || !nuwa_bp_string(&p->object[value])) {
			return EINVAL;
		}
		*matched = nuwa_bp_literal(p, value, identifier, strlen(identifier));
	}
	return found == 1 ? 0 : EINVAL;
}
#endif
