// SPDX-License-Identifier: BSD-2-Clause-Patent
// Stage 1 stubs for nuwa (SM8550) iOS 27.0.1 bring-up: satisfies LegacyDisplayProbe.cpp,
// NativeHidInput.cpp, BootLog.c, BootDiagExport.c, BootUiTraceProbe.c, and NativeRamBlock.cpp
// symbols on arm64e static kernel link without pulling unported hardware blobs.
// All definitions are strong non-weak symbols so Apple ld -fixup_chains emits zero DYLD_CHAINED_IMPORT entries.
#include <stddef.h>
#include <stdint.h>

extern "C" {

// Hardware probes (WifiProbe.cpp, AudioProbe.cpp, BacklightProbe.cpp, ShengSleep.cpp) are compiled directly.
// qcom_dwc3_* / qcom_ucsi_* and sheng_usb_probe are deferred on iOS 27 Stage 1 (no d94ap USB ABI fixture yet).
// native_legacy_request_layout is emitted per-build from legacy-display-*.json in LegacyDisplaySupport27.cpp.

// Multi-line weak_import counters in BootLog.c skipped by build-sheng-source-storage.py weak_defaults().
#ifndef NUWA_VIDEO
volatile uint32_t vt_paravirt_stage = 0;
volatile uint32_t vt_paravirt_opens = 0;
volatile uint32_t vt_paravirt_messages = 0;
volatile uint32_t vt_paravirt_refused = 0;
volatile uint32_t vt_host_sessions = 0;
volatile uint32_t vt_host_frames_in = 0;
volatile uint32_t vt_host_frames_out = 0;
volatile uint32_t vt_host_frames_dropped = 0;
volatile uint32_t vt_host_errors = 0;
volatile uint32_t vt_host_error_stage = 0;
#endif

uint64_t cs_native4k_digest_wall[2] = {0, 0};
uint64_t cs_native4k_digest_cpu[2] = {0, 0};
uint64_t cs_native4k_digest_bytes[2] = {0, 0};
uint64_t cs_native4k_chunk_ticks = 0;
uint64_t cs_native4k_record_ticks = 0;

// Deferred Stage 2+ Touch / RamBlock / NativeAdrenoPool hooks.
bool ml_static_mfree_prepare(uintptr_t, size_t) { return false; }
int iokit_physical_descriptor_close_notify(void *, void (*)(void *), void *) { return 5; } // KERN_FAILURE (NativeAdrenoPool unused on iOS 27)
const void *sheng_touch_trace_freeze(uint32_t *total) { if (total) *total = 0; return nullptr; }

// Optional LegacyDisplayProbe.cpp board probes.
#ifndef NUWA_QCA_BLUETOOTH
void sheng_bluetooth_probe(void) {}
#endif
void sheng_board_clock_probe(void) {}
void sheng_ethernet_probe(void) {}
void sheng_gpu_pool_probe(void) {}
void sheng_keyboard_probe(void) {}
#ifndef NUWA_SOFTWARE_AES
void sheng_software_aes_probe(void) {}
#endif
#ifndef NUWA_VIDEO
void sheng_video_probe(void) {}
#endif

// Single-element strong overrides for unused BootLog.c weak rings (BootLogDefaults.o);
// every read in BootLog.c is guarded by its corresponding count/rows/lines/errors == 0.
#ifndef NUWA_VIDEO
char vt_host_trace[1][112] = {{0}};
volatile uint32_t vt_host_trace_count = 0;
#endif
#ifndef XNU_BOOT_PROGRESS
char boot_progress_banner_text[1][120] = {{0}};
volatile unsigned boot_progress_banner_rows = 0;
#endif
#ifndef NUWA_VIDEO
char native_video_fw_error[1][200] = {{0}};
volatile uint32_t native_video_fw_errors = 0;
char native_video_fw_text[1][100] = {{0}};
volatile uint32_t native_video_fw_lines = 0;
#endif
#ifndef NUWA_CAMERA
void nuwa_camera_probe(void) {}
#endif

// Stage 1 strong definitions for deferred arm64e weak_import hooks.
void native_aks_call_detail(uint32_t, uint32_t, uint64_t, int32_t) {}
int native_aks_per_user_not_found(void) { return 0; }
int native_aks_soft_screen_lock(void) { return 0; }
#ifndef NUWA_DPU9
void nuwa_dpu9_backend_probe(void) {}
int native_dpu_retain_ubwc_companion(void) { return 0; }
int native_dpu_set_scanout_slot(void) { return 0; }
bool native_dpu_ubwc_companion_matches(uint64_t, const void *, bool cur_active) { return !cur_active; }
int native_dpu_ubwc_ready(void) { return 0; }
#endif
void sheng_display_standby_notify(void) {}
void sheng_display_standby_wait_awake(void) {}
#ifndef NUWA_VBLANK
void sheng_dpu_vblank_arm(bool) {}
uint64_t sheng_dpu_vblank_last_abs(void) { return 0; }
int sheng_dpu_vblank_register(void (*)(void *), void *) { return -1; }
#endif
void sheng_gpu_note_display_wait(void) {}
void sheng_usb_probe(void) {}
// ArmCpu 13a27d4 weak_import: nuwa has no external display output.
volatile uint32_t native_external_display_active = 0;
// Stage 2B Wi-Fi MHI M3 hooks moved to WifiNet.cpp.

#ifdef NUWA_IOS18_STAGE1
// iOS 18.6.2 (22G100) Stage 1: linear GOP scanout (no DPU9/VBlank), deferred Audio/Video/VPU.
volatile int32_t native_dpu9_stats[8] = {0};
volatile uint32_t native_dpu9_ubwc_mode = 0;
int nuwa_adsp_mic_test(uint32_t, uint32_t *f, uint32_t *p, uint32_t *nz, int32_t *pk) {
    if (f) *f = 0; if (p) *p = 0; if (nz) *nz = 0; if (pk) *pk = 0; return -1;
}
int nuwa_adsp_xm_scan(char *buf, size_t cap) { if (buf && cap) buf[0] = 0; return 0; }
volatile int nuwa_audio_stage = 0;
volatile int nuwa_audio_status = -1;
void nuwa_audio_status_row(char *buf, size_t cap) { if (buf && cap) buf[0] = 0; }
void nuwa_speaker_status_row(char *buf, size_t cap) { if (buf && cap) buf[0] = 0; }
void nuwa_vblank_get_stats(uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    if (a) *a = 0; if (b) *b = 0; if (c) *c = 0; if (d) *d = 0;
}
void nuwa_vblank_set_suspended(bool) {}
void nuwa_video_diag_dump(char *buf, size_t cap) { if (buf && cap) buf[0] = 0; }
void nuwa_video_status_row(char *buf, size_t cap) { if (buf && cap) buf[0] = 0; }
void nuwa_ucsi_status_row(char *buf, size_t cap) { if (buf && cap) buf[0] = 0; }
int sheng_sched_has_active_gpu_render(void) { return 0; }
void sheng_sched_note_gpu_client_thread(void *) {}
// ArmCpu PSCI idle hook pointers (defined by sheng-psci-idle.patch on xnu-12377).
void *arm64_platform_idle_enter_hook = nullptr;
void *arm64_platform_idle_resume_hook = nullptr;
// QcomDwc3 / UCSI deferred in Stage 1 so NuwaUsbDebug owns DWC3 for COM3.
void qcom_dwc3_vbus(int) {}
uint32_t qcom_ucsi_start(uint8_t *) { return 0; }
uint32_t qcom_ucsi_receive(const uint8_t *, uint32_t, uint8_t *) { return 0; }
uint32_t qcom_ucsi_tick(uint8_t *) { return 0; }
bool qcom_ucsi_polling(void) { return false; }
uint32_t qcom_ucsi_request_data_host(uint8_t *) { return 0; }
int qcom_ucsi_data_host(void) { return -95; }
bool qcom_ucsi_connection(uint32_t *, uint32_t *) { return false; }
#endif

}
