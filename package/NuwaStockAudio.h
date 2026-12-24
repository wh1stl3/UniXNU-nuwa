/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Build-time CS35L41 stock Halo DSP firmware inputs for Xiaomi 13 Pro (nuwa).
 * Definitions contain no proprietary bytes; generated data lives strictly under
 * .cache/nuwa-stock-audio/ (never committed to Git). */
#ifndef NUWA_STOCK_AUDIO_H
#define NUWA_STOCK_AUDIO_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {uint32_t reg, bytes; const uint8_t *data;} Cs35FirmwareSegment;
typedef struct {
    uint32_t kind, offset, algorithm, version, bytes;
    const uint8_t *data;
} Cs35Coefficient;
typedef struct {
    uint32_t algorithm, kind, words, bytes;
    const char *name;
} Cs35Control;
typedef struct {
    const Cs35Coefficient *coefficients;
    uint32_t count;
    uint32_t slot;
} NuwaCs35AmpData;
typedef struct {
    uint32_t available;
    const Cs35FirmwareSegment *firmware;
    uint32_t firmware_count;
    const Cs35Control *controls;
    uint32_t control_count;
    NuwaCs35AmpData amps[2]; /* 0: 0x40 bottom/right (B), 1: 0x42 top/left (T) */
} NuwaStockAudio;
extern const NuwaStockAudio nuwa_stock_audio;
#ifdef __cplusplus
}
#endif
#endif
