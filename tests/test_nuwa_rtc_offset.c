/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for NuwaRtcOffsetCore.h (PMK8550 RTC wall-clock offset persistence). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../package/power/NuwaRtcOffsetCore.h"

int main(void) {
	uint8_t rec[NUWA_RTC_RECORD_BYTES];
	const uint32_t raw1 = 102000u;
	const int64_t wall1 = 1797600000LL; /* 2026-12-18 */
	const int64_t off1 = wall1 - (int64_t)raw1;

	/* 1. Normal encode & decode across simulated reboot (raw advances +120s) */
	assert(nuwa_rtc_encode_record(rec, raw1, off1));
	int64_t decOff = 0, decWall = 0;
	assert(nuwa_rtc_decode_record(rec, raw1 + 120u, &decOff, &decWall));
	assert(decOff == off1);
	assert(decWall == wall1 + 120LL);

	/* 2. Corrupt magic / CRC / version rejected fail-closed */
	uint8_t bad[NUWA_RTC_RECORD_BYTES];
	memcpy(bad, rec, sizeof(bad));
	bad[20] ^= 0x01u;
	assert(!nuwa_rtc_decode_record(bad, raw1 + 120u, &decOff, &decWall));
	memcpy(bad, rec, sizeof(bad));
	bad[0] = 'X';
	assert(!nuwa_rtc_decode_record(bad, raw1 + 120u, &decOff, &decWall));

	/* 3. Implausible wall clock (year 1970 or year 2099) rejected */
	assert(!nuwa_rtc_encode_record(rec, raw1, 0LL));
	assert(!nuwa_rtc_encode_record(rec, raw1, 4000000000LL));

	/* 4. Jump detection threshold >= 2s */
	int64_t nextOff = 0;
	assert(!nuwa_rtc_should_save(wall1 + 121LL, raw1 + 120u, off1, true, &nextOff));
	assert(nuwa_rtc_should_save(wall1 + 125LL, raw1 + 120u, off1, true, &nextOff));
	assert(nextOff == off1 + 5LL);

	printf("TEST_NUWA_RTC_OFFSET PASS\n");
	return 0;
}
