// SPDX-License-Identifier: BSD-2-Clause-Patent
// Temporary iOS 27 Stage 1 defaults for iOS 16 driver interfaces that are not ported yet
// (consumed by NuwaUsbDebug status rows). Delete each group when its driver is ported;
// delete this file when empty. `nuwa_spmi_lock/unlock` move back to NuwaButtons.cpp with
// the buttons driver.
#include <IOKit/IOLib.h>
#include <IOKit/IOReturn.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <libkern/libkern.h>
#include <string.h>

static void writeNa(char *buf, size_t cap, const char *label) {
	if (!buf || cap == 0u) return;
	snprintf(buf, cap, "%s n/a", label);
}

extern "C" {

// SPMI bus lock moved to ButtonProbe.cpp in Stage 2A.

// iOS 27 Stage 2A: Display / Panel / VBlank telemetry (direct snapshot moved to LegacyDisplayProbe.cpp).
volatile uint32_t nuwa_dsp_num_layers[2] = {0u, 0u};
volatile uint32_t nuwa_dsp_offer_geom[3] = {0u, 0u, 0u};
volatile uint32_t nuwa_dsp_rej_reason = 0u;
volatile uint32_t nuwa_dsp_rej_req[16] = {};
volatile uint64_t nuwa_dsp_rej_surf[7] = {};
volatile uint32_t nuwa_dsp_vb = 0u;
volatile uint32_t nuwa_dsp_vo = 0u;
volatile uint32_t nuwa_dsp_vy = 0u;
void nuwa_vblank_get_stats(uint32_t *enabled, uint32_t *armed, uint64_t *irqs, uint32_t *spurious, uint32_t *faulted) {
	if (enabled) *enabled = 0u;
	if (armed) *armed = 0u;
	if (irqs) *irqs = 0u;
	if (spurious) *spurious = 0u;
	if (faulted) *faulted = 0u;
}

// iOS 27 Stage 2A: HID / Touch telemetry & injection moved to NuwaFtm5Touch.cpp / ButtonProbe.cpp.

// iOS 27 Stage 1: GPU MMIO/diag telemetry not ported; COM3 reports n/a.
volatile uint8_t *nuwa_gpu_mmio_base = nullptr;
size_t nuwa_gpu_mmio_bytes = 0u;
void nuwa_gpu_boot_diag_rows(char *r44, size_t n44, char *r45, size_t n45, char *r47, size_t n47) {
	writeNa(r44, n44, "GPU_DIAG");
	writeNa(r45, n45, "GPU_DIAG");
	writeNa(r47, n47, "GPU_DIAG");
}

// iOS 27 Stage 1: Audio / Speaker telemetry not ported; ADSP telemetry moved to AdspProbe.cpp.
int nuwa_adsp_mic_test(uint32_t, uint32_t *outFrames, uint32_t *outPeriods, uint32_t *outNonZero, int32_t *outPeak) {
	if (outFrames) *outFrames = 0u;
	if (outPeriods) *outPeriods = 0u;
	if (outNonZero) *outNonZero = 0u;
	if (outPeak) *outPeak = 0;
	return -19;
}
int nuwa_adsp_xm_scan(char *buf, size_t cap) { writeNa(buf, cap, "ADSP_XM"); return -19; }
volatile int nuwa_audio_stage = 0;
volatile int nuwa_audio_status = 0;
void nuwa_audio_status_row(char *buf, size_t cap) { writeNa(buf, cap, "AUDIO"); }
void nuwa_speaker_status_row(char *buf, size_t cap) { writeNa(buf, cap, "SPK"); }

// iOS 27 Stage 1: Wi-Fi / Bluetooth / Baseband telemetry not ported; COM3 reports n/a.
volatile uint32_t nuwa_wifi_aj_stats[6] = {};
void nuwa_wifi_scan_now(char *buf, size_t cap) { writeNa(buf, cap, "WIFI_SCAN"); }
void nuwa_wifi_status_row(char *buf, size_t cap) { writeNa(buf, cap, "WIFI"); }
void nuwa_bt_status_row(char *buf, size_t cap) { writeNa(buf, cap, "BT"); }
void nuwa_baseband_status_row(char *buf, size_t cap) { writeNa(buf, cap, "BB"); }

// iOS 27 Stage 1: Camera / Video / Flash telemetry not ported; COM3 reports n/a.
void nuwa_camera_status_row(char *buf, size_t cap) { writeNa(buf, cap, "CAM"); }
void nuwa_video_diag_dump(char *buf, size_t cap) { writeNa(buf, cap, "VPU_DIAG"); }
void nuwa_video_status_row(char *buf, size_t cap) { writeNa(buf, cap, "VPU"); }
int nuwa_flash_pulse_safe(uint32_t, uint32_t) { return -19; }

// iOS 27 Stage 1: Storage / Data / Root / AKS / AppSync / Wallpaper telemetry not ported; COM3 reports n/a.
volatile uint32_t native_data_bitmap_us = 0u;
volatile uint32_t native_data_tier_gib = 0u;
const char *volatile nuwa_data_persist_open_why = "n/a";
volatile int32_t nuwa_ram_block_reject = 0;
volatile uint32_t nuwa_aks_identity_bytes = 0u;
volatile uint32_t nuwa_appsync_loaded_count = 0u;
volatile int nuwa_cryptex_os_stage = 0;
volatile int nuwa_cryptex_os_status = 0;
volatile int nuwa_staged_union_stage = 0;
volatile int nuwa_staged_union_status = 0;
volatile int nuwa_wallpaper_stage = 0;
volatile int nuwa_wallpaper_status = 0;

// iOS 27 Stage 1: SoftwareAES telemetry not ported; COM3 reports n/a.
volatile uint32_t native_aes_kat_status = 0u;
volatile uint32_t native_aes_registered = 0u;
volatile int32_t nuwa_aes_init_rc = -19;
void nuwa_aes_install(void) {}
void nuwa_aes_probe_row(char *buf, size_t cap) { writeNa(buf, cap, "AES"); }

// iOS 27 Stage 2A: Thermal cap telemetry moved to CpuFreqProbe.cpp; BootProgress/IOKit busy moved to BootProgress.c / LegacyDisplayProbe.cpp.

}
