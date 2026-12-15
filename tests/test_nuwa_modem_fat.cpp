// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "../package/adsp/NuwaModemFat.h"

struct FileCtx {
	FILE *f;
	uint64_t baseOff;
};

static bool readFn(void *ctx, uint64_t lba, uint32_t blocks, void *dst) {
	FileCtx *c = static_cast<FileCtx *>(ctx);
	if (fseeko(c->f, static_cast<off_t>(c->baseOff + lba * 4096ULL), SEEK_SET) != 0) return false;
	return fread(dst, 4096, blocks, c->f) == blocks;
}

int main(void) {
	FILE *fg = fopen("/mnt/d/Code/PortingiOS/nuwa/.cache/device-evidence/20261107-recovery/gpt-sde.bin", "rb");
	if (fg) {
		FileCtx cg{fg, 0};
		NuwaModemFat::Fs gfs;
		(void)gfs.mountFromGpt(readFn, &cg, "modem_a");
		printf("GPT modem_a: startLba=%llu blocks=%llu\n",
		       static_cast<unsigned long long>(gfs.partStartLba),
		       static_cast<unsigned long long>(gfs.partBlocks));
		assert(gfs.partStartLba > 0 && gfs.partBlocks > 50000);
		fclose(fg);
	}

	FILE *fm = fopen("/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.bk-work/modem.img", "rb");
	if (fm) {
		FileCtx cm{fm, 0};
		NuwaModemFat::Fs mfs;
		mfs.readBlocks = readFn;
		mfs.ctx = &cm;
		assert(mfs.mountFat16At(0, 114688));
		uint8_t buf[16384];
		const uint32_t dtbSz = mfs.readFile("adsp_dtb.mdt", buf, sizeof(buf));
		const uint32_t adspSz = mfs.readFile("adsp.mdt", buf, sizeof(buf));
		const uint32_t b00Sz = mfs.readFile("adsp.b00", buf, sizeof(buf));
		printf("FAT16 read: adsp_dtb.mdt=%u adsp.mdt=%u adsp.b00=%u\n", dtbSz, adspSz, b00Sz);
		assert(dtbSz == 4044 && adspSz == 8524 && b00Sz == 1940);
		fclose(fm);
	}

	printf("PASS: test_nuwa_modem_fat\n");
	return 0;
}
