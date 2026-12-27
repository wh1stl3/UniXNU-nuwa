/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Cirrus Logic CS35L41 Halo DSP firmware loader for nuwa (2x CS35L41).
 * Ported from UniXNU-sheng/package/ShengCs35Halo.h and adapted for CS35L41
 * register map and FIRMWARE_HALO_CSPL (0x400a4) / CSPL (0xcd) controls. */
#ifndef NUWA_CS35_HALO_H
#define NUWA_CS35_HALO_H
#include "NuwaStockAudio.h"
#ifdef __cplusplus
extern "C" {
#endif
#define CS35_HALO_MAX_ALGORITHMS 128u
#define CS35_HALO_TRANSFER_BYTES 128u
#define NUWA_CS35_AMPS 2u
typedef struct {uint32_t id, version, xm, xm_words, ym, ym_words;} Cs35Algorithm;
typedef struct {Cs35Algorithm algorithms[CS35_HALO_MAX_ALGORITHMS + 1]; uint32_t count;} Cs35Algorithms;
typedef struct {
    void *context;
    int (*read)(void *, uint32_t reg, uint8_t *, uint32_t);
    int (*write)(void *, uint32_t reg, const uint8_t *, uint32_t);
    void (*delay_ms)(void *, uint32_t);
} Cs35HaloIo;
int cs35_halo_algorithms(const uint8_t *, uint32_t, Cs35Algorithms *);
int cs35_halo_read_algorithms(const Cs35HaloIo *, Cs35Algorithms *);
int cs35_halo_coefficient_register(const Cs35Algorithms *, const Cs35Coefficient *, uint32_t *);
int cs35_halo_control_register(const Cs35Algorithms *, const Cs35Control *, uint32_t *);
int cs35_halo_preload(const Cs35HaloIo *, const NuwaStockAudio *, unsigned amp, Cs35Algorithms *);
enum {Cs35HaloIdle, Cs35HaloRunning, Cs35HaloPlaying, Cs35HaloAudible, Cs35HaloPoisoned, Cs35HaloLoaded};
typedef struct {
    Cs35Algorithms algorithms;
    uint32_t halo, cspl_enable, cspl_state, cspl_error, ambient, balance, phase;
    uint32_t fault_reg, fault_value, fault_io, fault_phase;
} Cs35HaloRuntime;
int cs35_halo_load(const Cs35HaloIo *, const NuwaStockAudio *, unsigned amp, Cs35HaloRuntime *);
int cs35_halo_start(const Cs35HaloIo *, Cs35HaloRuntime *);
int cs35_halo_resume(const Cs35HaloIo *, Cs35HaloRuntime *);
int cs35_halo_pause(const Cs35HaloIo *, Cs35HaloRuntime *);
int cs35_halo_boot(const Cs35HaloIo *, const NuwaStockAudio *, unsigned amp, Cs35HaloRuntime *);
int cs35_halo_check(const Cs35HaloIo *, Cs35HaloRuntime *);
int cs35_halo_output(const Cs35HaloIo *, Cs35HaloRuntime *);
int cs35_halo_mute(const Cs35HaloIo *, Cs35HaloRuntime *);
int cs35_halo_shutdown(const Cs35HaloIo *, Cs35HaloRuntime *);
#ifdef __cplusplus
}
#endif
#endif
