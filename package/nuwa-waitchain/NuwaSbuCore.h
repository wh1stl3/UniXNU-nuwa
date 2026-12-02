/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef NUWA_SBU_CORE_H
#define NUWA_SBU_CORE_H

#include <stddef.h>
#include <stdint.h>

/* The native map reader and dyld/Mach-O structures come from xnu-8796.
 * Cross-task sampling follows the worker-only approach in
 * UniXNU/UniXNU-sheng@c8f92b208068eeaa4cd2b0f592671f04ee70076e,
 * package/BootUiTraceProbe.c (MIT); this bounded walker is independent. */
enum { NUWA_SBU_FRAMES = 12, NUWA_SBU_READS = 16, NUWA_SBU_COMMANDS = 2048 };

struct nuwa_sbu_sample {
	uint64_t pc[NUWA_SBU_FRAMES];
	uint32_t count, error, more, main_mask;
};

struct nuwa_sbu_reader {
	int (*read)(void *, uint64_t, void *, unsigned);
	void *context;
	uint64_t min, max; /* map bounds, max exclusive; never published */
	unsigned attempts;
};

static int
nuwa_sbu_read(struct nuwa_sbu_reader *r, uint64_t address, void *out, unsigned size)
{
	if (!address || (address & 7)) {
		return EINVAL;
	}
	if (address < r->min || address >= r->max || size > r->max - address) {
		return EFAULT;
	}
	if (r->attempts >= NUWA_SBU_READS) {
		return E2BIG;
	}
	++r->attempts;
	return r->read(r->context, address, out, size) ? EFAULT : 0;
}

static void
nuwa_sbu_walk_limited(struct nuwa_sbu_reader *r, uint64_t fp,
    struct nuwa_sbu_sample *out, unsigned limit)
{
	if (!fp) {
		out->error = EINVAL;
		return;
	}
	for (unsigned i = 0; i < limit && i < NUWA_SBU_FRAMES; ++i) {
		struct { uint64_t previous, lr; } frame;
		int error = nuwa_sbu_read(r, fp, &frame, sizeof(frame));
		if (error) {
			out->error = (uint32_t)error;
			return;
		}
		out->pc[out->count++] = frame.lr;
		if (!frame.previous) {
			return;
		}
		if (frame.previous <= fp) {
			out->error = ELOOP;
			return;
		}
		fp = frame.previous;
	}
	out->more = 1;
}

static void
nuwa_sbu_walk(struct nuwa_sbu_reader *r, uint64_t fp, struct nuwa_sbu_sample *out)
{
	nuwa_sbu_walk_limited(r, fp, out, NUWA_SBU_FRAMES);
}

/* Optional main-executable offsets. dyldImageLoadAddress is dyld, and
 * sharedCacheSlide belongs to the shared cache: neither is the main slide.
 * Only a matching executable UUID and its __TEXT mapping qualify an offset.
 * An unavailable, changing, oversized or malformed image keeps raw PCs. */
static void
nuwa_sbu_main_image(struct nuwa_sbu_reader *r, uint64_t images,
    const unsigned char uuid[16], struct nuwa_sbu_sample *out)
{
	unsigned nonzero = 0;
	for (unsigned i = 0; i < 16; ++i) {
		nonzero |= uuid[i];
	}
	if (!nonzero || !images || !out->count) {
		return;
	}
	struct user64_dyld_all_image_infos infos = {0};
	struct user64_dyld_image_info image = {0};
	struct mach_header_64 header = {0};
	union { uint64_t align; unsigned char bytes[NUWA_SBU_COMMANDS]; } commands;
	if (nuwa_sbu_read(r, images, &infos,
	    (unsigned)offsetof(struct user64_dyld_all_image_infos, notification)) ||
	    !infos.version || !infos.infoArrayCount || !infos.infoArray ||
	    nuwa_sbu_read(r, infos.infoArray, &image, sizeof(image)) ||
	    nuwa_sbu_read(r, image.imageLoadAddress, &header, sizeof(header)) ||
	    header.magic != MH_MAGIC_64 || header.cputype != CPU_TYPE_ARM64 ||
	    header.filetype != MH_EXECUTE || !header.ncmds ||
	    header.sizeofcmds < sizeof(struct load_command) ||
	    header.sizeofcmds > sizeof(commands.bytes) ||
	    header.ncmds > header.sizeofcmds / sizeof(struct load_command) ||
	    image.imageLoadAddress > UINT64_MAX - sizeof(header) ||
	    nuwa_sbu_read(r, image.imageLoadAddress + sizeof(header),
	    commands.bytes, header.sizeofcmds)) {
		return;
	}
	uint64_t text_size = 0, preferred = 0;
	unsigned found_text = 0, found_uuid = 0, offset = 0;
	for (unsigned i = 0; i < header.ncmds; ++i) {
		struct load_command command;
		if (offset > header.sizeofcmds ||
		    header.sizeofcmds - offset < sizeof(command)) {
			return;
		}
		memcpy(&command, commands.bytes + offset, sizeof(command));
		if (command.cmdsize < sizeof(command) || (command.cmdsize & 7) ||
		    command.cmdsize > header.sizeofcmds - offset) {
			return;
		}
		if (command.cmd == LC_SEGMENT_64) {
			struct segment_command_64 seg;
			if (command.cmdsize < sizeof(seg)) {
				return;
			}
			memcpy(&seg, commands.bytes + offset, sizeof(seg));
			if (!strncmp(seg.segname, "__TEXT", sizeof(seg.segname))) {
				if (found_text || seg.fileoff ||
				    seg.filesize < sizeof(header) + header.sizeofcmds ||
				    seg.vmsize < seg.filesize) {
					return;
				}
				found_text = 1;
				preferred = seg.vmaddr;
				text_size = seg.vmsize;
			}
		} else if (command.cmd == LC_UUID) {
			struct uuid_command identity;
			if (found_uuid || command.cmdsize < sizeof(identity)) {
				return;
			}
			memcpy(&identity, commands.bytes + offset, sizeof(identity));
			if (memcmp(identity.uuid, uuid, 16)) {
				return;
			}
			found_uuid = 1;
		}
		offset += command.cmdsize;
	}
	if (!found_text || !found_uuid || offset != header.sizeofcmds ||
	    image.imageLoadAddress < preferred ||
	    image.imageLoadAddress < r->min || image.imageLoadAddress >= r->max ||
	    text_size > r->max - image.imageLoadAddress) {
		return;
	}
	for (unsigned i = 0; i < out->count; ++i) {
		if (out->pc[i] >= image.imageLoadAddress &&
		    out->pc[i] - image.imageLoadAddress < text_size) {
			out->pc[i] -= image.imageLoadAddress;
			out->main_mask |= 1u << i;
		}
	}
}
#endif
