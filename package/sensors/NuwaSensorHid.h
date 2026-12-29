/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Kernel glue declarations for the nuwa SSC sensor IOHIDDevice bridge (#30).
 * Adapted from pubglite55-UniXNU-nuwa@378b806 (package/NuwaSensorHid.h, BSD-2-Clause-Patent).
 */
#ifndef NUWA_SENSOR_HID_H
#define NUWA_SENSOR_HID_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void nuwa_sensor_hid_static_init(void) __asm__("__GLOBAL__sub_I_NuwaSensorHid.cpp");
void nuwa_sensor_hid_set_provider(void *resource);
int nuwa_sensor_hid_publish(void *provider, unsigned kind, unsigned flags);
void nuwa_sensor_hid_dispatch_sample(unsigned kind, int32_t x, int32_t y, int32_t z);
void nuwa_sensor_hid_dispatch_orientation(int state);
void nuwa_sensor_hid_dispatch_light(int32_t lux);
void nuwa_sensor_hid_dispatch_proximity(int near, int32_t raw_adc);
void nuwa_sensor_hid_poll(void);

extern volatile uint32_t native_sensor_hid[5][5];

#ifdef __cplusplus
}
#endif

#endif /* NUWA_SENSOR_HID_H */
