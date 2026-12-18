/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure C11 core for PMK8550 RTC wall-clock offset persistence (/private/var/db/unixnu-rtc-offset).
 * PMK8550 SPMI hardware RTC stays strictly read-only; offset = wall_sec - raw_sec is persisted
 * with magic + version + IEEE CRC32 + plausible wall-clock bounds [2023-01-01, 2040-01-01]. */
#ifndef NUWA_RTC_OFFSET_CORE_H
#define NUWA_RTC_OFFSET_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_RTC_OFFSET_MAGIC   "NUWARTC1"
#define NUWA_RTC_OFFSET_VERSION 1u
#define NUWA_RTC_RECORD_BYTES   32u
/* Plausible wall clock bounds: 2023-01-01T00:00:00Z .. 2040-01-01T00:00:00Z */
#define NUWA_RTC_WALL_MIN_SEC   1672531200LL
#define NUWA_RTC_WALL_MAX_SEC   2208988800LL
#define NUWA_RTC_JUMP_THRESH    2LL

static inline uint32_t nuwa_rtc_crc32(const uint8_t *data, size_t len) {
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < len; ++i) {
		crc ^= data[i];
		for (unsigned b = 0; b < 8u; ++b) {
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
		}
	}
	return ~crc;
}

static inline void nuwa_rtc_put_le32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static inline void nuwa_rtc_put_le64(uint8_t *p, uint64_t v) {
	nuwa_rtc_put_le32(p, (uint32_t)v);
	nuwa_rtc_put_le32(p + 4, (uint32_t)(v >> 32));
}
static inline uint32_t nuwa_rtc_get_le32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t nuwa_rtc_get_le64(const uint8_t *p) {
	return (uint64_t)nuwa_rtc_get_le32(p) | ((uint64_t)nuwa_rtc_get_le32(p + 4) << 32);
}

static inline bool nuwa_rtc_wall_plausible(int64_t wall_sec) {
	return wall_sec >= NUWA_RTC_WALL_MIN_SEC && wall_sec <= NUWA_RTC_WALL_MAX_SEC;
}

/* Encode 32-byte record: [0..7]=magic, [8..11]=version, [12..15]=saved_raw, [16..23]=offset_sec, [24..27]=reserved, [28..31]=crc32 */
static inline bool nuwa_rtc_encode_record(uint8_t out[NUWA_RTC_RECORD_BYTES],
                                          uint32_t raw_sec, int64_t offset_sec) {
	if (!out) return false;
	const int64_t wall = (int64_t)raw_sec + offset_sec;
	if (!nuwa_rtc_wall_plausible(wall)) return false;
	memset(out, 0, NUWA_RTC_RECORD_BYTES);
	memcpy(out, NUWA_RTC_OFFSET_MAGIC, 8u);
	nuwa_rtc_put_le32(out + 8u, NUWA_RTC_OFFSET_VERSION);
	nuwa_rtc_put_le32(out + 12u, raw_sec);
	nuwa_rtc_put_le64(out + 16u, (uint64_t)offset_sec);
	nuwa_rtc_put_le32(out + 24u, 0u);
	nuwa_rtc_put_le32(out + 28u, nuwa_rtc_crc32(out, 28u));
	return true;
}

static inline bool nuwa_rtc_decode_record(const uint8_t in[NUWA_RTC_RECORD_BYTES],
                                          uint32_t cur_raw_sec, int64_t *out_offset,
                                          int64_t *out_wall) {
	if (!in || !out_offset || !out_wall) return false;
	if (memcmp(in, NUWA_RTC_OFFSET_MAGIC, 8u) != 0) return false;
	if (nuwa_rtc_get_le32(in + 8u) != NUWA_RTC_OFFSET_VERSION) return false;
	if (nuwa_rtc_get_le32(in + 28u) != nuwa_rtc_crc32(in, 28u)) return false;
	const int64_t off = (int64_t)nuwa_rtc_get_le64(in + 16u);
	const int64_t wall = (int64_t)cur_raw_sec + off;
	if (!nuwa_rtc_wall_plausible(wall)) return false;
	*out_offset = off;
	*out_wall = wall;
	return true;
}

static inline bool nuwa_rtc_should_save(int64_t cur_wall_sec, uint32_t cur_raw_sec,
                                        int64_t cur_offset, bool has_offset,
                                        int64_t *new_offset) {
	if (!new_offset || !nuwa_rtc_wall_plausible(cur_wall_sec)) return false;
	const int64_t expected = (int64_t)cur_raw_sec + cur_offset;
	int64_t diff = cur_wall_sec - expected;
	if (diff < 0) diff = -diff;
	if (!has_offset || diff >= NUWA_RTC_JUMP_THRESH) {
		*new_offset = cur_wall_sec - (int64_t)cur_raw_sec;
		return true;
	}
	return false;
}

#ifdef __cplusplus
}
#endif
#endif
