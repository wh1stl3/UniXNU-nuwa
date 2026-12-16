// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 (nuwa) Front/Rear Camera Stage 1 read-only CCI Sensor Chip ID probe.
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void nuwa_camera_start(void);
void nuwa_camera_status_row(char *buf, size_t cap);

#ifdef __cplusplus
}
#endif
