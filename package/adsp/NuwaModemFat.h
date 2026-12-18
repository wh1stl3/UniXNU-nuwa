// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only GPT + FAT16 (4 KiB sector) reader for nuwa UFS LUN 4 (sde) modem_a.
// Used to load signed ADSP/WCN7850 firmware directly from /image/* without
// bloating vendor_boot.img or bundling vendor binaries.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace NuwaModemFat {

using ReadBlocksFn = bool (*)(void *ctx, uint64_t lba, uint32_t blocks, void *dst);

static inline uint16_t rdLe16(const uint8_t *p) {
	return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static inline uint32_t rdLe32(const uint8_t *p) {
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
	       (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

static inline uint64_t rdLe64(const uint8_t *p) {
	return static_cast<uint64_t>(rdLe32(p)) | (static_cast<uint64_t>(rdLe32(p + 4)) << 32);
}

static inline char toUpperAscii(char c) {
	return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
}

// Match an 11-byte FAT 8.3 directory entry name against an ASCII filename (e.g. "adsp.mdt").
static inline bool matchFat83(const uint8_t entName[11], const char *want) {
	char norm[11];
	memset(norm, ' ', sizeof(norm));
	size_t i = 0, out = 0;
	while (want[i] && want[i] != '.' && out < 8) {
		norm[out++] = toUpperAscii(want[i++]);
	}
	if (want[i] == '.') {
		++i;
		out = 8;
		while (want[i] && out < 11) {
			norm[out++] = toUpperAscii(want[i++]);
		}
	}
	if (want[i] != '\0') return false;
	return memcmp(entName, norm, 11) == 0;
}

struct Fs {
	ReadBlocksFn readBlocks = nullptr;
	void *ctx = nullptr;
	uint64_t partStartLba = 0;
	uint64_t partBlocks = 0;
	uint32_t bps = 0;          // bytes per FAT sector (512 or 4096)
	uint32_t spc = 0;          // sectors per cluster
	uint32_t fatStart = 0;     // relative sector to partStartLba
	uint32_t rootStart = 0;    // relative sector to partStartLba
	uint32_t rootBlocks = 0;   // root directory sectors
	uint32_t dataStart = 0;    // relative sector to partStartLba
	uint32_t totalClusters = 0;
	uint16_t imageFirstClus = 0;
	uint8_t secBuf[4096];

	bool readPartBlock(uint32_t relLba, void *dst) {
		if (relLba >= partBlocks) return false;
		return readBlocks(ctx, partStartLba + relLba, 1u, dst);
	}

	bool readPartSector(uint32_t relSec, void *dst) {
		if (bps == 4096u) return readPartBlock(relSec, dst);
		if (bps == 0u || (4096u % bps) != 0u) return false;
		const uint32_t perBlk = 4096u / bps;
		const uint32_t relLba = relSec / perBlk;
		const uint32_t off = (relSec % perBlk) * bps;
		uint8_t blkBuf[4096];
		if (!readPartBlock(relLba, blkBuf)) return false;
		memcpy(dst, blkBuf + off, bps);
		return true;
	}

	uint16_t nextCluster(uint16_t clus) {
		if (clus < 2u || clus >= totalClusters + 2u) return 0xFFFFu;
		const uint32_t fatByte = static_cast<uint32_t>(clus) * 2u;
		const uint32_t fatSec = fatStart + (fatByte / bps);
		if (!readPartSector(fatSec, secBuf)) return 0xFFFFu;
		return rdLe16(secBuf + (fatByte % bps));
	}

	// Scan GPT on LUN 4 for partition named `partName` (ASCII, e.g. "modem_a") and mount FAT16.
	bool mountFromGpt(ReadBlocksFn fn, void *c, const char *partName) {
		readBlocks = fn;
		ctx = c;
		if (!readBlocks(ctx, 1u, 1u, secBuf)) return false;
		if (memcmp(secBuf, "EFI PART", 8) != 0) return false;
		const uint64_t peLba = rdLe64(secBuf + 72);
		const uint32_t numEnt = rdLe32(secBuf + 80);
		const uint32_t entSize = rdLe32(secBuf + 84);
		if (entSize < 128u || entSize > 512u || numEnt == 0u || numEnt > 256u) return false;
		const uint32_t perBlock = 4096u / entSize;
		const uint32_t blocks = (numEnt + perBlock - 1u) / perBlock;
		bool found = false;
		for (uint32_t b = 0; b < blocks && !found; ++b) {
			if (!readBlocks(ctx, peLba + b, 1u, secBuf)) return false;
			for (uint32_t e = 0; e < perBlock && (b * perBlock + e) < numEnt; ++e) {
				const uint8_t *ent = secBuf + e * entSize;
				const uint64_t firstLba = rdLe64(ent + 32);
				const uint64_t lastLba = rdLe64(ent + 40);
				if (!firstLba || lastLba < firstLba) continue;
				bool match = true;
				size_t k = 0;
				for (; partName[k] && k < 36; ++k) {
					if (rdLe16(ent + 56 + k * 2) != static_cast<uint8_t>(partName[k])) {
						match = false;
						break;
					}
				}
				if (match && rdLe16(ent + 56 + k * 2) == 0u) {
					partStartLba = firstLba;
					partBlocks = lastLba - firstLba + 1u;
					found = true;
					break;
				}
			}
		}
		if (!found) return false;
		return mountFat16At(partStartLba, partBlocks);
	}

	bool mountFat16At(uint64_t startLba, uint64_t blocks) {
		partStartLba = startLba;
		partBlocks = blocks;
		if (!readPartBlock(0u, secBuf)) return false;
		bps = rdLe16(secBuf + 11);
		spc = secBuf[13];
		const uint16_t rsv = rdLe16(secBuf + 14);
		const uint8_t nfats = secBuf[16];
		const uint16_t rootEnt = rdLe16(secBuf + 17);
		const uint16_t spf16 = rdLe16(secBuf + 22);
		const uint32_t totSec = rdLe16(secBuf + 19) ? rdLe16(secBuf + 19) : rdLe32(secBuf + 32);
		if ((bps != 4096u && bps != 512u && bps != 1024u && bps != 2048u) ||
		    spc == 0u || nfats == 0u || spf16 == 0u || rootEnt == 0u) return false;
		fatStart = rsv;
		rootStart = rsv + static_cast<uint32_t>(nfats) * spf16;
		rootBlocks = (static_cast<uint32_t>(rootEnt) * 32u + bps - 1u) / bps;
		dataStart = rootStart + rootBlocks;
		if (totSec <= dataStart) return false;
		totalClusters = (totSec - dataStart) / spc;
		// Locate "image" directory in root (supports both 8.3 and VFAT LFN entries);
		// partitions without /image (e.g. bluetooth_a/b) fall back to root directory.
		imageFirstClus = 0;
		char lfn[260];
		bool lfnValid = false;
		for (uint32_t b = 0; b < rootBlocks && !imageFirstClus; ++b) {
			if (!readPartSector(rootStart + b, secBuf)) return false;
			for (uint32_t off = 0; off < bps; off += 32u) {
				const uint8_t *d = secBuf + off;
				if (d[0] == 0x00u) break;
				if (d[0] == 0xE5u) { lfnValid = false; continue; }
				if ((d[11] & 0x3Fu) == 0x0Fu) {
					const uint8_t seq = d[0] & 0x1Fu;
					if (d[0] & 0x40u) { memset(lfn, 0, sizeof(lfn)); lfnValid = true; }
					if (lfnValid && seq >= 1u && seq <= 20u) {
						const size_t base = static_cast<size_t>(seq - 1u) * 13u;
						static constexpr uint8_t kPos[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
						for (size_t k = 0; k < 13u && base + k < sizeof(lfn) - 1u; ++k) {
							const uint16_t ch = rdLe16(d + kPos[k]);
							lfn[base + k] = (ch == 0xFFFFu || ch == 0u) ? '\0' :
							                (ch < 128u ? static_cast<char>(ch) : '?');
						}
					}
					continue;
				}
				bool matched = (d[11] & 0x10u) && matchFat83(d, "IMAGE");
				if (!matched && (d[11] & 0x10u) && lfnValid) {
					const char *want = "IMAGE";
					size_t k = 0;
					matched = true;
					while (want[k] || lfn[k]) {
						if (toUpperAscii(want[k]) != toUpperAscii(lfn[k])) { matched = false; break; }
						++k;
					}
				}
				lfnValid = false;
				if (matched) {
					imageFirstClus = rdLe16(d + 26);
					break;
				}
			}
		}
		return true;
	}

	// Find an entry inside a FAT16 directory (startClus == 0 searches root directory).
	bool findInDir(uint16_t startClus, const char *filename, uint16_t *outClus, uint32_t *outSize) {
		uint16_t clus = startClus;
		char lfn[260];
		bool lfnValid = false;
		unsigned guard = 0;
		const bool isRoot = (startClus == 0u);
		while ((isRoot ? (guard == 0u) : (clus >= 2u && clus < 0xFFF8u)) && ++guard < 256u) {
			const uint32_t secCount = isRoot ? rootBlocks : spc;
			const uint32_t baseSec = isRoot ? rootStart : (dataStart + (static_cast<uint32_t>(clus - 2u) * spc));
			for (uint32_t s = 0; s < secCount; ++s) {
				if (!readPartSector(baseSec + s, secBuf)) return false;
				for (uint32_t off = 0; off < bps; off += 32u) {
					const uint8_t *d = secBuf + off;
					if (d[0] == 0x00u) return false;
					if (d[0] == 0xE5u) { lfnValid = false; continue; }
					if ((d[11] & 0x3Fu) == 0x0Fu) {
						const uint8_t seq = d[0] & 0x1Fu;
						if (d[0] & 0x40u) {
							memset(lfn, 0, sizeof(lfn));
							lfnValid = true;
						}
						if (lfnValid && seq >= 1u && seq <= 20u) {
							const size_t base = static_cast<size_t>(seq - 1u) * 13u;
							static constexpr uint8_t kPos[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
							for (size_t k = 0; k < 13u && base + k < sizeof(lfn) - 1u; ++k) {
								const uint16_t ch = rdLe16(d + kPos[k]);
								lfn[base + k] = (ch == 0xFFFFu || ch == 0u) ? '\0' :
								                (ch < 128u ? static_cast<char>(ch) : '?');
							}
						}
						continue;
					}
					bool matched = matchFat83(d, filename);
					if (!matched && lfnValid) {
						size_t k = 0;
						matched = true;
						while (filename[k] || lfn[k]) {
							if (toUpperAscii(filename[k]) != toUpperAscii(lfn[k])) {
								matched = false;
								break;
							}
							++k;
						}
					}
					lfnValid = false;
					if (matched) {
						*outClus = rdLe16(d + 26);
						*outSize = rdLe32(d + 28);
						return true;
					}
				}
			}
			if (!isRoot) clus = nextCluster(clus);
		}
		return false;
	}

	bool findInImage(const char *filename, uint16_t *outClus, uint32_t *outSize) {
		if (imageFirstClus >= 2u && findInDir(imageFirstClus, filename, outClus, outSize)) return true;
		return findInDir(0u, filename, outClus, outSize);
	}

	bool findInSubdir(const char *subdir, const char *filename, uint16_t *outClus, uint32_t *outSize) {
		uint16_t subClus = 0;
		uint32_t subSz = 0;
		const uint16_t base = (imageFirstClus >= 2u) ? imageFirstClus : 0u;
		if (!findInDir(base, subdir, &subClus, &subSz) || subClus < 2u) return false;
		return findInDir(subClus, filename, outClus, outSize);
	}

	// Read up to `maxBytes` of `/image/<filename>` (or `/<filename>`) into `dst`. Returns actual bytes read, or 0 on error.
	uint32_t readFile(const char *filename, void *dst, uint32_t maxBytes) {
		uint16_t clus = 0;
		uint32_t size = 0;
		if (!findInImage(filename, &clus, &size) || size == 0u || size > maxBytes) return 0u;
		uint8_t *out = static_cast<uint8_t *>(dst);
		uint32_t rem = size;
		unsigned guard = 0;
		while (rem > 0u && clus >= 2u && clus < 0xFFF8u && ++guard < 8192u) {
			const uint32_t baseSec = dataStart + (static_cast<uint32_t>(clus - 2u) * spc);
			for (uint32_t s = 0; s < spc && rem > 0u; ++s) {
				if (!readPartSector(baseSec + s, secBuf)) return 0u;
				const uint32_t take = rem < bps ? rem : bps;
				memcpy(out, secBuf, take);
				out += take;
				rem -= take;
			}
			if (rem > 0u) clus = nextCluster(clus);
		}
		return rem == 0u ? size : 0u;
	}
};

}  // namespace NuwaModemFat
