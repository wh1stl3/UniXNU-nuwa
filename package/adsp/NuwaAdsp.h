// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef _NUWA_ADSP_NUWA_ADSP_H_
#define _NUWA_ADSP_NUWA_ADSP_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct NuwaBattmgrTelemetry {
	uint32_t valid;            // 1 when live qcom_battmgr telemetry has been received
	uint32_t capacityPct;      // 0..100
	uint32_t voltageMv;        // e.g. 3850..4480 mV
	int32_t  currentMa;        // signed mA (+ charging or - discharging; normalized in NuwaBattery)
	int32_t  tempDeciC;        // deci-Celsius (e.g. 295 = 29.5 C)
	uint32_t battStatus;       // 1=charging, 2=discharging, 3=not_charging, 4=full
	uint32_t usbOnline;        // 0/1
	uint32_t usbVoltMv;        // mV
	uint32_t usbCurrMa;        // mA
	uint32_t usbCurrMaxMa;     // mA
	uint32_t usbAdapType;      // Qualcomm adapter type
	uint32_t pollCount;
};

void nuwa_adsp_start(void);
bool nuwa_adsp_get_telemetry(struct NuwaBattmgrTelemetry *out);
void nuwa_adsp_status_row(char *buf, size_t cap);
void nuwa_adsp_get_glink_ring(uint32_t out[4]);
bool nuwa_adsp_lun4_done(void);

#ifdef __cplusplus
}
#endif

#endif  // _NUWA_ADSP_NUWA_ADSP_H_
