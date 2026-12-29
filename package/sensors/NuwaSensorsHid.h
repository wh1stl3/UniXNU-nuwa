/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Minimal portable HID policy for nuwa SSC sensors (accel/gyro/orientation/ALS/proximity).
 * Adapted from pubglite55-UniXNU-nuwa@378b806 (package/NuwaSensorsHid.h, BSD-2-Clause-Patent).
 * Proximity mask uses NEAR=0x0440 (Receiver | ReceiverCrudeMonitoring) per NuwaProxHidPolicy.h.
 */
#ifndef NUWA_SENSORS_HID_H
#define NUWA_SENSORS_HID_H

#include <stddef.h>
#include <stdint.h>
#include "NuwaProxHidPolicy.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    NSH_KIND_ACCEL  = 0,
    NSH_KIND_GYRO   = 1,
    NSH_KIND_ORIENT = 2,
    NSH_KIND_LIGHT  = 3,
    NSH_KIND_PROX   = 4,
    NSH_KIND_COUNT  = 5
};

#define NSH_EVENT_AMBIENT_LIGHT 12u
#define NSH_EVENT_PROXIMITY     14u
#define NSH_ACCEL_REPORT        4u
#define NSH_ORIENT_REPORT       5u
#define NSH_GYRO_REPORT         6u
#define NSH_PROXIMITY_NEAR      NUWA_PROX_MASK_NEAR

typedef struct {
    uint16_t page, usage;
    uint16_t collection_page, collection_usage;
    const char *product;
    const char *transport;
    uint32_t placement;
} NuwaHidKind;

const NuwaHidKind *nsh_kind(unsigned kind);
int nsh_combined_descriptor(unsigned kind, int sensor_only, uint8_t *out, uint32_t capacity, uint32_t *length);
unsigned nsh_stamp_pairs(unsigned kind, uint16_t pairs[2][2]);
int nsh_pack_motion_report(unsigned kind, int32_t x, int32_t y, int32_t z, uint8_t out[7]);
int nsh_orient_report(int state, uint64_t timestamp, uint8_t out[10]);
uint32_t nsh_light_lux(int32_t lux);
uint16_t nsh_prox_mask(int near);
uint32_t nsh_prox_level(int32_t raw_adc);

#ifdef __cplusplus
}
#endif

#endif /* NUWA_SENSORS_HID_H */
