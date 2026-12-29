/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Minimal portable HID descriptors and report packing for nuwa SSC sensors.
 * Adapted from pubglite55-UniXNU-nuwa@378b806 (package/NuwaSensorsHid.c, BSD-2-Clause-Patent).
 */
#include "NuwaSensorsHid.h"
#include <string.h>

#define NSH_LIGHT_MAX_LUX 100000u

static const NuwaHidKind kKinds[NSH_KIND_COUNT] = {
    {0xFF00, 0x0003, 0x0020, 0x0073, "Nuwa Accelerometer",      "ADSP", 0u},
    {0xFF00, 0x0009, 0x0020, 0x007A, "Nuwa Gyroscope",          "ADSP", 0u},
    {0x0020, 0x008A, 0x0020, 0x008A, "Nuwa Device Orientation", "ADSP", 0u},
    {0xFF00, 0x0004, 0xFF00, 0x0004, "Nuwa Ambient Light",      "ADSP", 0u},
    {NUWA_PROX_USAGE_PAGE, NUWA_PROX_USAGE, NUWA_PROX_USAGE_PAGE, NUWA_PROX_USAGE,
     "Nuwa Proximity", "ADSP", NUWA_PROX_PLACEMENT},
};

/* Keyboard collection prepended for generic IOHIDEventDriver matching (never reports). */
static const uint8_t kKeyboard[] = {
    0x05,0x01,0x09,0x06,0xa1,0x01,0x85,0x01,
    0x05,0x07,0x19,0xe0,0x29,0xe7,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x08,0x81,0x02,
    0x75,0x08,0x95,0x01,0x81,0x03,
    0x19,0x00,0x29,0x65,0x15,0x00,0x25,0x65,
    0x75,0x08,0x95,0x06,0x81,0x00,
    0x85,0x02,0x05,0x0c,0x09,0x40,0x09,0x30,0x09,0xe9,0x09,0xea,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x04,0x81,0x02,
    0x75,0x04,0x95,0x01,0x81,0x03,0xc0
};

static const uint8_t kAccel[] = {
    0x05,0x20,0x09,0x73,0xa1,0x01,0x85,0x04,
    0x0a,0x53,0x04,0x0a,0x54,0x04,0x0a,0x55,0x04,
    0x16,0x00,0x80,0x26,0xff,0x7f,0x36,0x00,0x80,0x46,0xff,0x7f,0x55,0x0d,
    0x75,0x10,0x95,0x03,0x81,0x02,0xc0
};

static const uint8_t kGyro[] = {
    0x05,0x20,0x09,0x7a,0xa1,0x01,0x85,0x06,
    0x0a,0x57,0x04,0x0a,0x58,0x04,0x0a,0x59,0x04,
    0x16,0x00,0x80,0x26,0xff,0x7f,0x36,0x00,0x80,0x46,0xff,0x7f,0x55,0x0d,
    0x75,0x10,0x95,0x03,0x81,0x02,0xc0
};

static const uint8_t kOrient[] = {
    0x05,0x20,0x09,0x8a,0xa1,0x01,0x85,0x05,
    0x06,0x0c,0xff,0x19,0x64,0x29,0x6a,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x07,0x81,0x02,
    0x75,0x01,0x95,0x01,0x81,0x03,
    0x06,0x00,0xff,0x09,0x23,0xa1,0x00,
    0x15,0x00,0x26,0xff,0x00,0x06,0x15,0xff,0x09,0x02,0x95,0x08,0x75,0x08,0x81,0x02,
    0xc0,0xc0
};

#define NSH_PROPERTIES \
    0x85,0x01,0x05,0x20,0x0a,0x0e,0x03,0x0a,0x1b,0x03,0x15,0x00,0x27,0xff,0xff,0xff,0x7f,0x55,0x00,0x75,0x20, \
    0x95,0x02,0xb1,0x02

static const uint8_t kLight[] = {
    0x06,0x00,0xff,0x09,0x04,0xa1,0x01, NSH_PROPERTIES, 0xc0
};

static const uint8_t kProx[] = {
    0x06,0x00,0xff,0x09,0x08,0xa1,0x01, NSH_PROPERTIES, 0xc0
};

const NuwaHidKind *nsh_kind(unsigned kind) {
    return (kind < NSH_KIND_COUNT) ? &kKinds[kind] : NULL;
}

static const uint8_t *kind_desc(unsigned kind, uint32_t *len) {
    switch (kind) {
    case NSH_KIND_ACCEL:  *len = (uint32_t)sizeof(kAccel);  return kAccel;
    case NSH_KIND_GYRO:   *len = (uint32_t)sizeof(kGyro);   return kGyro;
    case NSH_KIND_ORIENT: *len = (uint32_t)sizeof(kOrient); return kOrient;
    case NSH_KIND_LIGHT:  *len = (uint32_t)sizeof(kLight);  return kLight;
    case NSH_KIND_PROX:   *len = (uint32_t)sizeof(kProx);   return kProx;
    default:              *len = 0u;                        return NULL;
    }
}

int nsh_combined_descriptor(unsigned kind, int sensor_only, uint8_t *out, uint32_t capacity, uint32_t *length) {
    if (!out || !length || kind >= NSH_KIND_COUNT) return -1;
    uint32_t klen = 0u;
    const uint8_t *kdesc = kind_desc(kind, &klen);
    if (!kdesc || !klen) return -1;
    const int use_kb = !sensor_only ? 1 : 0;
    const uint32_t pfx = use_kb ? (uint32_t)sizeof(kKeyboard) : 0u;
    if (pfx + klen > capacity) return -1;
    if (pfx) memcpy(out, kKeyboard, pfx);
    memcpy(out + pfx, kdesc, klen);
    *length = pfx + klen;
    return 0;
}

unsigned nsh_stamp_pairs(unsigned kind, uint16_t pairs[2][2]) {
    const NuwaHidKind *k = nsh_kind(kind);
    if (!k || !pairs) return 0u;
    pairs[0][0] = k->page;
    pairs[0][1] = k->usage;
    return 1u;
}

static int16_t fixed16_milli(int32_t v) {
    int64_t scaled = ((int64_t)v * 1000LL) + (v >= 0 ? 32768LL : -32768LL);
    scaled /= 65536LL;
    if (scaled > 32767LL) scaled = 32767LL;
    if (scaled < -32768LL) scaled = -32768LL;
    return (int16_t)scaled;
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

int nsh_pack_motion_report(unsigned kind, int32_t x, int32_t y, int32_t z, uint8_t out[7]) {
    if (!out) return 0;
    if (kind == NSH_KIND_ACCEL) out[0] = NSH_ACCEL_REPORT;
    else if (kind == NSH_KIND_GYRO) out[0] = NSH_GYRO_REPORT;
    else return 0;
    put16(out + 1, (uint16_t)fixed16_milli(x));
    put16(out + 3, (uint16_t)fixed16_milli(y));
    put16(out + 5, (uint16_t)fixed16_milli(z));
    return 7;
}

int nsh_orient_report(int state, uint64_t timestamp, uint8_t out[10]) {
    if (!out || state < 1 || state > 6) return 0;
    out[0] = NSH_ORIENT_REPORT;
    out[1] = (uint8_t)(1u << (unsigned)state);
    for (unsigned i = 0; i < 8u; ++i) {
        out[2u + i] = (uint8_t)((timestamp >> (i * 8u)) & 0xffu);
    }
    return 10;
}

uint32_t nsh_light_lux(int32_t lux) {
    if (lux <= 0) return 0u;
    return ((uint32_t)lux > NSH_LIGHT_MAX_LUX) ? NSH_LIGHT_MAX_LUX : (uint32_t)lux;
}

uint16_t nsh_prox_mask(int near) {
    return nuwa_prox_mask_for_near(near);
}

uint32_t nsh_prox_level(int32_t raw_adc) {
    return (raw_adc > 0) ? (uint32_t)raw_adc : 0u;
}
