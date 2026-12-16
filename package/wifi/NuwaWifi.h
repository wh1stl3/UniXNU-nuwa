// SPDX-License-Identifier: BSD-2-Clause-Patent
// WCN7850 (17cb:1107) Wi-Fi Stage 1 bring-up for nuwa (Xiaomi 13 Pro, SM8550, PCIe0).
#ifndef _NUWA_WIFI_NUWA_WIFI_H_
#define _NUWA_WIFI_NUWA_WIFI_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void nuwa_wifi_start(void);
void nuwa_wifi_status_row(char *buf, size_t cap);

#ifdef __cplusplus
}
#endif

#endif  // _NUWA_WIFI_NUWA_WIFI_H_
