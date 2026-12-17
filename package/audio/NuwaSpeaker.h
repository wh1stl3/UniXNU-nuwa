// SPDX-License-Identifier: BSD-2-Clause-Patent
// Dual Cirrus Logic CS35L41 smart speaker amplifier bring-up for nuwa (Xiaomi 13 Pro, SM8550).
// Hardware (live.dts): QUPv3_2 SE0 I2C @ 0x00880000 (gpio0 SDA, gpio1 SCL),
//   cs35l41@40 (right "B", reset GPIO 183, IRQ GPIO 99),
//   cs35l41@42 (left  "T", reset GPIO 182, IRQ GPIO 98).
#ifndef _NUWA_AUDIO_NUWA_SPEAKER_H_
#define _NUWA_AUDIO_NUWA_SPEAKER_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void nuwa_speaker_start(void);
void nuwa_speaker_status_row(char *buf, size_t cap);
bool nuwa_speaker_ready(void);
int  nuwa_speaker_set_active(bool enable, uint32_t *outIrq0, uint32_t *outIrq1);
void nuwa_speaker_poll_diag(void);

#ifdef __cplusplus
}
#endif

#endif  // _NUWA_AUDIO_NUWA_SPEAKER_H_
