// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 (nuwa) Baseband MPSS Stage 1 read-only inventory & SMEM/IPCC probe.
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void nuwa_baseband_start(void);
void nuwa_baseband_status_row(char *buf, size_t cap);

#ifdef __cplusplus
}
#endif
