/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8550 (nuwa) USB 2.0 High-Speed DWC3 CDC-ACM Debug & Automated Reboot-to-Fastboot Driver.
 *
 * Hardware facts verified from nuwa live.dts & BootResetCore.h / SmmuBypass.h:
 *   GCC USB30_PRIM : 0x00139000 (GDSCR +0x004 bit31 PWR_ON, MASTER_CBCR +0x018 bit31 CLK_OFF,
 *                                CFG_NOC_AXI_CBCR +0x088 bit31 CLK_OFF)
 *   DWC3           : 0x0a600000 (size 0xe000, HS-only gadget, UEFI leaves eUSB2 PHY + PM8550B repeater on)
 *   apps-smmu      : 0x15000000 (Stream ID 0x40, shared top bypass bank via SmmuBypass.h)
 *   SPMI v7 SDAM   : core=0x0c400000, cnfg=0x0c42d000, obs=0x0c440000, chnls=0x0c500000 (PPID 0x071, cell 0x48 = 2)
 *   PSCI Reset     : smc #0 with x0=0x84000009 (SYSTEM_RESET)
 *
 * Host interface:
 *   USB CDC-ACM (VID 0x1209, PID 0x316D, binds natively to Windows usbser.sys COMx / Linux ttyACMx).
 *   - Bulk IN  (EP 0x81): live kernel console + BootProgress snapshot + command replies.
 *   - Bulk OUT (EP 0x01): ASCII commands: "ping\n", "status\n", "reboot\n", "reboot-fastboot\n".
 *   - EP0 Vendor Control: bmRequestType=0x40, bRequest=0xFB, wValue=2 -> reboot-fastboot; wValue=1 -> reboot.
 */
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>
#include <sys/dirent.h>
#include <sys/fcntl.h>
#include <sys/msgbuf.h>
#include <sys/proc.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/uio.h>
#include <sys/vnode.h>
#include "power/NuwaSleepWatchdog.h"

#include "../nuwa-touch/BootResetCore.h"
#include "../NuwaPasscodeEscapePolicy.h"
#include "SmmuBypass.h"
extern "C" {
extern uint32_t ml_outside_memory_pages;
extern uint32_t ml_outside_memory_refused;
extern int vm_compressor_mode;
extern unsigned int page_shift_user32;
extern unsigned int arm_hardware_page_size;
extern unsigned int kern_feature_overrides;
extern int write_protect_c_segs __attribute__((weak_import));
extern volatile uint32_t native_adreno_ledger_diag[4] __attribute__((weak_import));
extern volatile uint32_t native_adreno_reclaim_diag[4] __attribute__((weak_import));
extern volatile uint32_t nuwa_wifi_aj_stats[6];
extern volatile uint32_t nuwa_wifi_scan_stats[7];
extern volatile uint32_t nuwa_wifi_bg_scan_throttled __attribute__((weak_import));
extern volatile uint32_t nuwa_wifi_scan_stale_ignored __attribute__((weak_import));
extern int nuwa_dump_proc_threads(const char *match, char *out, size_t cap) __attribute__((weak_import));
extern int armcpu_spi_share(uint32_t intid, void (*handler)(void *), void *context) __attribute__((weak_import));
extern volatile uint32_t native_aks_opens __attribute__((weak_import));
extern volatile uint32_t native_aks_calls __attribute__((weak_import));
unsigned armcpu_stats_row(unsigned index, char *row, unsigned size);
void nuwa_vblank_get_stats(uint32_t *enabled, uint32_t *armed, uint64_t *irqs, uint32_t *spurious, uint32_t *faulted);
void nuwa_vblank_get_diag(uint32_t *suspended, int32_t *attachRc) __attribute__((weak_import));
void nuwa_panel_get_stats(uint32_t *mode, uint32_t *peakHz, uint32_t *switches,
                          uint32_t *teBeforeUs, uint32_t *teAfterUs,
                          uint32_t *vsyncBase, uint32_t *vsyncCur,
                          uint32_t *lastDbv, int32_t *lastRc);
void nuwa_panel_sleep_stats(uint32_t *sleeping, uint32_t *inCnt, uint32_t *outCnt, int32_t *errOut) __attribute__((weak_import));
uint32_t nuwa_panel_measure_te_us(void);
uint32_t nuwa_panel_read_vsync_reg(void);
int nuwa_panel_set_mode(uint32_t newMode);
void nuwa_panel_get_regs(uint32_t dsiRegs[7], uint32_t teRegs[9]);
void nuwa_audio_reboot_quiesce(int atomic_ctx) __attribute__((weak_import));
void nuwa_battery_prepare_reboot(void) __attribute__((weak_import));
void nuwa_chg_ctrl_row(char *buf, size_t cap) __attribute__((weak_import));
int nuwa_chg_set_bypass_mode(uint32_t mode) __attribute__((weak_import));
int nuwa_chg_set_limit_soc(uint32_t lim) __attribute__((weak_import));
int nuwa_chg_set_bypass_floor(uint32_t flr) __attribute__((weak_import));
void nuwa_panel_measure_timing(uint32_t *wrPerUs, uint32_t *wrActUs, uint32_t *rdPerUs, uint32_t *vInit);
uint32_t nuwa_panel_measure_dsi_busy_us(void);
void nuwa_panel_get_dispcc(uint32_t out[12]);
void nuwa_panel_get_phy_vig(uint32_t phy[12], uint32_t vig[12]);
int nuwa_panel_set_vig_qos(uint32_t mode);
int nuwa_panel_set_vsync_count(uint32_t count);
int nuwa_panel_set_mdp_cfg(uint32_t srcSel, uint32_t hidDiv, uint32_t *outEstKhz);
void nuwa_wifi_scan_now(char *buf, size_t cap);
uint32_t nuwa_touch_disp_on(void) __attribute__((weak_import));
extern volatile uint32_t native_touch_irq_stats[4] __attribute__((weak_import));
extern volatile uint32_t nuwa_touch_irq_ext[8] __attribute__((weak_import));
extern volatile uint32_t native_touch_ttw[4] __attribute__((weak_import));
extern volatile uint32_t native_touch_cost[9] __attribute__((weak_import));
extern volatile uint32_t nuwa_touch_diag[4] __attribute__((weak_import));
extern "C" void nuwa_touch_request_recover(void) __attribute__((weak_import));
extern char boot_progress_panic_text[2048] __attribute__((weak_import));
}

#include "../common/AppsSmmuLock.h"
#include "NuwaLastHangCore.h"
#include "NuwaDwc3RecoveryCore.h"
#include "NuwaDwc3IrqCore.h"
extern "C" void nuwa_lasthang_capture_lockless(uint32_t reason);
extern "C" void nuwa_lasthang_dump_to_usb(bool withKlog);
extern "C" void nuwa_pon_reasons_text(char *buf, size_t cap) __attribute__((weak_import));
#include "../common/NuwaRamTier.h"
#include "NuwaUsbHotplugCore.h"
#include "NuwaAutotestCore.h"
#include "NuwaNetLogSysctlCore.h"
#include "../NuwaPid1TraceCore.h"

extern "C" {
void nuwa_usb_debug_install(void);
void nuwa_usb_log_putc(char c);
void nuwa_usb_log_write(const char *s, size_t n);

extern char boot_progress_banner_text[49][120];
extern volatile unsigned boot_progress_banner_rows;
extern char boot_process_rows[10][120];
extern char native_cpufreq_row[120];
extern volatile uint32_t native_legacy_swapstat[16];
extern volatile uint32_t native_legacy_direct[32];
extern volatile uint32_t native_legacy_surfaces[14];
extern volatile uint32_t nuwa_adsp_ipcc_id;
extern volatile uint32_t nuwa_adsp_qmp_st;
extern volatile uint32_t native_adreno_fence_wait[8];
extern volatile int32_t native_dpu9_stats[8] __attribute__((weak_import));
extern volatile uint32_t native_dpu9_ubwc_diag[10] __attribute__((weak_import));
extern volatile int32_t native_dpu9_ubwc_mode __attribute__((weak_import));
extern volatile int32_t nuwa_sensor_stats[16] __attribute__((weak_import));
extern volatile int32_t nuwa_sensor_accel[3] __attribute__((weak_import));
extern volatile int32_t nuwa_sensor_gyro[3] __attribute__((weak_import));
extern volatile uint32_t nuwa_sensor_als __attribute__((weak_import));
extern volatile int32_t nuwa_sensor_prox_state[4] __attribute__((weak_import));
extern volatile uint32_t native_sensor_hid[5][5] __attribute__((weak_import));
extern char nuwa_sensor_chip[64] __attribute__((weak_import));
extern char nuwa_sensor_frpc_trace[2048] __attribute__((weak_import));
void nuwa_cam_status_row(char *buf, size_t cap) __attribute__((weak_import));
extern char native_gpu_coherence_row[120];
extern char boot_progress_ext[8][48] __attribute__((weak_import));
extern char boot_progress_ext_wide[2][112] __attribute__((weak_import));
extern volatile uint32_t native_legacy_stage __attribute__((weak_import));
extern volatile uint32_t native_legacy_swap_validation_calls __attribute__((weak_import));
extern volatile uint32_t native_legacy_swap_validation_result __attribute__((weak_import));
extern volatile uint32_t native_legacy_swap_validation_reason __attribute__((weak_import));
extern volatile uint32_t native_legacy_swap_accepted_count __attribute__((weak_import));
extern volatile uint32_t native_legacy_swap_rejected_count __attribute__((weak_import));
extern volatile uint32_t native_legacy_rej_reason __attribute__((weak_import));
extern volatile uint32_t native_gpu_metal_stage __attribute__((weak_import));
extern volatile uint32_t native_gpu_probe_done __attribute__((weak_import));
extern volatile int native_gpu_addon_files __attribute__((weak_import));
extern volatile int native_gpu_addon_written __attribute__((weak_import));
extern volatile int native_gpu_addon_same __attribute__((weak_import));
extern volatile int native_gpu_addon_failed __attribute__((weak_import));
extern volatile int native_gpu_addon_error __attribute__((weak_import));
extern volatile int native_gpu_addon_stage __attribute__((weak_import));
extern volatile int native_gpu_addon_status __attribute__((weak_import));
extern volatile int native_gpu_addon2_stage __attribute__((weak_import));
extern volatile int native_gpu_addon2_status __attribute__((weak_import));
extern volatile int native_gpu_addon3_stage __attribute__((weak_import));
extern volatile int native_gpu_addon3_status __attribute__((weak_import));
extern void nuwa_gpu_vn_stats(uint32_t out[6], char bundleProc[17], char pluginProc[17]) __attribute__((weak_import));
extern volatile uint32_t native_adreno_cp_aperture[4];
extern volatile uint32_t nuwa_rtc_raw;
extern volatile int32_t nuwa_rtc_status;
void clock_set_calendar_microtime(clock_sec_t secs, clock_usec_t microsecs);
extern volatile uint32_t native_ufs_dpu_state;
extern uint32_t native_ufs_dpu_live(unsigned reg);
extern volatile int nuwa_audio_stage;
extern volatile int nuwa_audio_status;
extern volatile int native_staged_apps_stage;
extern volatile int native_staged_apps_files;
extern volatile int native_staged_apps_failed;
extern volatile int native_staged_apps_error;
void nuwa_adsp_status_row(char *buf, size_t cap);
void nuwa_adsp_get_glink_ring(uint32_t out[4]);
void nuwa_speaker_status_row(char *buf, size_t cap);
void nuwa_audio_status_row(char *buf, size_t cap);
void nuwa_wifi_status_row(char *buf, size_t cap);
void nuwa_wifi_traffic_row(char *buf, size_t cap) __attribute__((weak_import));
void nuwa_wifi_dump_notes(char *buf, size_t cap, unsigned maxLines) __attribute__((weak_import));
void nuwa_bt_status_row(char *buf, size_t cap);
extern char nuwa_fts_row[120];
extern volatile uint32_t nuwa_hid_rpt_ok;
extern volatile uint32_t nuwa_hid_rpt_err;
extern volatile uint32_t nuwa_hid_rpt_offline;
extern volatile int32_t nuwa_hid_rpt_last_err;
void nuwa_charge_auth_status_row(char *buf, size_t cap);
void nuwa_battery_diag_row(char *buf, size_t cap);
extern volatile int32_t native_qrtr_stats[16];
extern char native_qrtr_text[96];
void nuwa_ucsi_status_row(char *buf, size_t cap) __attribute__((weak_import));
void nuwa_sleep_status_row(char *buf, size_t cap);
extern "C" int nuwa_bb_gnss_ctl(int start) __attribute__((weak_import));
extern "C" void nuwa_bb_gnss_status(char *buf, size_t cap) __attribute__((weak_import));
extern "C" void nuwa_cam_imx989_probe_text(char *buf, size_t cap) __attribute__((weak_import));
void nuwa_video_status_row(char *buf, size_t cap);
void nuwa_video_diag_dump(char *buf, size_t cap);
void nuwa_rtc_persist_stats(int64_t *outOff, uint32_t *outRestored, uint32_t *outSaves, uint32_t *outErrs);
extern volatile int32_t native_flash_stats[16];
int nuwa_flash_pulse_safe(uint32_t ma, uint32_t ms);
extern volatile int32_t native_haptics_stats[10];
extern volatile int32_t native_buttons_stats[10];
extern volatile uint32_t nuwa_buttons_ext[4] __attribute__((weak_import));
int nuwa_haptics_tap(uint32_t strength_milli);
int nuwa_adsp_mic_test(uint32_t durationMs, uint32_t *outFrames, uint32_t *outPeriods,
                       uint32_t *outNonZero, int32_t *outPeak);
extern volatile uint32_t nuwa_therm_cpu_cap_pct;
extern volatile uint32_t nuwa_therm_gpu_max_lvl;
extern volatile uint32_t native_gpu_llcc[16] __attribute__((weak_import));
extern volatile uint32_t native_gpu_ifpc[12] __attribute__((weak_import));
extern volatile uint32_t native_cpuss_llcc[11] __attribute__((weak_import));
extern void nuwa_backlight_get_stats(uint32_t *lastReq, uint32_t *lastWr, int32_t *hz120Rc);
extern void nuwa_backlight_get_ramp_stats(uint32_t *wakeRamps, uint32_t *sleepRamps, uint32_t *skips, uint32_t *lastSteps) __attribute__((weak_import));
extern volatile int32_t native_backlight_stats[16];
extern volatile int32_t native_battery_stats[16];
extern volatile uint32_t vt_host_frames_out __attribute__((weak_import));
extern volatile uint32_t vt_host_sessions __attribute__((weak_import));
extern uint64_t armcpu_spi_count(uint32_t intid) __attribute__((weak_import));
extern volatile uint32_t armcpu_core_timer[8] __attribute__((weak_import));
extern volatile uint32_t armcpu_core_sgi[8] __attribute__((weak_import));
extern uint64_t nuwa_battery_get_age_ms(void) __attribute__((weak_import));
extern void nuwa_cpufreq_pwr_snapshot(
    uint64_t *totalNs, uint64_t bandNs[3][4], uint64_t busyNs[3],
    uint64_t memTierNs[3], uint64_t l3TierNs[3], uint32_t curMhz[3],
    uint32_t *memTier, uint32_t *l3Mhz, uint32_t schedDiag[6]) __attribute__((weak_import));
extern void nuwa_gpu_pwr_snapshot(
    uint64_t *totalNs, uint64_t *busyNs, uint64_t oppNs[9],
    uint64_t *ifpcOffNs, uint64_t *ifpcOnNs, uint32_t *curOpp, uint32_t *curBw) __attribute__((weak_import));
extern void nuwa_panel_ltpo_snapshot(uint64_t divNs[4], uint32_t *curDiv, uint32_t *dbv) __attribute__((weak_import));
extern bool nuwa_panel_is_sleeping(void) __attribute__((weak_import));
extern void nuwa_backlight_force(uint32_t level);
extern IOReturn nuwa_hid_send_1finger(bool tip, uint16_t x, uint16_t y, uint8_t contact_id, uint8_t count);
extern IOReturn nuwa_hid_send_buttons(uint8_t mask);
extern volatile uint32_t nuwa_hid_stage;
extern volatile uint32_t native_hid_input_events[8] __attribute__((weak_import));
extern volatile int native_hid_input_results[8] __attribute__((weak_import));
extern volatile uint32_t native_touch_frames __attribute__((weak_import));
extern volatile uint32_t native_touch_contacts __attribute__((weak_import));
extern volatile uint32_t native_touch_hid_reports __attribute__((weak_import));
extern void native_legacy_direct_snapshot_sync(void);
extern void nuwa_boot_progress_copy_crashes(char *out, size_t cap);
extern void nuwa_aes_install(void);
extern void boot_log_panic_flush(void) __attribute__((weak_import));
extern volatile uint32_t boot_log_state __attribute__((weak_import));
extern volatile uint32_t boot_log_rounds __attribute__((weak_import));
extern volatile uint32_t boot_log_errors __attribute__((weak_import));
extern const char *volatile boot_log_open_refusal __attribute__((weak_import));
extern uint8_t *volatile boot_log_prev __attribute__((weak_import));
extern volatile uint32_t boot_log_prev_bytes __attribute__((weak_import));
extern char boot_progress_panic_text[2048] __attribute__((weak_import));
extern void native_ufs_stats_text(char *out, size_t size) __attribute__((weak_import));
extern int native_ufs_telemetry_text(char *out, size_t size) __attribute__((weak_import));
extern int nuwa_boot_timing_dump(char *out, size_t size) __attribute__((weak_import));
extern int nuwa_pid1_trace_dump(char *out, size_t size) __attribute__((weak_import));
extern int kernel_sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen);
extern int userland_sysctl(boolean_t string_is_canonical, char *namestring, size_t namestringlen,
                           int *name, u_int namelen, struct sysctl_req *req, size_t *retval);
extern uint32_t tcp_log_enable_flags;
extern uint32_t udp_log_enable_flags;
struct nuwa_ufs_bench_result_dbg {
	int status;
	uint32_t seq_qd1_mbs;
	uint32_t seq_qd16_mbs;
	uint32_t rand4k_qd1_iops;
	uint32_t rand4k_qd1_avg_us;
	uint32_t rand4k_qd1_p99_us;
	uint32_t rand4k_qd16_iops;
	uint32_t rand4k_qd16_avg_us;
	uint32_t errors;
};
extern int native_ufs_bench_run(struct nuwa_ufs_bench_result_dbg *out) __attribute__((weak_import));
extern unsigned native_legacy_clients_dump(char *out, unsigned cap) __attribute__((weak_import));
struct NativeAdrenoOpenRecord { char name[20]; uint32_t type, macf, res, attach, foreign; };
struct NativeAdrenoClientRecord { char name[20]; uint32_t opens, refused, closes, slot, peak_mib, last_refusal; };
struct NativeAdrenoClientText { char name[20]; char text[64]; };
struct NativeAdrenoAskerRecord { char name[20]; uint32_t reads; };
extern struct NativeAdrenoOpenRecord native_adreno_open_log[8];
extern volatile uint32_t native_adreno_open_log_count;
extern struct NativeAdrenoClientRecord native_adreno_client_log[8];
extern struct NativeAdrenoClientText native_adreno_client_text[8];
extern volatile uint32_t native_adreno_mount_fail[4];
extern volatile uint32_t native_adreno_client_stats[5][6];
extern volatile uint32_t native_adreno_client_bytes[5][2];
extern volatile uint32_t native_adreno_method_stats[20][4];
extern volatile uint32_t native_adreno_map_fail[7][2];
extern volatile uint32_t native_adreno_view_diag[6];
extern struct NativeAdrenoAskerRecord native_adreno_metal_askers[12];
extern void nuwa_aes_probe_row(char *buf, size_t cap);
extern int nuwa_adsp_xm_scan(char *buf, size_t cap);
extern void nuwa_spmi_lock(void);
extern void nuwa_spmi_unlock(void);
extern void nuwa_iokit_busy_row(char *buf, size_t cap);
extern bool native_aks_state_enabled(void) __attribute__((weak_import));
extern uint32_t native_aks_keybag_diag_state(int32_t *errOut) __attribute__((weak_import));
extern volatile int32_t nuwa_aes_init_rc;
extern volatile uint32_t native_aes_kat_status;
extern volatile uint32_t native_aes_registered;
extern volatile uint32_t native_aes_completed;
extern volatile uint32_t native_data_persist_state;
extern volatile uint32_t native_data_persist_header;
extern volatile uint32_t native_data_persist_gpt;
extern volatile uint32_t native_data_persist_gpt_after;
extern volatile uint64_t native_data_persist_pages;
extern volatile uint64_t native_data_persist_loaded;
extern volatile uint64_t native_data_persist_writes;
extern volatile uint64_t native_data_persist_errors;
extern volatile uint64_t native_data_persist_first_lba;
extern volatile uint64_t native_data_persist_present;
extern volatile uint32_t native_data_tier_gib;
extern volatile uint32_t native_data_bitmap_us;
extern volatile int32_t nuwa_ram_block_reject;
extern const char *volatile nuwa_data_persist_open_why;
extern void bsd_log_lock_safe(void);
extern void bsd_log_unlock(void);
extern vnode_t rootvnode;

char nuwa_usb_debug_row[96] = "";
}

extern "C" void nuwa_baseband_status_row(char *buf, size_t cap) __attribute__((weak_import));
extern "C" void nuwa_acm_status_row(char *buf, size_t cap) __attribute__((weak_import));
extern "C" void nuwa_aks_err_row(char *buf, size_t cap) __attribute__((weak_import));
extern "C" void native_aks_keybag_force_reset(void) __attribute__((weak_import));
#include "../nuwa-ufs/NuwaUfsVfsWriteBench.h"
namespace {

/* Physical bases on SM8550 (nuwa). */
constexpr uint64_t kGccUsbBase   = 0x00139000ULL;
constexpr uint64_t kDwc3Base     = 0x0a600000ULL;
constexpr size_t   kDwc3Size     = 0xe000u;
constexpr uint64_t kQscratchBase = 0x0a6f8000ULL;
constexpr size_t   kQscratchSize = 0x1000u;
constexpr uint32_t kQscratchHsPhyCtrl = 0x810u; /* 0x0a6f8810: UTMI_OTG_VBUS_VALID=bit20, SW_SESSVLD_SEL=bit28 */
constexpr uint64_t kAppsSmmuBase = 0x15000000ULL;
constexpr size_t   kAppsSmmuSize = 0xd0000u;
constexpr uint16_t kUsbSmmuSid   = 0x0040u;

constexpr uint64_t kSpmiCoreBase  = 0x0c400000ULL;
constexpr uint64_t kSpmiCnfgBase  = 0x0c42d000ULL;
constexpr uint64_t kSpmiObsBase   = 0x0c440000ULL;
constexpr uint64_t kSpmiChnlsBase = 0x0c500000ULL;

/* DWC3 register offsets (verified against uefi-nuwa Dwc3.h). */
constexpr uint32_t kGctl        = 0xc110u;
constexpr uint32_t kGsnpsid     = 0xc120u;
constexpr uint32_t kGusb2PhyCfg = 0xc200u;
constexpr uint32_t kGevntAdrLo  = 0xc400u;
constexpr uint32_t kGevntAdrHi  = 0xc404u;
constexpr uint32_t kGevntSiz    = 0xc408u;
constexpr uint32_t kGevntCount  = 0xc40cu;
constexpr uint32_t kDcfg        = 0xc700u;
constexpr uint32_t kDctl        = 0xc704u;
constexpr uint32_t kDevten      = 0xc708u;
constexpr uint32_t kDsts        = 0xc70cu;
constexpr uint32_t kDalepena    = 0xc720u;

static inline uint32_t depBase(unsigned pep) { return 0xc800u + pep * 0x10u; }
constexpr uint32_t kDepCmdPar2 = 0x00u;
constexpr uint32_t kDepCmdPar1 = 0x04u;
constexpr uint32_t kDepCmdPar0 = 0x08u;
constexpr uint32_t kDepCmd     = 0x0cu;

/* DEPCMD opcodes. */
constexpr uint32_t kCmdSetEpCfg       = 1u;
constexpr uint32_t kCmdSetXferCfg     = 2u;
constexpr uint32_t kCmdSetStall       = 4u;
constexpr uint32_t kCmdStartTransfer  = 6u;
constexpr uint32_t kCmdEndTransfer    = 8u;
constexpr uint32_t kCmdStartNewCfg    = 9u;
constexpr uint32_t kCmdAct            = (1u << 10);

/* TRB control fields. */
constexpr uint32_t kTrbHwo            = (1u << 0);
constexpr uint32_t kTrbLst            = (1u << 1);
constexpr uint32_t kTrbIoc            = (1u << 11);
constexpr uint32_t kTrbCtlNormal      = (1u << 4);
constexpr uint32_t kTrbCtlSetup       = (2u << 4);
constexpr uint32_t kTrbCtlStatus2     = (3u << 4);
constexpr uint32_t kTrbCtlStatus3     = (4u << 4);
constexpr uint32_t kTrbCtlCtrlData    = (5u << 4);

struct Dwc3Trb {
	uint32_t bpl;
	uint32_t bph;
	uint32_t size;
	uint32_t ctrl;
};

struct UsbSetupPkt {
	uint8_t  bmRequestType;
	uint8_t  bRequest;
	uint16_t wValue;
	uint16_t wIndex;
	uint16_t wLength;
} __attribute__((packed));

/* DMA layout inside one contiguous 64 KiB buffer. */
constexpr size_t kDmaBufBytes   = 65536u;
constexpr size_t kEvtRingOff    = 0x0000u;
constexpr size_t kEvtRingBytes  = 4096u;
constexpr size_t kSetupBufOff   = 0x1000u;
constexpr size_t kEp0DataOff    = 0x1100u;
constexpr size_t kEp0OutTrbOff  = 0x1800u;
constexpr size_t kEp0InTrbOff   = 0x1840u;
constexpr size_t kBulkInTrbOff  = 0x1880u;
constexpr size_t kBulkOutTrbOff = 0x18c0u;
constexpr size_t kBulkInBufOff  = 0x2000u;
constexpr size_t kBulkInMax     = 4096u;
constexpr size_t kBulkOutBufOff = 0x4000u;
constexpr size_t kBulkOutMax    = 512u;

/* USB Descriptors: CDC-ACM (VID 0x1209, PID 0x316D). */
static const uint8_t kDevDesc[18] = {
	18, 0x01, 0x00, 0x02,       /* bLength, DEVICE, USB 2.00 */
	0x02, 0x00, 0x00, 64,       /* Class=CDC, Sub=0, Proto=0, MaxPkt0=64 */
	0x09, 0x12, 0x6d, 0x31,     /* VID=0x1209, PID=0x316D */
	0x00, 0x01,                 /* bcdDevice 1.00 */
	1, 2, 3, 1                  /* iMfg, iProd, iSerial, bNumConfigurations */
};

static const uint8_t kDevQualDesc[10] = {
	10, 0x06, 0x00, 0x02, 0x02, 0x00, 0x00, 64, 1, 0
};

static const uint8_t kCfgDesc[67] = {
	/* Configuration Descriptor (9): bMaxPower=250 (500 mA USB 2.0 full-power -> unlocks BC1.2 CDP) */
	9, 0x02, 67, 0, 2, 1, 0, 0xc0, 250,
	/* Interface 0: CDC Control (9) */
	9, 0x04, 0, 0, 1, 0x02, 0x02, 0x00, 0,
	/* CDC Header Functional (5) */
	5, 0x24, 0x00, 0x10, 0x01,
	/* CDC Call Management Functional (5) */
	5, 0x24, 0x01, 0x00, 1,
	/* CDC ACM Functional (4) */
	4, 0x24, 0x02, 0x02,
	/* CDC Union Functional (5) */
	5, 0x24, 0x06, 0, 1,
	/* Endpoint 0x82: Interrupt IN (7) */
	7, 0x05, 0x82, 0x03, 16, 0, 10,
	/* Interface 1: CDC Data (9) */
	9, 0x04, 1, 0, 2, 0x0a, 0x00, 0x00, 0,
	/* Endpoint 0x81: Bulk IN, 512 B (7) */
	7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
	/* Endpoint 0x01: Bulk OUT, 512 B (7) */
	7, 0x05, 0x01, 0x02, 0x00, 0x02, 0,
};

/* Lockless 64 KiB TX log ring buffer. */
constexpr uint32_t kLogRingSize = 65536u;
constexpr uint32_t kLogRingMask = kLogRingSize - 1u;
static char gLogRing[kLogRingSize];
static volatile uint32_t gLogWr = 0;
static volatile uint32_t gLogRd = 0;

/* Driver state. */
static IODeviceMemory *gDwc3Mem = nullptr;
static IOMemoryMap *gDwc3Map = nullptr;
static volatile uint8_t *gDwc3 = nullptr;
static IOBufferMemoryDescriptor *gDmaDesc = nullptr;
static uint8_t *gDmaVa = nullptr;
static uint64_t gDmaPa = 0;

enum Ep0State : uint8_t {
	kEp0Setup = 0,
	kEp0DataIn,
	kEp0DataOut,
	kEp0WaitStatus2In,
	kEp0WaitStatus3In,
	kEp0WaitStatus3Out,
	kEp0StatusIn,
	kEp0StatusOut,
};

static uint32_t gEvtOff = 0;
static uint8_t  gConfigVal = 0;
static uint8_t  gLineCoding[7] = {0x00, 0xc2, 0x01, 0x00, 0x00, 0x00, 0x08}; /* 115200 8N1 */
static bool     gDtr = false;
static bool     gEp0Configured = false;
static bool     gEp0OutArmed = false;
static Ep0State gEp0State = kEp0Setup;
static bool     gEp0DataOut = false;
static uint8_t  gEp0PendingReq = 0;
static bool     gBulkInBusy = false;
static bool     gBulkOutArmed = false;
static uint32_t gBulkInRsc = 0;
static uint32_t gBulkOutRsc = 0;
static uint32_t gEp0OutRsc = 0;
static uint32_t gEp0InRsc = 0;
static volatile uint32_t gTxBytes = 0;
static volatile uint32_t gRxBytes = 0;
static volatile uint32_t gEvtTotal = 0;
static volatile uint32_t gBusResets = 0;
static bool gUsbSuspended = false;
static struct nuwa_dwc3_recovery_state gDwc3Rec = {};
static struct nuwa_dwc3_irq_state gDwc3Irq = {};
static volatile uint32_t gUsbWakeSeq = 0u;
static bool gDwc3IrqEnabled = false;
constexpr uint32_t kDwc3SpiIntid = 32u + 0x85u; /* SM8550 DWC3 primary GIC SPI 0x85 (INTID 165) */

static inline void usbDebugWake(void) {
	__atomic_fetch_add(&gUsbWakeSeq, 1u, __ATOMIC_RELEASE);
	thread_wakeup((event_t)&gUsbWakeSeq);
}

static inline uint32_t rd32(volatile uint8_t *base, uint32_t off);
static inline void wr32(volatile uint8_t *base, uint32_t off, uint32_t val);

static void dwc3EventIrq(void *) {
	if (!gDwc3) return;
	/* Mask Event Buffer 0 interrupt while worker thread drains ring. */
	wr32(gDwc3, kGevntSiz, kEvtRingBytes | (1u << 31));
	const bool hasEvents = (rd32(gDwc3, kGevntCount) & 0xfffcu) != 0u;
	uint64_t nowNs = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
	if (nuwa_dwc3_irq_on_fire(&gDwc3Irq, hasEvents, nowNs)) {
		usbDebugWake();
	} else if (nuwa_dwc3_irq_should_rearm(&gDwc3Irq)) {
		wr32(gDwc3, kGevntSiz, kEvtRingBytes);
	}
}
static volatile uint32_t gDispFpsX10 = 0;
static volatile uint32_t gDirFpsX10 = 0;
static volatile uint32_t gPeakFpsX10 = 0;
static volatile uint32_t gPeakDirFpsX10 = 0;
static volatile uint32_t gAvgFpsX10 = 0;
static volatile uint32_t gLow1FpsX10 = 0;
static volatile uint32_t gFpsResetSeq = 0;
static IOMemoryMap *gMdpMap = nullptr;
static volatile uint32_t *gMdpVa = nullptr;
static IOMemoryMap *gTsensMap[3] = { nullptr, nullptr, nullptr };
static volatile uint32_t *gTsensVa[3] = { nullptr, nullptr, nullptr };
static volatile uint32_t gRebootAction = 0; /* 1=normal, 2=fastboot */
static bool     gStarted = false;
static char     gCmdLine[600] = "";
static size_t   gCmdLen = 0;

static inline uint32_t rd32(volatile uint8_t *base, uint32_t off) {
	uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + off);
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

static inline void wr32(volatile uint8_t *base, uint32_t off, uint32_t v) {
	__asm__ volatile("dmb st" ::: "memory");
	*reinterpret_cast<volatile uint32_t *>(base + off) = v;
	__asm__ volatile("dsb sy" ::: "memory");
}

static inline void dmaClean(const void *addr, size_t len) {
	uintptr_t p = reinterpret_cast<uintptr_t>(addr) & ~63ULL;
	uintptr_t end = (reinterpret_cast<uintptr_t>(addr) + len + 63ULL) & ~63ULL;
	for (; p < end; p += 64u) {
		__asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

static inline void dmaInv(void *addr, size_t len) {
	uintptr_t p = reinterpret_cast<uintptr_t>(addr) & ~63ULL;
	uintptr_t end = (reinterpret_cast<uintptr_t>(addr) + len + 63ULL) & ~63ULL;
	for (; p < end; p += 64u) {
		__asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

static volatile uint32_t gBinTxActive = 0;
static volatile uint32_t gLogPushLock = 0;

/* Write payload byte BEFORE release-publishing gLogWr so readers never observe
 * an uninitialized slot (#63 P1-6). */
static void logRingPush(const char *s, size_t n) {
	if (__atomic_load_n(&gBinTxActive, __ATOMIC_ACQUIRE) != 0u) {
		return;
	}
	while (__atomic_exchange_n(&gLogPushLock, 1u, __ATOMIC_ACQUIRE) != 0u) {
		/* Brief spin: critical section writes <= n bytes with no blocking. */
	}
	uint32_t w = __atomic_load_n(&gLogWr, __ATOMIC_RELAXED);
	const uint32_t r = __atomic_load_n(&gLogRd, __ATOMIC_ACQUIRE);
	for (size_t i = 0; i < n; ++i) {
		if ((w - r) >= kLogRingSize - 1u) {
			/* Drop newest when full so only logRingPop writes gLogRd. */
			break;
		}
		gLogRing[w & kLogRingMask] = s[i];
		++w;
	}
	__atomic_store_n(&gLogWr, w, __ATOMIC_RELEASE);
	__atomic_store_n(&gLogPushLock, 0u, __ATOMIC_RELEASE);
	if (gDwc3IrqEnabled && gConfigVal && gDtr) {
		usbDebugWake();
	}
}

static size_t logRingPop(char *dst, size_t maxBytes) {
	uint32_t r = __atomic_load_n(&gLogRd, __ATOMIC_RELAXED);
	const uint32_t w = __atomic_load_n(&gLogWr, __ATOMIC_ACQUIRE);
	size_t n = 0;
	while (n < maxBytes && r != w) {
		dst[n++] = gLogRing[r & kLogRingMask];
		++r;
	}
	if (n) {
		__atomic_store_n(&gLogRd, r, __ATOMIC_RELEASE);
	}
	return n;
}

static bool depCmd(unsigned pep, uint32_t cmd, uint32_t p0, uint32_t p1, uint32_t p2, uint32_t *outCmd = nullptr) {
	const uint32_t base = depBase(pep);
	wr32(gDwc3, base + kDepCmdPar2, p2);
	wr32(gDwc3, base + kDepCmdPar1, p1);
	wr32(gDwc3, base + kDepCmdPar0, p0);
	wr32(gDwc3, base + kDepCmd, cmd | kCmdAct);
	for (unsigned i = 0; i < 2000u; ++i) {
		const uint32_t v = rd32(gDwc3, base + kDepCmd);
		if ((v & kCmdAct) == 0u) {
			if (outCmd) *outCmd = v;
			return ((v >> 12) & 0xfu) == 0u;
		}
		IODelay(5);
	}
	return false;
}

static void stopEp0() {
	if (gEp0OutRsc) {
		(void)depCmd(0u, kCmdEndTransfer | (1u << 11) | (gEp0OutRsc << 16), 0u, 0u, 0u);
		gEp0OutRsc = 0u;
	}
	if (gEp0InRsc) {
		(void)depCmd(1u, kCmdEndTransfer | (1u << 11) | (gEp0InRsc << 16), 0u, 0u, 0u);
		gEp0InRsc = 0u;
	}
	gEp0OutArmed = false;
	gEp0State = kEp0Setup;
}

static void queueEp0Setup() {
	if (gEp0OutArmed) return;
	Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kEp0OutTrbOff);
	const uint64_t bufPa = gDmaPa + kSetupBufOff;
	const uint64_t trbPa = gDmaPa + kEp0OutTrbOff;
	trb->bpl  = static_cast<uint32_t>(bufPa & 0xffffffffu);
	trb->bph  = static_cast<uint32_t>(bufPa >> 32);
	trb->size = 8u;
	trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | kTrbCtlSetup;
	dmaClean(trb, sizeof(*trb));
	dmaInv(gDmaVa + kSetupBufOff, 64u);
	gEp0State = kEp0Setup;
	uint32_t out = 0u;
	if (depCmd(0u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
	           static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
		gEp0OutRsc = (out >> 16) & 0x7fu;
		gEp0OutArmed = true;
	}
}

static void queueEp0Data(bool dirIn, size_t len) {
	const size_t trbOff = dirIn ? kEp0InTrbOff : kEp0OutTrbOff;
	Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + trbOff);
	const uint64_t bufPa = gDmaPa + kEp0DataOff;
	const uint64_t trbPa = gDmaPa + trbOff;
	/* DWC3 requires EP0 OUT DATA TRB length to be a non-zero multiple of MaxPacketSize0 (64 B). */
	const size_t trbLen = dirIn ? len : (((len + 63u) & ~63u) ? ((len + 63u) & ~63u) : 64u);
	if (dirIn) {
		dmaClean(gDmaVa + kEp0DataOff, len);
	} else {
		dmaInv(gDmaVa + kEp0DataOff, trbLen);
	}
	trb->bpl  = static_cast<uint32_t>(bufPa & 0xffffffffu);
	trb->bph  = static_cast<uint32_t>(bufPa >> 32);
	trb->size = static_cast<uint32_t>(trbLen);
	trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | kTrbCtlCtrlData;
	dmaClean(trb, sizeof(*trb));
	gEp0State = dirIn ? kEp0DataIn : kEp0DataOut;
	uint32_t out = 0u;
	if (depCmd(dirIn ? 1u : 0u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
	           static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
		if (dirIn) gEp0InRsc = (out >> 16) & 0x7fu;
		else       gEp0OutRsc = (out >> 16) & 0x7fu;
	}
}

static void queueEp0Status(bool dirIn, bool threeStage) {
	const size_t trbOff = dirIn ? kEp0InTrbOff : kEp0OutTrbOff;
	Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + trbOff);
	const uint64_t trbPa = gDmaPa + trbOff;
	trb->bpl  = 0u;
	trb->bph  = 0u;
	trb->size = 0u;
	trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | (threeStage ? kTrbCtlStatus3 : kTrbCtlStatus2);
	dmaClean(trb, sizeof(*trb));
	gEp0State = dirIn ? kEp0StatusIn : kEp0StatusOut;
	uint32_t out = 0u;
	if (depCmd(dirIn ? 1u : 0u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
	           static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
		if (dirIn) gEp0InRsc = (out >> 16) & 0x7fu;
		else       gEp0OutRsc = (out >> 16) & 0x7fu;
	}
}

static void expectEp0Status(bool dirIn, bool threeStage) {
	if (!threeStage) {
		gEp0State = kEp0WaitStatus2In;
	} else {
		gEp0State = dirIn ? kEp0WaitStatus3In : kEp0WaitStatus3Out;
	}
}

static void stallEp0() {
	(void)depCmd(0u, kCmdSetStall, 0u, 0u, 0u);
	gEp0OutArmed = false;
	queueEp0Setup();
}

static void armBulkOut() {
	if (!gConfigVal || gBulkOutArmed) return;
	Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kBulkOutTrbOff);
	const uint64_t bufPa = gDmaPa + kBulkOutBufOff;
	const uint64_t trbPa = gDmaPa + kBulkOutTrbOff;
	dmaInv(gDmaVa + kBulkOutBufOff, kBulkOutMax);
	trb->bpl  = static_cast<uint32_t>(bufPa & 0xffffffffu);
	trb->bph  = static_cast<uint32_t>(bufPa >> 32);
	trb->size = kBulkOutMax;
	trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | kTrbCtlNormal;
	dmaClean(trb, sizeof(*trb));
	uint32_t out = 0;
	if (depCmd(2u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
	           static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
		gBulkOutRsc = (out >> 16) & 0x7fu;
		gBulkOutArmed = true;
	}
}

static void kickBulkIn() {
	if (!gConfigVal || gBulkInBusy) return;
	const size_t n = logRingPop(reinterpret_cast<char *>(gDmaVa + kBulkInBufOff), kBulkInMax);
	if (n == 0u) return;
	dmaClean(gDmaVa + kBulkInBufOff, n);
	Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kBulkInTrbOff);
	const uint64_t bufPa = gDmaPa + kBulkInBufOff;
	const uint64_t trbPa = gDmaPa + kBulkInTrbOff;
	trb->bpl  = static_cast<uint32_t>(bufPa & 0xffffffffu);
	trb->bph  = static_cast<uint32_t>(bufPa >> 32);
	trb->size = static_cast<uint32_t>(n);
	trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | kTrbCtlNormal;
	dmaClean(trb, sizeof(*trb));
	uint32_t out = 0;
	if (depCmd(3u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
	           static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
		gBulkInRsc = (out >> 16) & 0x7fu;
		gBulkInBusy = true;
		gTxBytes = gTxBytes + static_cast<uint32_t>(n);
	}
}

static void processEvents();

static bool usbStreamDrain() {
	for (unsigned i = 0; i < 4000u; ++i) {
		processEvents();
		if (gConfigVal) kickBulkIn();
		if (!gBulkInBusy && __atomic_load_n(&gLogWr, __ATOMIC_ACQUIRE) == __atomic_load_n(&gLogRd, __ATOMIC_ACQUIRE)) {
			return true;
		}
		IODelay(50);
	}
	return !gBulkInBusy;
}

static bool usbStreamRaw(const void *data, size_t len) {
	const uint8_t *p = static_cast<const uint8_t *>(data);
	size_t sent = 0;
	while (sent < len) {
		if (!gConfigVal) return false;
		size_t chunk = len - sent;
		if (chunk > kBulkInMax) chunk = kBulkInMax;
		memcpy(gDmaVa + kBulkInBufOff, p + sent, chunk);
		dmaClean(gDmaVa + kBulkInBufOff, chunk);
		Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kBulkInTrbOff);
		const uint64_t bufPa = gDmaPa + kBulkInBufOff;
		const uint64_t trbPa = gDmaPa + kBulkInTrbOff;
		trb->bpl  = static_cast<uint32_t>(bufPa & 0xffffffffu);
		trb->bph  = static_cast<uint32_t>(bufPa >> 32);
		trb->size = static_cast<uint32_t>(chunk);
		trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | kTrbCtlNormal;
		dmaClean(trb, sizeof(*trb));
		uint32_t out = 0;
		if (!depCmd(3u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
		            static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
			return false;
		}
		gBulkInRsc = (out >> 16) & 0x7fu;
		gBulkInBusy = true;
		gTxBytes = gTxBytes + static_cast<uint32_t>(chunk);
		for (unsigned w = 0; w < 20000u && gBulkInBusy && gConfigVal; ++w) {
			processEvents();
			IODelay(25);
		}
		if (gBulkInBusy || !gConfigVal) return false;
		sent += chunk;
	}
	return true;
}

/* ---- Non-blocking synthetic HID injector (tap / swipe / key) ---- */
struct InjectState {
	uint8_t  mode; /* 0=idle, 1=touch(tap/swipe), 2=key */
	uint8_t  keyMask;
	int32_t  x1, y1, x2, y2;
	uint64_t startNs;
	uint64_t durNs;
	uint64_t lastStepNs;
	uint16_t lastHx, lastHy;
};
static InjectState gInject = {};

static void tickInject() {
	if (gInject.mode == 0u) return;
	uint64_t nowNs = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
	const uint64_t elapsed = (nowNs >= gInject.startNs) ? (nowNs - gInject.startNs) : 0ULL;
	if (gInject.mode == 1u) {
		if (elapsed >= gInject.durNs) {
			uint16_t hx = 0, hy = 0;
			nuwa_hid_clamp_scale(gInject.x2, gInject.y2, &hx, &hy);
			if (1) {
				(void)nuwa_hid_send_1finger(false, hx, hy, 1u, 0u);
			}
			gInject.mode = 0u;
			return;
		}
		if (nowNs >= gInject.lastStepNs + 8000000ULL) { /* ~120Hz interpolation */
			gInject.lastStepNs = nowNs;
			const int64_t dx = static_cast<int64_t>(gInject.x2 - gInject.x1);
			const int64_t dy = static_cast<int64_t>(gInject.y2 - gInject.y1);
			const int32_t cx = gInject.x1 + static_cast<int32_t>((dx * static_cast<int64_t>(elapsed)) / static_cast<int64_t>(gInject.durNs));
			const int32_t cy = gInject.y1 + static_cast<int32_t>((dy * static_cast<int64_t>(elapsed)) / static_cast<int64_t>(gInject.durNs));
			uint16_t hx = 0, hy = 0;
			nuwa_hid_clamp_scale(cx, cy, &hx, &hy);
			if (hx != gInject.lastHx || hy != gInject.lastHy) {
				gInject.lastHx = hx;
				gInject.lastHy = hy;
				if (1) {
					(void)nuwa_hid_send_1finger(true, hx, hy, 1u, 1u);
				}
			}
		}
	} else if (gInject.mode == 2u) {
		if (elapsed >= gInject.durNs) {
			if (1) {
				(void)nuwa_hid_send_buttons(0u);
			}
			gInject.mode = 0u;
		}
	}
}

/* ---- Deferred streaming commands (run outside processEvents()) ---- */
enum PendingOp : uint8_t {
	kPendNone = 0,
	kPendSnapPreview,
	kPendSnapFull,
	kPendLs,
	kPendCat,
	kPendKlog,
	kPendCrash,
	kPendTraceDump,
	kPendProcs,
	kPendStall,
	kPendUfsBench,
	kPendUfsWbench,
	kPendSysctlU32,
	kPendNetlogSysctlTest,
};
static char gPendStallTarget[48];
static volatile uint32_t gUfsBenchRunning = 0u;

static void ufsBenchThreadMain(void *, wait_result_t) {
	struct nuwa_ufs_bench_result_dbg res = {};
	int rc = (&native_ufs_bench_run != nullptr) ? native_ufs_bench_run(&res) : -95;
	char row[256];
	snprintf(row, sizeof(row),
	         "UFS_BENCH rc=%d st=%d seq1=%uMB/s seq16=%uMB/s "
	         "r4k1=%uIOPS(avg=%uus,p99=%uus) r4k16=%uIOPS(avg=%uus) err=%u\r\n",
	         rc, res.status, res.seq_qd1_mbs, res.seq_qd16_mbs,
	         res.rand4k_qd1_iops, res.rand4k_qd1_avg_us, res.rand4k_qd1_p99_us,
	         res.rand4k_qd16_iops, res.rand4k_qd16_avg_us, res.errors);
	logRingPush(row, strlen(row));
	__atomic_store_n(&gUfsBenchRunning, 0u, __ATOMIC_RELEASE);
	thread_terminate(current_thread());
}

static void ufsWbenchThreadMain(void *, wait_result_t) {
	struct nuwa_ufs_wbench_result res = {};
	const int rc = nuwa_ufs_wbench::run(&res);
	char row[256];
	snprintf(row, sizeof(row),
	         "UFS_WBENCH rc=%d sync_seq=%uMB/s async_seq=%uMB/s "
	         "sync_w4k16=%uIOPS async_w4k1=%uIOPS async_w4k16=%uIOPS "
	         "verr=%u aqw_dt=%llu\r\n",
	         rc, res.sync_seq128k_mbs, res.async_seq128k_mbs,
	         res.sync_w4k_qd16_iops, res.async_w4k_qd1_iops, res.async_w4k_qd16_iops,
	         res.verify_errors, static_cast<unsigned long long>(res.aq_w_delta));
	logRingPush(row, strlen(row));
	__atomic_store_n(&gUfsBenchRunning, 0u, __ATOMIC_RELEASE);
	thread_terminate(current_thread());
}
static volatile uint8_t gPendOp = kPendNone;
static char     gPendPath[256] = {};
static uint64_t gPendOff = 0;
static uint32_t gPendLen = 0;

static volatile uint32_t gSysctlKernBusy = 0u;
static void *gSysctlKernOldp = nullptr;
static const void *gSysctlKernNewp = nullptr;

/* Note: userland_sysctl() copies *req by value into a local struct sysctl_req req2,
 * so kernel buffer pointers must NOT be appended past struct sysctl_req. */
static int nuwaSysctlOldKernel(struct sysctl_req *r, const void *p, size_t l) {
	void *dst = gSysctlKernOldp;
	size_t copyLen = 0u;
	if (dst != nullptr) {
		copyLen = l;
		if (copyLen > r->oldlen - r->oldidx) {
			copyLen = r->oldlen - r->oldidx;
		}
		if (copyLen > 0u) {
			memcpy(static_cast<char *>(dst) + r->oldidx, p, copyLen);
		}
	}
	r->oldidx += l;
	if (dst != nullptr && copyLen != l) {
		return 12; /* ENOMEM */
	}
	return 0;
}

static int nuwaSysctlNewKernel(struct sysctl_req *r, void *p, size_t l) {
	const void *src = gSysctlKernNewp;
	if (src == nullptr) {
		return 0;
	}
	if (r->newlen - r->newidx < l) {
		return 22; /* EINVAL */
	}
	memcpy(p, static_cast<const char *>(src) + r->newidx, l);
	r->newidx += l;
	return 0;
}

static int nuwaKernSysctlU32(const char *oid, uint32_t *oldVal, const uint32_t *newVal) {
	if (!oid || !oid[0]) {
		return 22; /* EINVAL */
	}
	size_t oldLen = oldVal ? sizeof(uint32_t) : 0u;
	int rc = kernel_sysctlbyname(oid,
	                             oldVal,
	                             oldVal ? &oldLen : nullptr,
	                             const_cast<uint32_t *>(newVal),
	                             newVal ? sizeof(uint32_t) : 0u);
	if (rc == 0) {
		return (oldVal && oldLen != sizeof(uint32_t)) ? 34 /* ERANGE */ : 0;
	}
	/* Non-CTLFLAG_KERN OIDs (e.g. net.inet.{tcp,udp}.log.enable) return EPERM(1) from
	 * kernel_sysctlbyname; execute through userland_sysctl with serialized kernel-buffer slots. */
	if (rc != 1) {
		return rc;
	}
	char namebuf[NUWA_SYSCTL_OID_MAX] = {};
	const size_t nlen = strlcpy(namebuf, oid, sizeof(namebuf));
	if (nlen == 0u || nlen >= sizeof(namebuf)) {
		return 63; /* ENAMETOOLONG */
	}

	while (__atomic_exchange_n(&gSysctlKernBusy, 1u, __ATOMIC_ACQUIRE) != 0u) {
		IOSleep(1);
	}
	gSysctlKernOldp = oldVal;
	gSysctlKernNewp = newVal;

	struct sysctl_req req = {};
	req.p = nullptr;
	req.lock = 1;
	req.oldptr = oldVal ? static_cast<user_addr_t>(1ULL) : USER_ADDR_NULL;
	req.oldlen = oldVal ? sizeof(uint32_t) : 0u;
	req.oldfunc = nuwaSysctlOldKernel;
	req.newptr = newVal ? static_cast<user_addr_t>(1ULL) : USER_ADDR_NULL;
	req.newlen = newVal ? sizeof(uint32_t) : 0u;
	req.newfunc = nuwaSysctlNewKernel;

	int mib[CTL_MAXNAME] = {};
	size_t outLen = 0u;
	rc = userland_sysctl(TRUE, namebuf, nlen + 1u, mib, CTL_MAXNAME, &req, &outLen);

	gSysctlKernOldp = nullptr;
	gSysctlKernNewp = nullptr;
	__atomic_store_n(&gSysctlKernBusy, 0u, __ATOMIC_RELEASE);

	if (rc == 0 && oldVal && outLen != sizeof(uint32_t)) {
		return 34; /* ERANGE */
	}
	return rc;
}

static int nuwaNetlogSysctlIoCb(void *,
                                const char *oid,
                                uint32_t *oldVal,
                                const uint32_t *newVal,
                                uint32_t *outBackingSym) {
	const int rc = nuwaKernSysctlU32(oid, oldVal, newVal);
	if (outBackingSym) {
		if (strcmp(oid, NUWA_OID_TCP_LOG_ENABLE) == 0) {
			*outBackingSym = __atomic_load_n(&tcp_log_enable_flags, __ATOMIC_RELAXED);
		} else if (strcmp(oid, NUWA_OID_UDP_LOG_ENABLE) == 0) {
			*outBackingSym = __atomic_load_n(&udp_log_enable_flags, __ATOMIC_RELAXED);
		} else {
			*outBackingSym = 0xFFFFFFFFu;
		}
	}
	return rc;
}

static void execSysctlU32(const char *args) {
	char oid[NUWA_SYSCTL_OID_MAX] = {};
	bool hasWrite = false;
	uint32_t writeVal = 0u;
	char row[256];
	if (!nuwa_sysctl_u32_parse_cmd(args, oid, sizeof(oid), &hasWrite, &writeVal)) {
		const char *e = "ERR usage: sysctl-u32 <oid> [u32_val]\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	if (hasWrite ? !nuwa_sysctl_u32_write_allowed(oid) : !nuwa_sysctl_u32_read_allowed(oid)) {
		snprintf(row, sizeof(row), "SYSCTL_U32 ERR perm oid=%s mode=%s\r\n",
		         oid, hasWrite ? "rw" : "ro");
		logRingPush(row, strlen(row));
		return;
	}
	uint32_t oldVal = 0u;
	const int rc = nuwaKernSysctlU32(oid, &oldVal, hasWrite ? &writeVal : nullptr);
	if (rc != 0) {
		snprintf(row, sizeof(row), "SYSCTL_U32 ERR rc=%d oid=%s\r\n", rc, oid);
		logRingPush(row, strlen(row));
		return;
	}
	if (hasWrite) {
		uint32_t rbVal = 0u;
		const int rbRc = nuwaKernSysctlU32(oid, &rbVal, nullptr);
		snprintf(row, sizeof(row), "SYSCTL_U32 OK %s old=%u new=%u readback=%u(rc=%d)\r\n",
		         oid, oldVal, writeVal, rbVal, rbRc);
	} else {
		snprintf(row, sizeof(row), "SYSCTL_U32 OK %s val=%u\r\n", oid, oldVal);
	}
	logRingPush(row, strlen(row));
}

static void execNetlogSysctlTest() {
	struct nuwa_netlog_sysctl_report rep = {};
	(void)nuwa_netlog_sysctl_closed_loop(nuwaNetlogSysctlIoCb, nullptr, &rep);
	/* Hard safety net: never leave either flag non-zero after test completion. */
	if (__atomic_load_n(&tcp_log_enable_flags, __ATOMIC_RELAXED) != 0u) {
		__atomic_store_n(&tcp_log_enable_flags, 0u, __ATOMIC_RELEASE);
	}
	if (__atomic_load_n(&udp_log_enable_flags, __ATOMIC_RELAXED) != 0u) {
		__atomic_store_n(&udp_log_enable_flags, 0u, __ATOMIC_RELEASE);
	}
	char row[320];
	const int n = nuwa_netlog_sysctl_format(&rep, row, sizeof(row));
	if (n > 0) {
		logRingPush(row, static_cast<size_t>(n));
	}
}

static void execSnap(bool full) {
	if (1) {
		native_legacy_direct_snapshot_sync();
	}
	PE_Video video = {};
	if (PE_current_console(&video) != 0 || video.v_baseAddr == 0 ||
	    video.v_width == 0 || video.v_height == 0 || video.v_rowBytes < video.v_width * 4u) {
		const char *e = "ERR snap no console\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	const size_t fbBytes = static_cast<size_t>(video.v_rowBytes) * static_cast<size_t>(video.v_height);
	IODeviceMemory *mem = IODeviceMemory::withRange(video.v_baseAddr, fbBytes);
	IOMemoryMap *map = mem ? mem->map(kIOMapAnywhere | kIOMapReadOnly | kIOMapInhibitCache) : nullptr;
	if (mem) mem->release();
	if (!map) {
		const char *e = "ERR snap map fail\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	const volatile uint8_t *fb = reinterpret_cast<const volatile uint8_t *>(map->getVirtualAddress());
	const uint32_t step = full ? 1u : 4u;
	const uint32_t outW = static_cast<uint32_t>(video.v_width) / step;
	const uint32_t outH = static_cast<uint32_t>(video.v_height) / step;
	const uint32_t rowRgbBytes = outW * 3u;
	const uint32_t payloadLen = rowRgbBytes * outH;

	uint8_t rowBuf[NUWA_SCREEN_W * 3u];
	if (rowRgbBytes > sizeof(rowBuf)) {
		map->release();
		const char *e = "ERR snap width\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	/* Pass 1: compute CRC32 over RGB24 pixels */
	uint32_t crc = 0xFFFFFFFFu;
	for (uint32_t y = 0; y < outH; ++y) {
		const volatile uint8_t *srcRow = fb + static_cast<size_t>(y * step) * static_cast<size_t>(video.v_rowBytes);
		for (uint32_t x = 0; x < outW; ++x) {
			const uint32_t px = *reinterpret_cast<const volatile uint32_t *>(srcRow + static_cast<size_t>(x * step) * 4u);
			rowBuf[x * 3u + 0u] = static_cast<uint8_t>((px >> 16) & 0xFFu); /* R */
			rowBuf[x * 3u + 1u] = static_cast<uint8_t>((px >> 8) & 0xFFu);  /* G */
			rowBuf[x * 3u + 2u] = static_cast<uint8_t>(px & 0xFFu);         /* B */
		}
		crc = nuwa_crc32_update(crc, rowBuf, rowRgbBytes);
	}
	struct nuwa_bin_hdr hdr = {};
	memcpy(hdr.magic, NUWA_BIN_MAGIC, 8u);
	hdr.type = NUWA_BIN_TYPE_SNAP;
	hdr.width = outW;
	hdr.height = outH;
	hdr.payload_len = payloadLen;
	hdr.crc32 = nuwa_crc32_finish(crc);

	__atomic_store_n(&gBinTxActive, 1u, __ATOMIC_RELEASE);
	(void)usbStreamDrain();
	bool ok = usbStreamRaw(&hdr, sizeof(hdr));
	for (uint32_t y = 0; ok && y < outH; ++y) {
		const volatile uint8_t *srcRow = fb + static_cast<size_t>(y * step) * static_cast<size_t>(video.v_rowBytes);
		for (uint32_t x = 0; x < outW; ++x) {
			const uint32_t px = *reinterpret_cast<const volatile uint32_t *>(srcRow + static_cast<size_t>(x * step) * 4u);
			rowBuf[x * 3u + 0u] = static_cast<uint8_t>((px >> 16) & 0xFFu);
			rowBuf[x * 3u + 1u] = static_cast<uint8_t>((px >> 8) & 0xFFu);
			rowBuf[x * 3u + 2u] = static_cast<uint8_t>(px & 0xFFu);
		}
		ok = usbStreamRaw(rowBuf, rowRgbBytes);
	}
	__atomic_store_n(&gBinTxActive, 0u, __ATOMIC_RELEASE);
	map->release();
}

static int64_t probeFileSize(const char *path) {
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	if (vnode_lookup(path, 0, &vp, ctx) != 0 || !vp) return -1;
	int64_t sz = 0;
	struct vnode_attr va;
	VATTR_INIT(&va);
	VATTR_WANTED(&va, va_data_size);
	if (vnode_getattr(vp, &va, ctx) == 0 && VATTR_IS_SUPPORTED(&va, va_data_size)) {
		sz = static_cast<int64_t>(va.va_data_size);
	}
	vnode_put(vp);
	return sz;
}

static void execLs(const char *path) {
	if (!nuwa_vfs_path_allowed(path)) {
		const char *e = "ERR ls path denied\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	if (!rootvnode) {
		const char *e = "ERR ls no rootvnode\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	errno_t err = vnode_open(path, FREAD, 0, 0, &vp, ctx);
	if (err || !vp) {
		char e[96];
		snprintf(e, sizeof(e), "ERR ls open rc=%d\r\n", err);
		logRingPush(e, strlen(e));
		return;
	}
	if (!vnode_isdir(vp)) {
		(void)vnode_close(vp, FREAD, ctx);
		const char *e = "ERR ls not dir\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	static char dbuf[4096];
	off_t off = 0;
	int eofflag = 0;
	unsigned count = 0;
	const char *hdr = "=== LS BEGIN ===\r\n";
	logRingPush(hdr, strlen(hdr));
	while (!eofflag && count < 256u) {
		uio_t uio = uio_create(1, off, UIO_SYSSPACE, UIO_READ);
		if (!uio) break;
		uio_addiov(uio, reinterpret_cast<user_addr_t>(dbuf), sizeof(dbuf));
		int nument = 0;
		err = VNOP_READDIR(vp, uio, 0, &eofflag, &nument, ctx);
		const size_t got = sizeof(dbuf) - static_cast<size_t>(uio_resid(uio));
		off = uio_offset(uio);
		uio_free(uio);
		if (err || got == 0u) break;
		size_t pos = 0;
		while (pos + offsetof(struct dirent, d_name) <= got && count < 256u) {
			const struct dirent *de = reinterpret_cast<const struct dirent *>(dbuf + pos);
			if (de->d_reclen < offsetof(struct dirent, d_name) || pos + de->d_reclen > got) break;
			if (de->d_ino != 0 && de->d_namlen > 0) {
				char line[340];
				const char t = (de->d_type == DT_DIR) ? 'd' : ((de->d_type == DT_REG) ? 'f' : '?');
				uint64_t fsz = 0;
				int64_t fmtime = 0;
				const bool isDot = (de->d_namlen == 1 && de->d_name[0] == '.') ||
				                   (de->d_namlen == 2 && de->d_name[0] == '.' && de->d_name[1] == '.');
				if (!isDot && de->d_type == DT_REG) {
					char full[300];
					snprintf(full, sizeof(full), "%s/%.*s", path, static_cast<int>(de->d_namlen), de->d_name);
					vnode_t cvp = NULLVP;
					if (vnode_lookup(full, 0, &cvp, ctx) == 0 && cvp) {
						struct vnode_attr va;
						VATTR_INIT(&va);
						VATTR_WANTED(&va, va_data_size);
						VATTR_WANTED(&va, va_modify_time);
						if (vnode_getattr(cvp, &va, ctx) == 0) {
							if (VATTR_IS_SUPPORTED(&va, va_data_size)) fsz = va.va_data_size;
							if (VATTR_IS_SUPPORTED(&va, va_modify_time)) fmtime = va.va_modify_time.tv_sec;
						}
						vnode_put(cvp);
					}
				}
				if (de->d_type == DT_REG) {
					snprintf(line, sizeof(line), "%c %9llu %lld %.*s\r\n", t,
					         static_cast<unsigned long long>(fsz), static_cast<long long>(fmtime),
					         static_cast<int>(de->d_namlen), de->d_name);
				} else {
					snprintf(line, sizeof(line), "%c %.*s\r\n", t, static_cast<int>(de->d_namlen), de->d_name);
				}
				(void)usbStreamDrain();
				logRingPush(line, strlen(line));
				++count;
			}
			pos += de->d_reclen;
		}
	}
	(void)vnode_close(vp, FREAD, ctx);
	(void)usbStreamDrain();
	const char *ftr = "=== LS END ===\r\n";
	logRingPush(ftr, strlen(ftr));
}

static vnode_t  gFwVp = NULLVP;
static off_t    gFwOff = 0;

static int nuwa_hex_nibble(char ch) {
	if (ch >= '0' && ch <= '9') return ch - '0';
	if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
	if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
	return -1;
}

static bool nuwa_fw_path_is_p12(const char *path) {
	if (!path) return false;
	return strcmp(path, "/private/var/hakios_sapd/apns_identity.p12") == 0 ||
	       strcmp(path, "/private/var/mobile/Library/ApplePushService/apns_identity.p12") == 0;
}

static bool nuwa_fw_path_allowed(const char *path) {
	if (!path) return false;
	for (size_t i = 0; path[i] != '\0' && path[i + 1] != '\0'; ++i) {
		if (path[i] == '.' && path[i + 1] == '.') return false;
	}
	return strcmp(path, "/private/var/hakios_sapd/nac_signer.conf") == 0 ||
	       nuwa_fw_path_is_p12(path);
}

static void handleFwOpen(const char *path) {
	if (!nuwa_fw_path_allowed(path)) {
		const char *e = "ERR fw-open bad-path\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	if (!rootvnode) {
		const char *e = "ERR fw-open no-root\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	vfs_context_t ctx = vfs_context_kernel();
	if (!ctx) {
		const char *e = "ERR fw-open no-ctx\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	if (gFwVp != NULLVP) {
		(void)vnode_close(gFwVp, FWRITE, ctx);
		gFwVp = NULLVP;
		gFwOff = 0;
	}
	vnode_t vp = NULLVP;
	const bool isP12 = nuwa_fw_path_is_p12(path);
	const int cmode = isP12 ? (S_IRUSR | S_IWUSR) : (S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
	const errno_t err = vnode_open(path, FWRITE | O_CREAT | O_TRUNC | O_NOFOLLOW,
	                               cmode, 0, &vp, ctx);
	if (err != 0 || vp == NULLVP) {
		char line[96];
		snprintf(line, sizeof(line), "ERR fw-open rc=%d\r\n", err);
		logRingPush(line, strlen(line));
		return;
	}
	if (!vnode_isreg(vp)) {
		(void)vnode_close(vp, FWRITE, ctx);
		const char *e = "ERR fw-open not-reg\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	struct vnode_attr va;
	VATTR_INIT(&va);
	VATTR_SET(&va, va_uid, isP12 ? 501u : 0u);
	VATTR_SET(&va, va_gid, isP12 ? 501u : 0u);
	VATTR_SET(&va, va_mode, static_cast<mode_t>(cmode));
	(void)vnode_setattr(vp, &va, ctx);
	gFwVp = vp;
	gFwOff = 0;
	const char *ok = "OK fw-open\r\n";
	logRingPush(ok, strlen(ok));
}

static void handleFwHex(const char *hex) {
	if (gFwVp == NULLVP) {
		const char *e = "ERR fw-hex not-open\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	const size_t hlen = strlen(hex);
	if (hlen == 0u || (hlen & 1u) != 0u || hlen > 512u) {
		const char *e = "ERR fw-hex bad-len\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	uint8_t raw[256];
	const size_t nbytes = hlen / 2u;
	for (size_t i = 0u; i < nbytes; ++i) {
		const int hi = nuwa_hex_nibble(hex[i * 2u]);
		const int lo = nuwa_hex_nibble(hex[i * 2u + 1u]);
		if (hi < 0 || lo < 0) {
			const char *e = "ERR fw-hex bad-hex\r\n";
			logRingPush(e, strlen(e));
			return;
		}
		raw[i] = static_cast<uint8_t>((hi << 4) | lo);
	}
	vfs_context_t ctx = vfs_context_kernel();
	if (!ctx) {
		const char *e = "ERR fw-hex no-ctx\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	int resid = 0;
	const int err = vn_rdwr(UIO_WRITE, gFwVp, reinterpret_cast<caddr_t>(raw),
	                        static_cast<int>(nbytes), gFwOff, UIO_SYSSPACE,
	                        IO_NOAUTH, vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));
	char line[96];
	if (err != 0 || resid != 0) {
		snprintf(line, sizeof(line), "ERR fw-hex rc=%d resid=%d\r\n", err, resid);
		logRingPush(line, strlen(line));
		return;
	}
	gFwOff += static_cast<off_t>(nbytes);
	snprintf(line, sizeof(line), "OK fw-hex %llu\r\n", static_cast<unsigned long long>(gFwOff));
	logRingPush(line, strlen(line));
}

static void handleFwClose() {
	if (gFwVp == NULLVP) {
		const char *e = "ERR fw-close not-open\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	vfs_context_t ctx = vfs_context_kernel();
	uint32_t uid = 0, gid = 0, mode = 0;
	uint64_t fsz = static_cast<uint64_t>(gFwOff);
	if (ctx) {
		struct vnode_attr va;
		VATTR_INIT(&va);
		VATTR_WANTED(&va, va_uid);
		VATTR_WANTED(&va, va_gid);
		VATTR_WANTED(&va, va_mode);
		VATTR_WANTED(&va, va_data_size);
		if (vnode_getattr(gFwVp, &va, ctx) == 0) {
			if (VATTR_IS_SUPPORTED(&va, va_uid)) uid = static_cast<uint32_t>(va.va_uid);
			if (VATTR_IS_SUPPORTED(&va, va_gid)) gid = static_cast<uint32_t>(va.va_gid);
			if (VATTR_IS_SUPPORTED(&va, va_mode)) mode = static_cast<uint32_t>(va.va_mode & 0777u);
			if (VATTR_IS_SUPPORTED(&va, va_data_size)) fsz = static_cast<uint64_t>(va.va_data_size);
		}
	}
	const errno_t err = ctx ? vnode_close(gFwVp, FWRITE, ctx) : -1;
	gFwVp = NULLVP;
	gFwOff = 0;
	char line[128];
	snprintf(line, sizeof(line), "OK fw-close bytes=%llu uid=%u gid=%u mode=%o rc=%d\r\n",
	         static_cast<unsigned long long>(fsz), uid, gid, mode, err);
	logRingPush(line, strlen(line));
}

static void handleFixP12Perm() {
	if (!rootvnode) {
		const char *e = "ERR fix-p12-perm no-root\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	vfs_context_t ctx = vfs_context_kernel();
	if (!ctx) {
		const char *e = "ERR fix-p12-perm no-ctx\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	static const char *const kP12Paths[2] = {
		"/private/var/hakios_sapd/apns_identity.p12",
		"/private/var/mobile/Library/ApplePushService/apns_identity.p12",
	};
	int rcs[2] = { -1, -1 };
	for (int i = 0; i < 2; ++i) {
		vnode_t vp = NULLVP;
		errno_t err = vnode_open(kP12Paths[i], FREAD | O_NOFOLLOW, 0, 0, &vp, ctx);
		if (err != 0 || vp == NULLVP) {
			rcs[i] = err != 0 ? err : -1;
			continue;
		}
		if (!vnode_isreg(vp)) {
			(void)vnode_close(vp, FREAD, ctx);
			rcs[i] = -2;
			continue;
		}
		struct vnode_attr va;
		VATTR_INIT(&va);
		VATTR_SET(&va, va_uid, 501u);
		VATTR_SET(&va, va_gid, 501u);
		VATTR_SET(&va, va_mode, static_cast<mode_t>(S_IRUSR | S_IWUSR));
		rcs[i] = vnode_setattr(vp, &va, ctx);
		(void)vnode_close(vp, FREAD, ctx);
	}
	char line[96];
	snprintf(line, sizeof(line), "OK fix-p12-perm rc0=%d rc1=%d\r\n", rcs[0], rcs[1]);
	logRingPush(line, strlen(line));
}

static void execCat(const char *path, uint64_t off, uint32_t maxLen) {
	if (!nuwa_vfs_path_allowed(path)) {
		const char *e = "ERR cat path denied\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	if (!rootvnode) {
		const char *e = "ERR cat no rootvnode\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	if (maxLen == 0u || maxLen > 262144u) maxLen = 65536u;
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	errno_t err = vnode_open(path, FREAD, 0, 0, &vp, ctx);
	if (err || !vp) {
		char e[96];
		snprintf(e, sizeof(e), "ERR cat open rc=%d\r\n", err);
		logRingPush(e, strlen(e));
		return;
	}
	if (!vnode_isreg(vp)) {
		(void)vnode_close(vp, FREAD, ctx);
		const char *e = "ERR cat not file\r\n";
		logRingPush(e, strlen(e));
		return;
	}
	static char rbuf[4096];
	uint32_t total = 0;
	const char *hdr = "=== CAT BEGIN ===\r\n";
	logRingPush(hdr, strlen(hdr));
	while (total < maxLen) {
		uint32_t want = maxLen - total;
		if (want > sizeof(rbuf)) want = sizeof(rbuf);
		int resid = 0;
		err = vn_rdwr(UIO_READ, vp, rbuf, static_cast<int>(want),
		              static_cast<off_t>(off + total), UIO_SYSSPACE,
		              IO_NOAUTH | IO_NOCACHE, vfs_context_ucred(ctx),
		              &resid, vfs_context_proc(ctx));
		const uint32_t got = (err == 0 && resid <= static_cast<int>(want)) ? (want - static_cast<uint32_t>(resid)) : 0u;
		if (got == 0u) break;
		(void)usbStreamDrain();
		logRingPush(rbuf, got);
		total += got;
		if (got < want) break;
	}
	(void)vnode_close(vp, FREAD, ctx);
	(void)usbStreamDrain();
	const char *ftr = "\r\n=== CAT END ===\r\n";
	logRingPush(ftr, strlen(ftr));
}

static void execKlog(uint32_t maxBytes) {
	if (maxBytes == 0u || maxBytes > 65536u) maxBytes = 16384u;
	static char kbuf[65536];
	uint32_t got = 0;
	bsd_log_lock_safe();
	if (msgbufp && msgbufp->msg_magic == MSG_MAGIC && msgbufp->msg_bufc && msgbufp->msg_size > 0) {
		const uint32_t sz = static_cast<uint32_t>(msgbufp->msg_size);
		const uint32_t wr = static_cast<uint32_t>(msgbufp->msg_bufx) % sz;
		const uint32_t want = (maxBytes < sz) ? maxBytes : sz;
		const uint32_t start = (wr + sz - want) % sz;
		for (uint32_t i = 0; i < want; ++i) {
			const char c = msgbufp->msg_bufc[(start + i) % sz];
			if (c != '\0') kbuf[got++] = c;
		}
	}
	bsd_log_unlock();
	const char *hdr = "=== KLOG BEGIN ===\r\n";
	logRingPush(hdr, strlen(hdr));
	for (uint32_t off = 0; off < got; ) {
		uint32_t chunk = got - off;
		if (chunk > 2048u) chunk = 2048u;
		(void)usbStreamDrain();
		logRingPush(kbuf + off, chunk);
		off += chunk;
	}
	(void)usbStreamDrain();
	const char *ftr = "\r\n=== KLOG END ===\r\n";
	logRingPush(ftr, strlen(ftr));
}

static void execCrash() {
	static char cbuf[4096];
	cbuf[0] = '\0';
	if (1) {
		nuwa_boot_progress_copy_crashes(cbuf, sizeof(cbuf));
	}
	if (!cbuf[0]) snprintf(cbuf, sizeof(cbuf), "CRASHES unavailable\r\n");
	(void)usbStreamDrain();
	logRingPush(cbuf, strlen(cbuf));
}

static void execTraceDump() {
	static struct nuwa_trace_entry tbuf[NUWA_TRACE_CAP];
	const uint32_t n = nuwa_trace_copy_out(tbuf, NUWA_TRACE_CAP);
	const uint32_t payloadLen = n * static_cast<uint32_t>(sizeof(struct nuwa_trace_entry));
	uint32_t crc = nuwa_crc32_finish(nuwa_crc32_update(0xFFFFFFFFu, tbuf, payloadLen));
	uint64_t nsFor1M = 0;
	absolutetime_to_nanoseconds(1000000ULL, &nsFor1M);
	struct nuwa_bin_hdr hdr = {};
	memcpy(hdr.magic, NUWA_BIN_MAGIC, 8u);
	hdr.type = NUWA_BIN_TYPE_TRACE;
	hdr.width = static_cast<uint32_t>(nsFor1M);  /* ns per 1,000,000 ticks */
	hdr.height = n;
	hdr.payload_len = payloadLen;
	hdr.crc32 = crc;
	__atomic_store_n(&gBinTxActive, 1u, __ATOMIC_RELEASE);
	(void)usbStreamDrain();
	if (usbStreamRaw(&hdr, sizeof(hdr)) && payloadLen > 0u) {
		(void)usbStreamRaw(tbuf, payloadLen);
	}
	__atomic_store_n(&gBinTxActive, 0u, __ATOMIC_RELEASE);
}

static void runPendingOp() {
	const uint8_t op = __atomic_exchange_n(&gPendOp, kPendNone, __ATOMIC_ACQ_REL);
	switch (op) {
	case kPendSnapPreview: execSnap(false); break;
	case kPendSnapFull:    execSnap(true); break;
	case kPendLs:          execLs(gPendPath); break;
	case kPendCat:         execCat(gPendPath, gPendOff, gPendLen); break;
	case kPendKlog:        execKlog(gPendLen); break;
	case kPendCrash:       execCrash(); break;
	case kPendTraceDump:   execTraceDump(); break;
	case kPendSysctlU32:   execSysctlU32(gPendPath); break;
	case kPendNetlogSysctlTest: execNetlogSysctlTest(); break;
	case kPendUfsBench: {
		if (&native_ufs_bench_run == nullptr) {
			const char *e = "UFS_BENCH unavailable\r\n";
			logRingPush(e, strlen(e));
			break;
		}
		if (__atomic_exchange_n(&gUfsBenchRunning, 1u, __ATOMIC_ACQ_REL) != 0u) {
			const char *e = "UFS_BENCH busy\r\n";
			logRingPush(e, strlen(e));
			break;
		}
		thread_t th = nullptr;
		if (kernel_thread_start(ufsBenchThreadMain, nullptr, &th) == KERN_SUCCESS) {
			thread_deallocate(th);
			const char *m = "UFS_BENCH started\r\n";
			logRingPush(m, strlen(m));
		} else {
			__atomic_store_n(&gUfsBenchRunning, 0u, __ATOMIC_RELEASE);
			const char *e = "UFS_BENCH thread_start failed\r\n";
			logRingPush(e, strlen(e));
		}
		break;
	}
	case kPendUfsWbench: {
		if (__atomic_exchange_n(&gUfsBenchRunning, 1u, __ATOMIC_ACQ_REL) != 0u) {
			const char *e = "UFS_WBENCH busy\r\n";
			logRingPush(e, strlen(e));
			break;
		}
		thread_t th = nullptr;
		if (kernel_thread_start(ufsWbenchThreadMain, nullptr, &th) == KERN_SUCCESS) {
			thread_deallocate(th);
			const char *m = "UFS_WBENCH started\r\n";
			logRingPush(m, strlen(m));
		} else {
			__atomic_store_n(&gUfsBenchRunning, 0u, __ATOMIC_RELEASE);
			const char *e = "UFS_WBENCH thread_start failed\r\n";
			logRingPush(e, strlen(e));
		}
		break;
	}
	case kPendProcs: {
		const char *hdr = "=== TOP_CPU BEGIN ===\r\n";
		logRingPush(hdr, strlen(hdr));
		for (int pid = 1; pid <= 512; ++pid) {
			proc_t p = proc_find(pid);
			if (!p) continue;
			char nm[64] = {};
			proc_name(pid, nm, static_cast<int>(sizeof(nm)));
			uint64_t ticks = 0ULL;
			task_t t = proc_task(p);
			if (t) ticks = get_task_cpu_time(t);
			proc_rele(p);
			if (!nm[0]) continue;
			char row[112];
			snprintf(row, sizeof(row), "%4d %llu %s\r\n", pid, (unsigned long long)ticks, nm);
			(void)usbStreamDrain();
			logRingPush(row, strlen(row));
		}
		(void)usbStreamDrain();
		const char *ftr = "=== TOP_CPU END ===\r\n";
		logRingPush(ftr, strlen(ftr));
		break;
	}
	case kPendStall: {
		static char stallBuf[8192];
		char hdr[96];
		snprintf(hdr, sizeof(hdr), "=== STALL %s BEGIN ===\r\n", gPendStallTarget);
		logRingPush(hdr, strlen(hdr));
		if (&nuwa_dump_proc_threads != nullptr) {
			stallBuf[0] = '\0';
			const int n = nuwa_dump_proc_threads(gPendStallTarget, stallBuf, sizeof(stallBuf));
			if (n > 0) {
				size_t off = 0;
				while (off < static_cast<size_t>(n)) {
					size_t chunk = static_cast<size_t>(n) - off;
					if (chunk > 512u) chunk = 512u;
					(void)usbStreamDrain();
					logRingPush(stallBuf + off, chunk);
					off += chunk;
				}
			} else {
				const char *none = "(no matching proc)\r\n";
				logRingPush(none, strlen(none));
			}
		} else {
			const char *na = "STALL unavailable\r\n";
			logRingPush(na, strlen(na));
		}
		(void)usbStreamDrain();
		const char *ftr = "=== STALL END ===\r\n";
		logRingPush(ftr, strlen(ftr));
		break;
	}
	default: break;
	}
}

static void configureEp0(bool modify) {
	const uint32_t action = modify ? (2u << 30) : 0u; /* 2 = DEPCFG_ACTION_MODIFY */
	if (!modify) {
		/* StartNewCfg on EP0 (XferRscIdx = 0). */
		(void)depCmd(0u, kCmdStartNewCfg, 0u, 0u, 0u);
	}
	/* Phys EP 0 = Control OUT, maxpkt 64, burst 0, intr 0. */
	(void)depCmd(0u, kCmdSetEpCfg, action | (64u << 3), (0u << 25) | (1u << 8) | (1u << 9) | (1u << 10), 0u);
	if (!modify) (void)depCmd(0u, kCmdSetXferCfg, 1u, 0u, 0u);
	/* Phys EP 1 = Control IN, maxpkt 64, FIFO 0, intr 0. */
	(void)depCmd(1u, kCmdSetEpCfg, action | (64u << 3) | (0u << 17), (1u << 25) | (1u << 8) | (1u << 9) | (1u << 10), 0u);
	if (!modify) (void)depCmd(1u, kCmdSetXferCfg, 1u, 0u, 0u);
	wr32(gDwc3, kDalepena, 0x3u);
	gEp0Configured = true;
}

static void configureDataEps() {
	/* StartNewCfg on EP0 with XferRscIdx = 2 (preserve EP0 OUT/IN). */
	(void)depCmd(0u, kCmdStartNewCfg | (2u << 16), 0u, 0u, 0u);
	/* Phys EP 2 = EP 1 OUT (Bulk, maxpkt 512). */
	(void)depCmd(2u, kCmdSetEpCfg, (2u << 1) | (512u << 3),
	             (2u << 25) | (1u << 8) | (1u << 9), 0u);
	(void)depCmd(2u, kCmdSetXferCfg, 1u, 0u, 0u);
	/* Phys EP 3 = EP 1 IN (Bulk, maxpkt 512, TX FIFO 1). */
	(void)depCmd(3u, kCmdSetEpCfg, (2u << 1) | (512u << 3) | (1u << 17),
	             (3u << 25) | (1u << 8) | (1u << 9), 0u);
	(void)depCmd(3u, kCmdSetXferCfg, 1u, 0u, 0u);
	/* Phys EP 5 = EP 2 IN (Interrupt, maxpkt 16, TX FIFO 2). */
	(void)depCmd(5u, kCmdSetEpCfg, (3u << 1) | (16u << 3) | (2u << 17),
	             (5u << 25) | (1u << 8) | (1u << 9), 0u);
	(void)depCmd(5u, kCmdSetXferCfg, 1u, 0u, 0u);
	wr32(gDwc3, kDalepena, 0x3u | (1u << 2) | (1u << 3) | (1u << 5));
	gBulkInBusy = false;
	gBulkOutArmed = false;
	armBulkOut();
}

static void dumpStatusToUsb() {
	const char *hdr = "=== NUWA STATUS ===\r\n";
	logRingPush(hdr, strlen(hdr));
	unsigned bannerCnt = 0;
	{
		bannerCnt = __atomic_load_n(&boot_progress_banner_rows, __ATOMIC_ACQUIRE);
		if (bannerCnt > 49u) bannerCnt = 49u;
		for (uint32_t i = 0; i < bannerCnt; ++i) {
			const char *row = boot_progress_banner_text[i];
			if (row[0]) {
				logRingPush(row, strnlen(row, 119u));
				logRingPush("\r\n", 2u);
			}
		}
	}
	if (bannerCnt == 0u) {
		for (uint32_t i = 0; i < 10u; ++i) {
			const char *row = boot_process_rows[i];
			if (row[0]) {
				logRingPush("PROCE ", 6u);
				logRingPush(row, strnlen(row, 119u));
				logRingPush("\r\n", 2u);
			}
		}
	}
	if (1 && native_cpufreq_row[0]) {
		logRingPush("CPU ", 4u);
		logRingPush(native_cpufreq_row, strnlen(native_cpufreq_row, 119u));
		logRingPush("\r\n", 2u);
	}
	{
		char recRow[128];
		snprintf(recRow, sizeof(recRow),
		         "USB_REC l1=%u l2=%u ok=%u exh=%u rst=%u susp=%u irq=%u/%u/%u/%u\r\n",
		         gDwc3Rec.l1_total, gDwc3Rec.l2_total, gDwc3Rec.recoveries_ok,
		         gDwc3Rec.exhausted ? 1u : 0u,
		         __atomic_load_n(&gBusResets, __ATOMIC_RELAXED),
		         gUsbSuspended ? 1u : 0u,
		         gDwc3Irq.armed ? 1u : 0u,
		         gDwc3Irq.total_irqs,
		         gDwc3Irq.empty_irqs,
		         gDwc3Irq.storm_trips);
		logRingPush(recRow, strlen(recRow));
	}
	{
		uint32_t blReq = 0, blWr = 0;
		int32_t hzRc = -1;
		nuwa_backlight_get_stats(&blReq, &blWr, &hzRc);
		const uint32_t fps10 = __atomic_load_n(&gDispFpsX10, __ATOMIC_RELAXED);
		const uint32_t dfps10 = __atomic_load_n(&gDirFpsX10, __ATOMIC_RELAXED);
		const uint32_t pk10 = __atomic_load_n(&gPeakFpsX10, __ATOMIC_RELAXED);
		const uint32_t dpk10 = __atomic_load_n(&gPeakDirFpsX10, __ATOMIC_RELAXED);
		const uint32_t avg10 = __atomic_load_n(&gAvgFpsX10, __ATOMIC_RELAXED);
		const uint32_t low10 = __atomic_load_n(&gLow1FpsX10, __ATOMIC_RELAXED);
		char disp[256];
		snprintf(disp, sizeof(disp),
		         "DISP fps=%u.%u dir_fps=%u.%u pk=%u.%u/%u.%u avg=%u.%u low1=%u.%u flips=%u lat=%u ret=%u dir=%u cpy=%u d2=%u d7=%u w8=%u vy=%u dpu=%08x bl=%u/%u req=%d hz120=%d\r\n",
		         fps10 / 10u, fps10 % 10u, dfps10 / 10u, dfps10 % 10u,
		         pk10 / 10u, pk10 % 10u, dpk10 / 10u, dpk10 % 10u,
		         avg10 / 10u, avg10 % 10u, low10 / 10u, low10 % 10u,
		         native_legacy_swapstat[9], native_legacy_swapstat[10], native_legacy_swapstat[11],
		         native_legacy_direct[0], native_legacy_swapstat[7],
		         native_legacy_direct[2], native_legacy_direct[7], native_legacy_direct[13],
		         0u,
		         native_ufs_dpu_state, blReq, blWr, (int)native_backlight_stats[1], hzRc);
		logRingPush(disp, strlen(disp));
		if ((native_ufs_dpu_state >> 31) && !gMdpVa) {
			if (IODeviceMemory *m = IODeviceMemory::withRange(0x0ae01000ULL, 0x8000ULL)) {
				gMdpMap = m->map(kIOMapAnywhere | kIOMapInhibitCache);
				m->release();
				if (gMdpMap) gMdpVa = reinterpret_cast<volatile uint32_t *>(gMdpMap->getVirtualAddress());
			}
		}
		if (gMdpVa) {
			char geom[420];
			snprintf(geom, sizeof(geom),
			         "DPU  v0=%08x/%08x/%08x v1=%08x/%08x/%08x xy=%08x/%08x fmt=%08x/%08x fsr=%08x off=%ux%u/%u wp=%d/%d au=%d/%d sa=%d/%d/%d/%d map=%u/%u lat_us=%u iova=%08x/%08x str=%x/%x slen=%u sfmt=%08x/%u ext=%08x/%08x/%08x/%08x\r\n",
			         gMdpVa[0x4000 / 4], gMdpVa[0x4004 / 4], gMdpVa[0x400c / 4],
			         gMdpVa[0x6000 / 4], gMdpVa[0x6004 / 4], gMdpVa[0x600c / 4],
			         gMdpVa[0x4008 / 4], gMdpVa[0x6008 / 4],
			         gMdpVa[0x4030 / 4], gMdpVa[0x4038 / 4],
			         (1 ? native_ufs_dpu_live(1u) : 0xffffffffu),
			         0u, 0u, 0u, 0, -1,
			         (1 ? __atomic_load_n(&nuwa_audio_stage, __ATOMIC_RELAXED) : 0),
			         (1 ? __atomic_load_n(&nuwa_audio_status, __ATOMIC_RELAXED) : -1),
			         (1 ? __atomic_load_n(&native_staged_apps_stage, __ATOMIC_RELAXED) : 0),
			         (1 ? __atomic_load_n(&native_staged_apps_files, __ATOMIC_RELAXED) : 0),
			         (1 ? __atomic_load_n(&native_staged_apps_failed, __ATOMIC_RELAXED) : 0),
			         (1 ? __atomic_load_n(&native_staged_apps_error, __ATOMIC_RELAXED) : 0),
			         static_cast<unsigned>(native_legacy_direct[1]),
			         static_cast<unsigned>(native_legacy_direct[6]),
			         static_cast<unsigned>(native_legacy_direct[11]),
			         gMdpVa[0x4014 / 4], gMdpVa[0x6014 / 4],
			         gMdpVa[0x4024 / 4], gMdpVa[0x6024 / 4],
			         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[2]) : 0u),
			         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[0]) : 0u),
			         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[1]) : 0u),
			         gMdpVa[0x4100 / 4], gMdpVa[0x4104 / 4], gMdpVa[0x4108 / 4], gMdpVa[0x6104 / 4]);
			logRingPush(geom, strlen(geom));
		}
		if (&native_dpu9_stats[0] != nullptr) {
			char d9row[160];
			snprintf(d9row, sizeof(d9row),
			         "DPU9 reg=%d pres=%d fast=%d full=%d latch=%d hbb=%d uerr=%d mix=%#x\r\n",
			         native_dpu9_stats[0], native_dpu9_stats[1], native_dpu9_stats[2], native_dpu9_stats[3],
			         native_dpu9_stats[4], native_dpu9_stats[5], native_dpu9_stats[6], native_dpu9_stats[7]);
			logRingPush(d9row, strlen(d9row));
		}
		if (&nuwa_sensor_stats[0] != nullptr) {
			char srow[240];
			snprintf(srow, sizeof(srow),
			         "SENS st=%d err=%d pers=%d/%d wr=0 rpc=%d/%d q190=%d fnd=%#x str=%#x acc=%d,%d,%d gyr=%d,%d,%d als=%u ori=%d/%d ov=%d prox=%d/%d/%d/%d chip=%s\r\n",
			         nuwa_sensor_stats[0], nuwa_sensor_stats[1],
			         nuwa_sensor_stats[2], nuwa_sensor_stats[3],
			         nuwa_sensor_stats[4], nuwa_sensor_stats[5],
			         nuwa_sensor_stats[6], nuwa_sensor_stats[7], nuwa_sensor_stats[8],
			         (&nuwa_sensor_accel[0] != nullptr ? nuwa_sensor_accel[0] : 0),
			         (&nuwa_sensor_accel[0] != nullptr ? nuwa_sensor_accel[1] : 0),
			         (&nuwa_sensor_accel[0] != nullptr ? nuwa_sensor_accel[2] : 0),
			         (&nuwa_sensor_gyro[0] != nullptr ? nuwa_sensor_gyro[0] : 0),
			         (&nuwa_sensor_gyro[0] != nullptr ? nuwa_sensor_gyro[1] : 0),
			         (&nuwa_sensor_gyro[0] != nullptr ? nuwa_sensor_gyro[2] : 0),
			         (&nuwa_sensor_als != nullptr ? nuwa_sensor_als : 0u),
			         nuwa_sensor_stats[12], nuwa_sensor_stats[13], nuwa_sensor_stats[14],
			         (&nuwa_sensor_prox_state[0] != nullptr ? nuwa_sensor_prox_state[0] : 0),
			         (&nuwa_sensor_prox_state[0] != nullptr ? nuwa_sensor_prox_state[1] : 0),
			         (&nuwa_sensor_prox_state[0] != nullptr ? nuwa_sensor_prox_state[2] : 0),
			         (&nuwa_sensor_prox_state[0] != nullptr ? nuwa_sensor_prox_state[3] : 0),
			         (&nuwa_sensor_chip[0] != nullptr && nuwa_sensor_chip[0] ? nuwa_sensor_chip : "-"));
			logRingPush(srow, strlen(srow));
		}
		if (&native_sensor_hid[0][0] != nullptr) {
			char hrow[180];
			snprintf(hrow, sizeof(hrow),
			         "SHID acc=%u/%u/%u/%u/%x gyr=%u/%u/%u/%u/%x ori=%u/%u/%u/%u/%x als=%u/%u/%u/%u/%x prox=%u/%u/%u/%u/%x\r\n",
			         native_sensor_hid[0][0], native_sensor_hid[0][1], native_sensor_hid[0][2], native_sensor_hid[0][3], native_sensor_hid[0][4],
			         native_sensor_hid[1][0], native_sensor_hid[1][1], native_sensor_hid[1][2], native_sensor_hid[1][3], native_sensor_hid[1][4],
			         native_sensor_hid[2][0], native_sensor_hid[2][1], native_sensor_hid[2][2], native_sensor_hid[2][3], native_sensor_hid[2][4],
			         native_sensor_hid[3][0], native_sensor_hid[3][1], native_sensor_hid[3][2], native_sensor_hid[3][3], native_sensor_hid[3][4],
			         native_sensor_hid[4][0], native_sensor_hid[4][1], native_sensor_hid[4][2], native_sensor_hid[4][3], native_sensor_hid[4][4]);
			logRingPush(hrow, strlen(hrow));
		}
		if (&native_adreno_fence_wait[0] != nullptr) {
			char frow[160];
			snprintf(frow, sizeof(frow),
			         "FENCE b=%u,%u,%u,%u,%u,%u,%u,%u cp_ap=%x/%x/%x/%x rtc=%u/%d\r\n",
			         static_cast<unsigned>(native_adreno_fence_wait[0]),
			         static_cast<unsigned>(native_adreno_fence_wait[1]),
			         static_cast<unsigned>(native_adreno_fence_wait[2]),
			         static_cast<unsigned>(native_adreno_fence_wait[3]),
			         static_cast<unsigned>(native_adreno_fence_wait[4]),
			         static_cast<unsigned>(native_adreno_fence_wait[5]),
			         static_cast<unsigned>(native_adreno_fence_wait[6]),
			         static_cast<unsigned>(native_adreno_fence_wait[7]),
			         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[0]) : 0u),
			         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[1]) : 0u),
			         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[2]) : 0u),
			         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[3]) : 0u),
			         (1 ? __atomic_load_n(&nuwa_rtc_raw, __ATOMIC_RELAXED) : 0u),
			         (1 ? __atomic_load_n(&nuwa_rtc_status, __ATOMIC_RELAXED) : -9));
			logRingPush(frow, strlen(frow));
		}
		if (&native_gpu_coherence_row[0] != nullptr) {
			char crow[144];
			snprintf(crow, sizeof(crow), "COH  %s\r\n", native_gpu_coherence_row);
			logRingPush(crow, strlen(crow));
		}
		{
			char swp2[160];
			snprintf(swp2, sizeof(swp2),
			         "SWP2 stage=%u calls=%u ok=%u rej=%u last=%u/%u rej_rsn=%u gm=%u/%u\r\n",
			         (&native_legacy_stage != nullptr ? static_cast<unsigned>(native_legacy_stage) : 0u),
			         (&native_legacy_swap_validation_calls != nullptr ? static_cast<unsigned>(native_legacy_swap_validation_calls) : 0u),
			         (&native_legacy_swap_accepted_count != nullptr ? static_cast<unsigned>(native_legacy_swap_accepted_count) : 0u),
			         (&native_legacy_swap_rejected_count != nullptr ? static_cast<unsigned>(native_legacy_swap_rejected_count) : 0u),
			         (&native_legacy_swap_validation_result != nullptr ? static_cast<unsigned>(native_legacy_swap_validation_result) : 0u),
			         (&native_legacy_swap_validation_reason != nullptr ? static_cast<unsigned>(native_legacy_swap_validation_reason) : 0u),
			         (&native_legacy_rej_reason != nullptr ? static_cast<unsigned>(native_legacy_rej_reason) : 0u),
			         (&native_gpu_metal_stage != nullptr ? static_cast<unsigned>(native_gpu_metal_stage) : 0u),
			         (&native_gpu_probe_done != nullptr ? static_cast<unsigned>(native_gpu_probe_done) : 0u));
			logRingPush(swp2, strlen(swp2));
		}
		if (&boot_progress_ext[0][0] != nullptr) {
			for (unsigned i = 0u; i < 8u; ++i) {
				if (boot_progress_ext[i][0]) {
					char grow[80];
					snprintf(grow, sizeof(grow), "GPU%u %.47s\r\n", i, boot_progress_ext[i]);
					logRingPush(grow, strlen(grow));
				}
			}
		}
		if (&boot_progress_ext_wide[0][0] != nullptr) {
			for (unsigned i = 0u; i < 2u; ++i) {
				if (boot_progress_ext_wide[i][0]) {
					char wrow[144];
					snprintf(wrow, sizeof(wrow), "GPUW%u %.110s\r\n", i, boot_progress_ext_wide[i]);
					logRingPush(wrow, strlen(wrow));
				}
			}
		}
		{
			char arow[192];
			snprintf(arow, sizeof(arow),
			         "ADDN files=%d wr=%d same=%d fail=%d err=%d a1=%d.%d a2=%d.%d a3=%d.%d\r\n",
			         (&native_gpu_addon_files != nullptr ? static_cast<int>(native_gpu_addon_files) : -9),
			         (&native_gpu_addon_written != nullptr ? static_cast<int>(native_gpu_addon_written) : -9),
			         (&native_gpu_addon_same != nullptr ? static_cast<int>(native_gpu_addon_same) : -9),
			         (&native_gpu_addon_failed != nullptr ? static_cast<int>(native_gpu_addon_failed) : -9),
			         (&native_gpu_addon_error != nullptr ? static_cast<int>(native_gpu_addon_error) : -9),
			         (&native_gpu_addon_stage != nullptr ? static_cast<int>(native_gpu_addon_stage) : -9),
			         (&native_gpu_addon_status != nullptr ? static_cast<int>(native_gpu_addon_status) : -9),
			         (&native_gpu_addon2_stage != nullptr ? static_cast<int>(native_gpu_addon2_stage) : -9),
			         (&native_gpu_addon2_status != nullptr ? static_cast<int>(native_gpu_addon2_status) : -9),
			         (&native_gpu_addon3_stage != nullptr ? static_cast<int>(native_gpu_addon3_stage) : -9),
			         (&native_gpu_addon3_status != nullptr ? static_cast<int>(native_gpu_addon3_status) : -9));
			logRingPush(arow, strlen(arow));
		}
		if (nuwa_gpu_vn_stats != nullptr) {
			uint32_t vn[6] = {};
			char bproc[17] = {};
			char pproc[17] = {};
			nuwa_gpu_vn_stats(vn, bproc, pproc);
			char vline[128];
			snprintf(vline, sizeof(vline),
			         "GPUV B=%u(%.16s:%x) b=%u(%.16s:%x) pub=%u orig=%u\r\n",
			         static_cast<unsigned>(vn[0]), bproc, static_cast<unsigned>(vn[1]),
			         static_cast<unsigned>(vn[2]), pproc, static_cast<unsigned>(vn[3]),
			         static_cast<unsigned>(vn[4]), static_cast<unsigned>(vn[5]));
			logRingPush(vline, strlen(vline));
		}
		{
			const uint64_t mm = max_mem;
			const uint32_t outPages = (1) ? ml_outside_memory_pages : 0u;
			const uint32_t refPages = (1) ? ml_outside_memory_refused : 0u;
			const NuwaRamTierPolicy tier = nuwa_ram_tier_for_max_mem(mm);
			const int cwp = (&write_protect_c_segs != nullptr) ? write_protect_c_segs : -1;
			char mrow[256];
			snprintf(mrow, sizeof(mrow),
			         "MEM  max=%lluMB out=%uMB ref=%u tier=%s bo_cap=%uMB pg=%u/%u/%u comp=%d kf=0x%x cwp=%d GPUL=%u/%u/%u/%u\r\n",
			         static_cast<unsigned long long>(mm >> 20),
			         static_cast<unsigned>((static_cast<uint64_t>(outPages) << PAGE_SHIFT) >> 20), refPages,
			         tier.skuName, tier.nonCompBoCapMiB,
			         1u << static_cast<unsigned>(PAGE_SHIFT_CONST),
			         1u << page_shift_user32,
			         arm_hardware_page_size,
			         vm_compressor_mode,
			         kern_feature_overrides,
			         cwp,
			         &native_adreno_ledger_diag ? native_adreno_ledger_diag[0] : 0u,
			         &native_adreno_ledger_diag ? native_adreno_ledger_diag[1] : 0u,
			         &native_adreno_ledger_diag ? native_adreno_ledger_diag[2] : 0u,
			         &native_adreno_ledger_diag ? native_adreno_ledger_diag[3] : 0u);
			logRingPush(mrow, strlen(mrow));
		}
		if (1) {
			char prow[256];
			prow[0] = '\0';
			if (armcpu_stats_row(0u, prow, sizeof(prow)) > 0u && prow[0]) {
				char pline[280];
				snprintf(pline, sizeof(pline), "CPUW %s\r\n", prow);
				logRingPush(pline, strlen(pline));
			}
			prow[0] = '\0';
			if (armcpu_stats_row(1u, prow, sizeof(prow)) > 0u && prow[0]) {
				char pline[280];
				snprintf(pline, sizeof(pline), "PSCI %s\r\n", prow);
				logRingPush(pline, strlen(pline));
			}
		}
		if (1) {
			const uint32_t lSt = (&boot_log_state != nullptr) ? boot_log_state : 0u;
			const uint32_t lRd = (&boot_log_rounds != nullptr) ? boot_log_rounds : 0u;
			const uint32_t lEr = (&boot_log_errors != nullptr) ? boot_log_errors : 0u;
			const uint32_t lPv = (&boot_log_prev_bytes != nullptr) ? boot_log_prev_bytes : 0u;
			const char *lWhy = (&boot_log_open_refusal != nullptr && boot_log_open_refusal) ? boot_log_open_refusal : "";
			char lrow[160];
			snprintf(lrow, sizeof(lrow), "LOG  st=%u r=%u err=%u prev=%uB why=%.40s\r\n",
			         lSt, lRd, lEr, lPv, lWhy);
			logRingPush(lrow, strlen(lrow));
			if (&boot_progress_panic_text != nullptr && boot_progress_panic_text[0]) {
				char prow[1088];
				snprintf(prow, sizeof(prow), "PANIC %.1024s\r\n", boot_progress_panic_text);
				logRingPush(prow, strlen(prow));
			}
			if (&native_ufs_stats_text != nullptr) {
				char ubuf[512];
				ubuf[0] = '\0';
				native_ufs_stats_text(ubuf, sizeof(ubuf));
				if (ubuf[0]) {
					logRingPush(ubuf, strlen(ubuf));
					logRingPush("\r\n", 2u);
				}
			}
			if (&native_ufs_telemetry_text != nullptr) {
				char u2[256];
				u2[0] = '\0';
				if (native_ufs_telemetry_text(u2, sizeof(u2)) > 0 && u2[0]) {
					logRingPush(u2, strlen(u2));
					logRingPush("\r\n", 2u);
				}
			}
		}
		if (1) {
			uint32_t vbEn = 0, vbArm = 0, vbSp = 0, vbFlt = 0, vbSusp = 0;
			int32_t vbRc = 0;
			uint64_t vbIrq = 0;
			nuwa_vblank_get_stats(&vbEn, &vbArm, &vbIrq, &vbSp, &vbFlt);
			if (&nuwa_vblank_get_diag) nuwa_vblank_get_diag(&vbSusp, &vbRc);
			char vrow[160];
			snprintf(vrow, sizeof(vrow), "VB   en=%u arm=%u irq=%llu sp=%u flt=%u susp=%u rc=%d\r\n",
			         vbEn, vbArm, static_cast<unsigned long long>(vbIrq), vbSp, vbFlt, vbSusp, vbRc);
			logRingPush(vrow, strlen(vrow));
		}
		if (1) {
			uint32_t pMode = 0, pPeak = 0, pSw = 0, teB = 0, teA = 0, vBase = 0, vCur = 0, pDbv = 0;
			int32_t pRc = 0, slpErr = 0;
			uint32_t slpOn = 0, slpIn = 0, slpOut = 0;
			nuwa_panel_get_stats(&pMode, &pPeak, &pSw, &teB, &teA, &vBase, &vCur, &pDbv, &pRc);
			if (&nuwa_panel_sleep_stats) nuwa_panel_sleep_stats(&slpOn, &slpIn, &slpOut, &slpErr);
			char prow[200];
			snprintf(prow, sizeof(prow),
			         "PANEL mode=%u peak=%uHz sw=%u te=%u->%uus vsync=%08x->%08x dbv=%u/328 rc=%d slp=%u/%u/%u/%d\r\n",
			         pMode, pPeak, pSw, teB, teA, vBase, vCur, pDbv, pRc, slpOn, slpIn, slpOut, slpErr);
			logRingPush(prow, strlen(prow));
		}
		if (1) {
			char arow[200];
			arow[0] = '\0';
			nuwa_adsp_status_row(arow, sizeof(arow));
			if (arow[0]) {
				if (1) {
					uint32_t gr[4] = {0u, 0u, 0u, 0u};
					nuwa_adsp_get_glink_ring(gr);
					const size_t len = strlen(arow);
					if (len < sizeof(arow) - 1u) {
						snprintf(arow + len, sizeof(arow) - len, " ring=%u/%u/%u/%u ipcc=%x qmpst=%x",
						         gr[0], gr[1], gr[2], gr[3],
						         (1 ? __atomic_load_n(&nuwa_adsp_ipcc_id, __ATOMIC_RELAXED) : 0u),
						         (1 ? __atomic_load_n(&nuwa_adsp_qmp_st, __ATOMIC_RELAXED) : 0u));
					}
				}
				logRingPush(arow, strlen(arow));
				logRingPush("\r\n", 2);
			}
		}
		if (1) {
			char srow[160];
			srow[0] = '\0';
			nuwa_speaker_status_row(srow, sizeof(srow));
			if (srow[0]) {
				logRingPush(srow, strlen(srow));
				logRingPush("\r\n", 2);
			}
		}
		if (&nuwa_pon_reasons_text != nullptr) {
			char prow[128];
			prow[0] = '\0';
			nuwa_pon_reasons_text(prow, sizeof(prow));
			if (prow[0]) {
				logRingPush(prow, strlen(prow));
				logRingPush("\r\n", 2);
			}
		}
		if (1) {
			char arow[180];
			arow[0] = '\0';
			nuwa_audio_status_row(arow, sizeof(arow));
			if (arow[0]) {
				logRingPush(arow, strlen(arow));
				logRingPush("\r\n", 2);
			}
		}
		if (1) {
			char wrow[160];
			wrow[0] = '\0';
			nuwa_wifi_status_row(wrow, sizeof(wrow));
			if (wrow[0]) {
				logRingPush(wrow, strlen(wrow));
				logRingPush("\r\n", 2);
			}
		}
		if (1) {
			char btrow[192];
			btrow[0] = '\0';
			nuwa_bt_status_row(btrow, sizeof(btrow));
			if (btrow[0]) {
				logRingPush(btrow, strlen(btrow));
				logRingPush("\r\n", 2);
			}
		}
		if (&native_haptics_stats[0] != nullptr) {
			char hrow[160];
			snprintf(hrow, sizeof(hrow),
			         "HAPTICS st=%d id=%x/%x rev=%x taps=%d pulses=%d err=%d flt=%x",
			         static_cast<int>(native_haptics_stats[0]),
			         static_cast<unsigned>(native_haptics_stats[1]),
			         static_cast<unsigned>(native_haptics_stats[2]),
			         static_cast<unsigned>(native_haptics_stats[4]),
			         static_cast<int>(native_haptics_stats[6]),
			         static_cast<int>(native_haptics_stats[7]),
			         static_cast<int>(native_haptics_stats[8]),
			         static_cast<unsigned>((native_haptics_stats[5] >> 8) & 0xff));
			logRingPush(hrow, strlen(hrow));
			logRingPush("\r\n", 2);
		}
		if (&native_buttons_stats[0] != nullptr) {
			char brow[160];
			snprintf(brow, sizeof(brow),
			         "BTN st=%d irq=%d rep=%d mask=0x%x err=%d clr=%u/%u db=%u",
			         static_cast<int>(native_buttons_stats[0]),
			         static_cast<int>(native_buttons_stats[1]),
			         static_cast<int>(native_buttons_stats[2]),
			         static_cast<unsigned>(native_buttons_stats[3]),
			         static_cast<int>(native_buttons_stats[8]),
			         &nuwa_buttons_ext ? nuwa_buttons_ext[0] : 0u,
			         &nuwa_buttons_ext ? nuwa_buttons_ext[1] : 0u,
			         &nuwa_buttons_ext ? nuwa_buttons_ext[2] : 0u);
			logRingPush(brow, strlen(brow));
			logRingPush("\r\n", 2);
		}
		if (&nuwa_fts_row[0] != nullptr && nuwa_fts_row[0] != '\0') {
			logRingPush(nuwa_fts_row, strnlen(nuwa_fts_row, sizeof(nuwa_fts_row)));
			logRingPush("\r\n", 2);
		}
		if (1) {
			char hrow[288];
			snprintf(hrow, sizeof(hrow),
			         "HID  st=%u syn=%u/%u ev=%u/%u res=%x/%x tf=%u tc=%u thr=%u rec=%u/%u/%u/%u dp=%u poll=%u irq=%u cid=%04x wd=%u/%u tirq=%u/%u/%u/%u/%u ttw=%u/%u/%u\r\n",
			         __atomic_load_n(&nuwa_hid_stage, __ATOMIC_RELAXED),
			         __atomic_load_n(&nuwa_hid_rpt_ok, __ATOMIC_RELAXED),
			         __atomic_load_n(&nuwa_hid_rpt_err, __ATOMIC_RELAXED),
			         &native_hid_input_events ? native_hid_input_events[4] : 0u,
			         &native_hid_input_events ? native_hid_input_events[6] : 0u,
			         &native_hid_input_results ? static_cast<unsigned>(native_hid_input_results[4]) : 0u,
			         &native_hid_input_results ? static_cast<unsigned>(native_hid_input_results[6]) : 0u,
			         &native_touch_frames ? native_touch_frames : 0u,
			         &native_touch_contacts ? native_touch_contacts : 0u,
			         &native_touch_hid_reports ? native_touch_hid_reports : 0u,
			         &native_touch_irq_stats ? native_touch_irq_stats[0] : 0u,
			         &native_touch_irq_stats ? native_touch_irq_stats[1] : 0u,
			         &native_touch_irq_stats ? native_touch_irq_stats[2] : 0u,
			         &native_touch_irq_stats ? native_touch_irq_stats[3] : 0u,
			         (&nuwa_touch_disp_on != nullptr) ? nuwa_touch_disp_on() : 1u,
			         &native_touch_cost ? native_touch_cost[0] : 0u,
			         &nuwa_touch_diag ? nuwa_touch_diag[0] : 0u,
			         &nuwa_touch_diag ? nuwa_touch_diag[1] : 0u,
			         &nuwa_touch_diag ? nuwa_touch_diag[2] : 0u,
			         &nuwa_touch_diag ? nuwa_touch_diag[3] : 0u,
			         &nuwa_touch_irq_ext ? nuwa_touch_irq_ext[2] : 0u,
			         &nuwa_touch_irq_ext ? nuwa_touch_irq_ext[0] : 0u,
			         &nuwa_touch_irq_ext ? nuwa_touch_irq_ext[1] : 0u,
			         &nuwa_touch_irq_ext ? nuwa_touch_irq_ext[4] : 0u,
			         &nuwa_touch_irq_ext ? nuwa_touch_irq_ext[6] : 0u,
			         &native_touch_ttw ? native_touch_ttw[0] : 0u,
			         &native_touch_ttw ? native_touch_ttw[1] : 0u,
			         &native_touch_ttw ? native_touch_ttw[2] : 0u);
			logRingPush(hrow, strlen(hrow));
		}
		if (&native_flash_stats[0] != nullptr) {
			char frow[160];
			snprintf(frow, sizeof(frow),
			         "FLASH st=%d apid=%d own=%d id=%x on=%d ma=%d sts=%x err=%d",
			         static_cast<int>(native_flash_stats[0]),
			         static_cast<int>(native_flash_stats[1]),
			         static_cast<int>(native_flash_stats[2]),
			         static_cast<unsigned>(native_flash_stats[3]),
			         static_cast<int>(native_flash_stats[4]),
			         static_cast<int>(native_flash_stats[5]),
			         static_cast<unsigned>(native_flash_stats[6]),
			         static_cast<int>(native_flash_stats[7]));
			logRingPush(frow, strlen(frow));
			logRingPush("\r\n", 2);
		}
		if (1) {
			char arow[160];
			arow[0] = '\0';
			nuwa_charge_auth_status_row(arow, sizeof(arow));
			if (arow[0]) {
				logRingPush(arow, strlen(arow));
				logRingPush("\r\n", 2);
			}
		}
		if (&nuwa_ucsi_status_row) {
			char urow[224];
			urow[0] = '\0';
			nuwa_ucsi_status_row(urow, sizeof(urow));
			if (urow[0]) {
				logRingPush(urow, strlen(urow));
				logRingPush("\r\n", 2);
			}
		}
		if (&native_gpu_llcc[0] != nullptr) {
			char lrow[192];
			snprintf(lrow, sizeof(lrow),
			         "LLCC en=%u gpu=%u htw=%u rep=%u ver=0x%x banks=%u r0=0x%x r1=0x%x st=%x>%x/%x>%x fail=%u:0x%x:0x%x\r\n",
			         native_gpu_llcc[0], native_gpu_llcc[1], native_gpu_llcc[2], native_gpu_llcc[3],
			         native_gpu_llcc[4], native_gpu_llcc[5], native_gpu_llcc[6], native_gpu_llcc[7],
			         native_gpu_llcc[8], native_gpu_llcc[9], native_gpu_llcc[10], native_gpu_llcc[11],
			         native_gpu_llcc[12], native_gpu_llcc[13], native_gpu_llcc[14]);
			logRingPush(lrow, strlen(lrow));
		}
		if (&native_gpu_ifpc[0] != nullptr) {
			char irow[192];
			snprintf(irow, sizeof(irow),
			         "IFPC req=%u st=%u gx=0x%x off=%u on=%u fw=%u ret=%u fail=%u ito=%u reg=%u pr=%u/%u\r\n",
			         native_gpu_ifpc[0], native_gpu_ifpc[1], native_gpu_ifpc[2], native_gpu_ifpc[3],
			         native_gpu_ifpc[4], native_gpu_ifpc[5], native_gpu_ifpc[6], native_gpu_ifpc[7],
			         native_gpu_ifpc[8], native_gpu_ifpc[9], native_gpu_ifpc[10], native_gpu_ifpc[11]);
			logRingPush(irow, strlen(irow));
		}
		if (&native_cpuss_llcc[0] != nullptr) {
			char crow[192];
			snprintf(crow, sizeof(crow),
			         "CLLC mode=%u ver=0x%x banks=%u st=0x%x a1=0x%x bw=0x%x wr=0x%x already=%u act=%u fail=%u\r\n",
			         native_cpuss_llcc[0], native_cpuss_llcc[1], native_cpuss_llcc[2], native_cpuss_llcc[3],
			         native_cpuss_llcc[5], native_cpuss_llcc[6], native_cpuss_llcc[7], native_cpuss_llcc[8],
			         native_cpuss_llcc[9], native_cpuss_llcc[10]);
			logRingPush(crow, strlen(crow));
		}
		if (1) {
			char brow[192];
			brow[0] = '\0';
			nuwa_battery_diag_row(brow, sizeof(brow));
			if (brow[0]) {
				const size_t blen = strlen(brow);
				if (blen + 4u < sizeof(brow)) {
					snprintf(brow + blen, sizeof(brow) - blen, " pct=%d%% mv=%d ma=%d t=%d",
					         (int)native_battery_stats[1], (int)native_battery_stats[2],
					         (int)native_battery_stats[3], (int)native_battery_stats[4]);
				}
				logRingPush(brow, strlen(brow));
				logRingPush("\r\n", 2);
			}
			if (nuwa_chg_ctrl_row) {
				char chgrow[192];
				chgrow[0] = '\0';
				nuwa_chg_ctrl_row(chgrow, sizeof(chgrow));
				if (chgrow[0]) {
					logRingPush(chgrow, strlen(chgrow));
					logRingPush("\r\n", 2);
				}
			}
			char qrow[192];
			snprintf(qrow, sizeof(qrow), "QRTR st=%d rx=%d tx=%d lr=%d la=%d bad=%d un=%d svc=%.64s\r\n",
			         (int)native_qrtr_stats[0], (int)native_qrtr_stats[1], (int)native_qrtr_stats[4],
			         (int)native_qrtr_stats[6], (int)native_qrtr_stats[7],
			         (int)native_qrtr_stats[3], (int)native_qrtr_stats[12],
			         native_qrtr_text[0] ? native_qrtr_text : "-");
			logRingPush(qrow, strlen(qrow));
		}
		if (1) {
			char srow[160];
			srow[0] = '\0';
			nuwa_sleep_status_row(srow, sizeof(srow));
			if (srow[0]) {
				logRingPush(srow, strlen(srow));
				logRingPush("\r\n", 2);
			}
		}
		if (&nuwa_pon_reasons_text != nullptr) {
			char prow[128];
			prow[0] = '\0';
			nuwa_pon_reasons_text(prow, sizeof(prow));
			if (prow[0]) {
				logRingPush(prow, strlen(prow));
				logRingPush("\r\n", 2);
			}
		}
		if (1) {
			char vrow[224];
			vrow[0] = '\0';
			nuwa_video_status_row(vrow, sizeof(vrow));
			if (vrow[0]) {
				logRingPush(vrow, strlen(vrow));
				logRingPush("\r\n", 2);
			}
		}
		if (&nuwa_cam_status_row != nullptr) {
			char crow[256];
			crow[0] = '\0';
			nuwa_cam_status_row(crow, sizeof(crow));
			if (crow[0]) {
				logRingPush(crow, strlen(crow));
				logRingPush("\r\n", 2);
			}
		} else {
			logRingPush("CAM n/a\r\n", 9);
		}
		if (nuwa_baseband_status_row) {
			char bbrow[192] = {};
			nuwa_baseband_status_row(bbrow, sizeof(bbrow));
			if (bbrow[0]) {
				logRingPush(bbrow, strlen(bbrow));
				logRingPush("\r\n", 2);
			}
		} else {
			logRingPush("BB off\r\n", 8);
		}
		if (nuwa_acm_status_row) {
			char arow[96] = {};
			nuwa_acm_status_row(arow, sizeof(arow));
			if (arow[0]) {
				logRingPush(arow, strlen(arow));
				logRingPush("\r\n", 2);
			}
		}
		logRingPush("GPU_DIAG n/a\r\n", 14);
		{
			static constexpr uint64_t kTsensBase[3] = { 0x0c271000ULL, 0x0c272000ULL, 0x0c273000ULL };
			for (unsigned idx = 0; idx < 3u; ++idx) {
				if (!gTsensVa[idx]) {
					if (IODeviceMemory *m = IODeviceMemory::withRange(kTsensBase[idx], 0x1000u)) {
						gTsensMap[idx] = m->map(kIOMapAnywhere | kIOMapInhibitCache);
						m->release();
						if (gTsensMap[idx]) {
							gTsensVa[idx] = reinterpret_cast<volatile uint32_t *>(gTsensMap[idx]->getVirtualAddress());
						}
					}
				}
			}
			auto readMaxDeciC = [](volatile uint32_t *va, unsigned lo, unsigned hi) -> int32_t {
				if (!va) return -999;
				int32_t mx = -999;
				for (unsigned n = lo; n <= hi; ++n) {
					uint32_t v = va[(0x0a0u + 4u * n) / 4u];
					if (v & (1u << 21)) {
						int32_t t = static_cast<int32_t>(v & 0xfffu);
						if (t & 0x800) t |= ~0xfff;
						if (t > mx) mx = t;
					}
				}
				return mx;
			};
			int32_t cpuBig = readMaxDeciC(gTsensVa[0], 1u, 15u);
			int32_t cpuLit = readMaxDeciC(gTsensVa[1], 1u, 3u);
			int32_t cpuMax = (cpuBig > cpuLit) ? cpuBig : cpuLit;
			int32_t ddrT   = readMaxDeciC(gTsensVa[1], 9u, 9u);
			int32_t gpuMax = readMaxDeciC(gTsensVa[2], 1u, 8u);
			char trow[128];
			const unsigned cCap = (1)
			    ? __atomic_load_n(&nuwa_therm_cpu_cap_pct, __ATOMIC_RELAXED) : 100u;
			const unsigned gCap = (1)
			    ? __atomic_load_n(&nuwa_therm_gpu_max_lvl, __ATOMIC_RELAXED) : 8u;
			snprintf(trow, sizeof(trow),
			         "THERM cpu=%d.%dC gpu=%d.%dC ddr=%d.%dC cap=%u%%/L%u\r\n",
			         cpuMax / 10, (cpuMax >= 0 ? cpuMax : -cpuMax) % 10,
			         gpuMax / 10, (gpuMax >= 0 ? gpuMax : -gpuMax) % 10,
			         ddrT / 10, (ddrT >= 0 ? ddrT : -ddrT) % 10,
			         cCap, gCap);
			logRingPush(trow, strlen(trow));
		}
	}
	{
		if (&nuwa_aks_err_row) {
			char erow[320] = {};
			nuwa_aks_err_row(erow, sizeof(erow));
			if (erow[0]) logRingPush(erow, strlen(erow));
		}
	}
	{
		int32_t kbErr = -1;
		uint32_t aksDiag = (native_aks_keybag_diag_state ? native_aks_keybag_diag_state(&kbErr) :
		                    (native_aks_state_enabled && native_aks_state_enabled() ? 1u : 0u));
		char arow[112];
		snprintf(arow, sizeof(arow), "AES  rc=%d kat=%u reg=%u done=%u cx=%d/%d aks=%u\r\n",
		         (1 ? __atomic_load_n(&nuwa_aes_init_rc, __ATOMIC_RELAXED) : -99),
		         (1 ? __atomic_load_n(&native_aes_kat_status, __ATOMIC_RELAXED) : 0u),
		         (1 ? __atomic_load_n(&native_aes_registered, __ATOMIC_RELAXED) : 0u),
		         (1 ? __atomic_load_n(&native_aes_completed, __ATOMIC_RELAXED) : 0u),
		         -1,
		         -1,
		         aksDiag);
		logRingPush(arow, strlen(arow));
		{
			char brow[256] = {};
			nuwa_iokit_busy_row(brow, sizeof(brow));
			logRingPush(brow, strlen(brow));
		}
	}
	{
		char arow[128];
		int stg = -1;
		int sts = -1;
		uint32_t asc = 0u;
		snprintf(arow, sizeof(arow), "APPS staged=%d/%d appsync=%u\r\n", stg, sts, asc);
		logRingPush(arow, strlen(arow));
	}
	{
		char drow[220];
		uint32_t st = (1) ? native_data_persist_state : 0u;
		uint32_t hdr = (1) ? native_data_persist_header : 9u;
		uint32_t g0 = (1) ? native_data_persist_gpt : 0xffu;
		uint32_t g1 = (1) ? native_data_persist_gpt_after : 0xffu;
		uint32_t gib = (1) ? native_data_tier_gib : 0u;
		uint32_t bmus = (1) ? native_data_bitmap_us : 0u;
		int32_t rej = (1) ? nuwa_ram_block_reject : 0;
		uint64_t lba = (1) ? native_data_persist_first_lba : 0ULL;
		uint64_t pgs = (1) ? native_data_persist_pages : 0ULL;
		uint64_t pres = (1) ? native_data_persist_present : 0ULL;
		uint64_t ld = (1) ? native_data_persist_loaded : 0ULL;
		uint64_t wr = (1) ? native_data_persist_writes : 0ULL;
		uint64_t er = (1) ? native_data_persist_errors : 0ULL;
		const char *why = (1 && nuwa_data_persist_open_why) ? nuwa_data_persist_open_why : "-";
		snprintf(drow, sizeof(drow),
		         "DATA st=%u hdr=%u gpt=%x/%x gib=%u lba=%llx pgs=%llu pres=%llu ld=%llu wr=%llu er=%llu bm=%uus rej=%d why=%s\r\n",
		         st, hdr, g0, g1, gib, (unsigned long long)lba, (unsigned long long)pgs,
		         (unsigned long long)pres, (unsigned long long)ld, (unsigned long long)wr,
		         (unsigned long long)er, bmus, rej, why);
		logRingPush(drow, strlen(drow));
	}
	const char *ftr = "=== END STATUS ===\r\n";
	logRingPush(ftr, strlen(ftr));
}

static void handleBulkCmd(const char *cmd) {
	if (strcmp(cmd, "ping") == 0) {
		const char *r = "pong nuwa-usb-debug\r\n";
		logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "pwr") == 0) {
		uint64_t nowNs = 0ULL;
		absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
		char b[384];
		snprintf(b, sizeof(b), "PWR_TS ns=%llu\r\n", (unsigned long long)nowNs);
		logRingPush(b, strlen(b));
		const int32_t pct = native_battery_stats[1];
		const int32_t mv = native_battery_stats[2];
		const int32_t ma = native_battery_stats[3];
		const int32_t temp = native_battery_stats[4];
		const int64_t mw = ((int64_t)mv * (int64_t)ma) / 1000;
		const uint64_t ageMs = (&nuwa_battery_get_age_ms) ? nuwa_battery_get_age_ms() : 0ULL;
		snprintf(b, sizeof(b), "PWR_BAT pct=%d mv=%d ma=%d mw=%lld t=%d age_ms=%llu\r\n",
		         pct, mv, ma, (long long)mw, temp, (unsigned long long)ageMs);
		logRingPush(b, strlen(b));
		if (&nuwa_cpufreq_pwr_snapshot) {
			uint64_t cTot = 0ULL, band[3][4] = {}, busy[3] = {}, memT[3] = {}, l3T[3] = {};
			uint32_t curMhz[3] = {}, mTier = 0u, l3Mhz = 0u, sd[6] = {};
			nuwa_cpufreq_pwr_snapshot(&cTot, band, busy, memT, l3T, curMhz, &mTier, &l3Mhz, sd);
			snprintf(b, sizeof(b), "PWR_CPU tot_ns=%llu mhz=%u/%u/%u busy_ns=%llu/%llu/%llu sd=%u,%u,%u,%u,%u,%u\r\n",
			         (unsigned long long)cTot, curMhz[0], curMhz[1], curMhz[2],
			         (unsigned long long)busy[0], (unsigned long long)busy[1], (unsigned long long)busy[2],
			         sd[0], sd[1], sd[2], sd[3], sd[4], sd[5]);
			logRingPush(b, strlen(b));
			for (unsigned d = 0; d < 3; ++d) {
				snprintf(b, sizeof(b), "PWR_CPUB%u b=%llu/%llu/%llu/%llu\r\n", d,
				         (unsigned long long)band[d][0], (unsigned long long)band[d][1],
				         (unsigned long long)band[d][2], (unsigned long long)band[d][3]);
				logRingPush(b, strlen(b));
			}
			snprintf(b, sizeof(b), "PWR_MEM tier=%u l3_mhz=%u mem_ns=%llu/%llu/%llu l3_ns=%llu/%llu/%llu\r\n",
			         mTier, l3Mhz,
			         (unsigned long long)memT[0], (unsigned long long)memT[1], (unsigned long long)memT[2],
			         (unsigned long long)l3T[0], (unsigned long long)l3T[1], (unsigned long long)l3T[2]);
			logRingPush(b, strlen(b));
		}
		if (&nuwa_gpu_pwr_snapshot) {
			uint64_t gTot = 0ULL, gBusy = 0ULL, opp[9] = {}, ioff = 0ULL, ion = 0ULL;
			uint32_t gOpp = 0u, gBw = 0u;
			nuwa_gpu_pwr_snapshot(&gTot, &gBusy, opp, &ioff, &ion, &gOpp, &gBw);
			snprintf(b, sizeof(b), "PWR_GPU tot_ns=%llu busy_ns=%llu opp=%u bw=%u ifpc_off_ns=%llu ifpc_on_ns=%llu\r\n",
			         (unsigned long long)gTot, (unsigned long long)gBusy, gOpp, gBw,
			         (unsigned long long)ioff, (unsigned long long)ion);
			logRingPush(b, strlen(b));
			snprintf(b, sizeof(b), "PWR_GOPP o=%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu\r\n",
			         (unsigned long long)opp[0], (unsigned long long)opp[1], (unsigned long long)opp[2],
			         (unsigned long long)opp[3], (unsigned long long)opp[4], (unsigned long long)opp[5],
			         (unsigned long long)opp[6], (unsigned long long)opp[7], (unsigned long long)opp[8]);
			logRingPush(b, strlen(b));
		}
		if (&nuwa_panel_ltpo_snapshot) {
			uint64_t divNs[4] = {}; uint32_t curDiv = 1u, dbv = 0u;
			nuwa_panel_ltpo_snapshot(divNs, &curDiv, &dbv);
			snprintf(b, sizeof(b), "PWR_PANEL div=%u dbv=%u d_ns=%llu/%llu/%llu/%llu\r\n",
			         curDiv, dbv, (unsigned long long)divNs[0], (unsigned long long)divNs[1],
			         (unsigned long long)divNs[2], (unsigned long long)divNs[3]);
			logRingPush(b, strlen(b));
		}
		if (&armcpu_spi_count) {
			uint64_t tSum = 0ULL, sSum = 0ULL;
			for (unsigned c = 0; c < 8; ++c) {
				if (&armcpu_core_timer) tSum += armcpu_core_timer[c];
				if (&armcpu_core_sgi) sSum += armcpu_core_sgi[c];
			}
			snprintf(b, sizeof(b), "PWR_IRQ vb=%llu wifi=%llu vpu=%llu tlmm=%llu adsp=%llu ufs=%llu gpu=%llu bt=%llu btn=%llu tmr=%llu sgi=%llu\r\n",
			         (unsigned long long)armcpu_spi_count(115u), (unsigned long long)armcpu_spi_count(173u),
			         (unsigned long long)armcpu_spi_count(206u), (unsigned long long)armcpu_spi_count(240u),
			         (unsigned long long)armcpu_spi_count(261u), (unsigned long long)armcpu_spi_count(297u),
			         (unsigned long long)armcpu_spi_count(332u), (unsigned long long)armcpu_spi_count(493u),
			         (unsigned long long)armcpu_spi_count(513u),
			         (unsigned long long)tSum, (unsigned long long)sSum);
			logRingPush(b, strlen(b));
		}
		snprintf(b, sizeof(b), "PWR_VPU sess=%u frames_out=%u\r\n",
		         (&vt_host_sessions) ? __atomic_load_n(&vt_host_sessions, __ATOMIC_RELAXED) : 0u,
		         (&vt_host_frames_out) ? __atomic_load_n(&vt_host_frames_out, __ATOMIC_RELAXED) : 0u);
		logRingPush(b, strlen(b));
		logRingPush("PWR_END\r\n", 9);
	} else if (strcmp(cmd, "top-cpu") == 0) {
		__atomic_store_n(&gPendOp, kPendProcs, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "help") == 0) {
		const char *r = "cmds: ping|status|prof|stall <name>|dpu|panel|fps|fps-reset|gpu|wifi|adsp|spk|rtc|rtc-set|bl|tap|swipe|key|touch-recover|passcode-clear|boot-time|pid1-trace|sysctl-u32|netlog-sysctl-test|ufs-bench|ufs-wbench|snap|ls|cat|klog|crash|last-hang|prev-log|trace-start|trace-stop|trace-dump|reboot|fastboot\r\n";
		logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "prof") == 0) {
		uint64_t nowNs = 0ULL;
		absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
		char b[320];
		snprintf(b, sizeof(b), "PROF_TS ns=%llu\r\n", (unsigned long long)nowNs);
		logRingPush(b, strlen(b));
		const uint32_t ifpcReq = (&native_gpu_ifpc[0] != nullptr) ? __atomic_load_n(&native_gpu_ifpc[0], __ATOMIC_RELAXED) : 0u;
		const uint32_t ifpcSt = (&native_gpu_ifpc[1] != nullptr) ? __atomic_load_n(&native_gpu_ifpc[1], __ATOMIC_RELAXED) : 0u;
		const uint32_t fw0 = (&native_adreno_fence_wait[0] != nullptr) ? __atomic_load_n(&native_adreno_fence_wait[0], __ATOMIC_RELAXED) : 0u;
		const uint32_t fw1 = (&native_adreno_fence_wait[1] != nullptr) ? __atomic_load_n(&native_adreno_fence_wait[1], __ATOMIC_RELAXED) : 0u;
		const uint32_t fw2 = (&native_adreno_fence_wait[2] != nullptr) ? __atomic_load_n(&native_adreno_fence_wait[2], __ATOMIC_RELAXED) : 0u;
		const uint32_t fw3 = (&native_adreno_fence_wait[3] != nullptr) ? __atomic_load_n(&native_adreno_fence_wait[3], __ATOMIC_RELAXED) : 0u;
		const uint32_t gCap = __atomic_load_n(&nuwa_therm_gpu_max_lvl, __ATOMIC_RELAXED);
		uint64_t gTot = 0ULL, gBusy = 0ULL, opp[9] = {}, ioff = 0ULL, ion = 0ULL;
		uint32_t gOpp = 0u, gBw = 0u;
		if (&nuwa_gpu_pwr_snapshot) nuwa_gpu_pwr_snapshot(&gTot, &gBusy, opp, &ioff, &ion, &gOpp, &gBw);
		snprintf(b, sizeof(b), "PROF_GPU opp=%u bw=%u cap=%u ifpc=%u/%u fence=%u/%u/%u/%u busy_ns=%llu tot_ns=%llu\r\n",
		         gOpp, gBw, gCap, ifpcReq, ifpcSt, fw0, fw1, fw2, fw3,
		         (unsigned long long)gBusy, (unsigned long long)gTot);
		logRingPush(b, strlen(b));
		const uint32_t s10 = (&nuwa_wifi_scan_stats[0] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[0], __ATOMIC_RELAXED) : 0u;
		const uint32_t s86 = (&nuwa_wifi_scan_stats[1] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[1], __ATOMIC_RELAXED) : 0u;
		const uint32_t st3 = (&nuwa_wifi_scan_stats[2] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[2], __ATOMIC_RELAXED) : 0u;
		const uint32_t spc = (&nuwa_wifi_scan_stats[3] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[3], __ATOMIC_RELAXED) : 0u;
		const uint32_t sair = (&nuwa_wifi_scan_stats[4] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[4], __ATOMIC_RELAXED) : 0u;
		const uint32_t bgTh = (&nuwa_wifi_bg_scan_throttled != nullptr) ? __atomic_load_n(&nuwa_wifi_bg_scan_throttled, __ATOMIC_RELAXED) : 0u;
		const uint32_t stIgn = (&nuwa_wifi_scan_stale_ignored != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stale_ignored, __ATOMIC_RELAXED) : 0u;
		snprintf(b, sizeof(b), "PROF_WIFI s10=%u s86=%u t3=%u pc=%u air=%u bg_throt=%u stale_ign=%u\r\n",
		         s10, s86, st3, spc, sair, bgTh, stIgn);
		logRingPush(b, strlen(b));
		if (&nuwa_cpufreq_pwr_snapshot) {
			uint64_t cTot = 0ULL, band[3][4] = {}, busy[3] = {}, memT[3] = {}, l3T[3] = {};
			uint32_t curMhz[3] = {}, mTier = 0u, l3Mhz = 0u, sd[6] = {};
			nuwa_cpufreq_pwr_snapshot(&cTot, band, busy, memT, l3T, curMhz, &mTier, &l3Mhz, sd);
			snprintf(b, sizeof(b), "PROF_DDR mhz=%u/%u/%u mem_tier=%u l3_mhz=%u sd=%u,%u,%u,%u,%u,%u\r\n",
			         curMhz[0], curMhz[1], curMhz[2], mTier, l3Mhz,
			         sd[0], sd[1], sd[2], sd[3], sd[4], sd[5]);
			logRingPush(b, strlen(b));
		}
		snprintf(b, sizeof(b), "PROF_UFS dpu_st=%u\r\n",
		         __atomic_load_n(&native_ufs_dpu_state, __ATOMIC_RELAXED));
		logRingPush(b, strlen(b));
		if (&native_dpu9_ubwc_diag[0] != nullptr) {
			const int32_t um = (&native_dpu9_ubwc_mode != nullptr) ? __atomic_load_n(&native_dpu9_ubwc_mode, __ATOMIC_RELAXED) : 0;
			snprintf(b, sizeof(b), "PROF_UBWC mode=%d ready=%u flips=%u err=%u last=0x%x reg=%u hbb=%u\r\n",
			         (int)um,
			         __atomic_load_n(&native_dpu9_ubwc_diag[0], __ATOMIC_RELAXED),
			         __atomic_load_n(&native_dpu9_ubwc_diag[5], __ATOMIC_RELAXED),
			         __atomic_load_n(&native_dpu9_ubwc_diag[6], __ATOMIC_RELAXED),
			         __atomic_load_n(&native_dpu9_ubwc_diag[7], __ATOMIC_RELAXED),
			         __atomic_load_n(&native_dpu9_ubwc_diag[8], __ATOMIC_RELAXED),
			         __atomic_load_n(&native_dpu9_ubwc_diag[9], __ATOMIC_RELAXED));
			logRingPush(b, strlen(b));
		}
		if (&native_adreno_reclaim_diag[0] != nullptr) {
			snprintf(b, sizeof(b), "PROF_RECLAIM calls=%u trig=%u throt=%u last=%u\r\n",
			         __atomic_load_n(&native_adreno_reclaim_diag[0], __ATOMIC_RELAXED),
			         __atomic_load_n(&native_adreno_reclaim_diag[1], __ATOMIC_RELAXED),
			         __atomic_load_n(&native_adreno_reclaim_diag[2], __ATOMIC_RELAXED),
			         __atomic_load_n(&native_adreno_reclaim_diag[3], __ATOMIC_RELAXED));
			logRingPush(b, strlen(b));
		}
		logRingPush("PROF_END\r\n", 10);
	} else if (strncmp(cmd, "stall ", 6) == 0) {
		const char *arg = cmd + 6;
		while (*arg == ' ') ++arg;
		strlcpy(gPendStallTarget, arg, sizeof(gPendStallTarget));
		__atomic_store_n(&gPendOp, kPendStall, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "status") == 0) {
		dumpStatusToUsb();
	} else if (strcmp(cmd, "panel") == 0) {
		if (1) {
			const uint32_t teLive = nuwa_panel_measure_te_us();
			const uint32_t vReg = nuwa_panel_read_vsync_reg();
			uint32_t pMode = 0, pPeak = 0, pSw = 0, teB = 0, teA = 0, vBase = 0, vCur = 0, pDbv = 0;
			int32_t pRc = 0;
			nuwa_panel_get_stats(&pMode, &pPeak, &pSw, &teB, &teA, &vBase, &vCur, &pDbv, &pRc);
			char prow[224];
			snprintf(prow, sizeof(prow),
			         "PANEL mode=%u peak=%uHz sw=%u te_live=%uus te_init=%u->%uus vsync=%08x->%08x vreg=%08x dbv=%u/328 rc=%d\r\n",
			         pMode, pPeak, pSw, teLive, teB, teA, vBase, vCur, vReg, pDbv, pRc);
			logRingPush(prow, strlen(prow));
			if (&nuwa_backlight_get_ramp_stats) {
				uint32_t rW = 0, rS = 0, rSk = 0, rLs = 0;
				nuwa_backlight_get_ramp_stats(&rW, &rS, &rSk, &rLs);
				char rmp[96];
				snprintf(rmp, sizeof(rmp), "RAMP wake=%u sleep=%u skip=%u last=%u\r\n", rW, rS, rSk, rLs);
				logRingPush(rmp, strlen(rmp));
			}
			uint32_t dr[7] = {}, tr[9] = {};
			nuwa_panel_get_regs(dr, tr);
			char rrow[224];
			uint32_t wrP = 0, wrA = 0, rdP = 0, vInit = 0;
			nuwa_panel_measure_timing(&wrP, &wrA, &rdP, &vInit);
			const uint32_t busyUs = nuwa_panel_measure_dsi_busy_us();
			snprintf(rrow, sizeof(rrow),
			         "DSI0 ctrl=%x st=%x dma=%x trig=%x int=%x tpg=%x sch=%x busy=%uus\r\n"
			         "TE   sel=%x en=%x vs=%x h=%x thr=%x pos=%x ic=%x ln=%x au=%x vi=%x wr=%u/%uus rd=%uus\r\n",
			         dr[0], dr[1], dr[2], dr[3], dr[4], dr[5], dr[6], busyUs,
			         tr[0], tr[1], tr[2], tr[3], tr[4], tr[5], tr[6], tr[7], tr[8], vInit, wrP, wrA, rdP);
			logRingPush(rrow, strlen(rrow));
			uint32_t cc[12] = {};
			nuwa_panel_get_dispcc(cc);
			const uint32_t p0khz = uint32_t((19200ull * ((uint64_t(cc[7] & 0xffffu) << 16) + (cc[8] & 0xffffu))) >> 16);
			const uint32_t p1khz = uint32_t((19200ull * ((uint64_t(cc[10] & 0xffffu) << 16) + (cc[11] & 0xffffu))) >> 16);
			const uint32_t src = (cc[1] >> 8) & 7u;
			const uint32_t hdiv = cc[1] & 0x1fu;
			const uint32_t skhz = (src == 0u) ? 19200u : (src == 1u ? p0khz : (src == 4u ? p1khz : 0u));
			const uint32_t mkhz = skhz ? uint32_t((uint64_t(skhz) * 2ull) / uint64_t(hdiv + 1u)) : 0u;
			char crow[224];
			snprintf(crow, sizeof(crow),
			         "CLK  cmd=%x cfg=%x src=%u hdiv=%u mdp=%uMHz cbcr=%x/%x/%x p0=%x/%x/%uMHz p1=%x/%uMHz\r\n",
			         cc[0], cc[1], src, hdiv, mkhz / 1000u, cc[2], cc[3], cc[4],
			         cc[5], cc[6], p0khz / 1000u, cc[9], p1khz / 1000u);
			logRingPush(crow, strlen(crow));
			uint32_t phy[12] = {}, vig[12] = {};
			nuwa_panel_get_phy_vig(phy, vig);
			const uint32_t dec = phy[7] & 0xffu;
			const uint32_t frac = (phy[8] & 0xffu) | ((phy[9] & 0xffu) << 8) | ((phy[10] & 0x3u) << 16);
			const uint32_t vcoMhz = uint32_t((19200ull * 2ull * ((uint64_t(dec) << 18) + frac)) >> 18) / 1000u;
			const uint32_t outDiv = 1u << (phy[11] & 0x3u);
			const uint32_t bitDiv = (phy[5] & 0xfu) ? (phy[5] & 0xfu) : 1u;
			const uint32_t bitMhz = vcoMhz / (outDiv * bitDiv);
			char prow2[256];
			snprintf(prow2, sizeof(prow2),
			         "PHY  pclk=%x byte=%x bdiv=%x c0=%x c1=%x dec=%u frac=%x odiv=%u vco=%uMHz bit=%uMbps\r\n"
			         "VIG0 d=%x s=%x q=%x cr=%x/%x cdp=%x | VIG1 d=%x s=%x q=%x cr=%x/%x cdp=%x\r\n",
			         phy[1], phy[3], phy[4], phy[5], phy[6], dec, frac, outDiv, vcoMhz, bitMhz,
			         vig[0], vig[1], vig[2], vig[3], vig[4], vig[5],
			         vig[6], vig[7], vig[8], vig[9], vig[10], vig[11]);
			logRingPush(prow2, strlen(prow2));
		} else {
			const char *r = "PANEL unavailable\r\n";
			logRingPush(r, strlen(r));
		}
	} else if (strncmp(cmd, "panel-hz ", 9) == 0) {
		uint32_t m = 0;
		for (const char *p = cmd + 9; *p >= '0' && *p <= '9'; ++p) m = m * 10u + uint32_t(*p - '0');
		const int rc = nuwa_panel_set_mode(m);
		IOSleep(50);
		const uint32_t teLive = nuwa_panel_measure_te_us();
		const uint32_t vReg = nuwa_panel_read_vsync_reg();
		char prow[160];
		snprintf(prow, sizeof(prow), "OK panel-hz %u rc=%d te_live=%uus vreg=%08x\r\n", m, rc, teLive, vReg);
		logRingPush(prow, strlen(prow));
	} else if (strncmp(cmd, "te-vsync ", 9) == 0) {
		uint32_t cnt = 0;
		for (const char *p = cmd + 9; *p >= '0' && *p <= '9'; ++p) cnt = cnt * 10u + uint32_t(*p - '0');
		const int rc = nuwa_panel_set_vsync_count(cnt);
		IOSleep(60);
		uint32_t wrP = 0, wrA = 0, rdP = 0, vInit = 0;
		nuwa_panel_measure_timing(&wrP, &wrA, &rdP, &vInit);
		const uint32_t vReg = nuwa_panel_read_vsync_reg();
		char prow[160];
		snprintf(prow, sizeof(prow), "OK te-vsync %u rc=%d vreg=%08x wr=%u/%uus rd=%uus\r\n", cnt, rc, vReg, wrP, wrA, rdP);
		logRingPush(prow, strlen(prow));
	} else if (strncmp(cmd, "mdp-cfg ", 8) == 0) {
		const char *p = cmd + 8;
		uint32_t src = 0, hdiv = 0, estKhz = 0;
		while (*p >= '0' && *p <= '9') src = src * 10u + uint32_t(*p++ - '0');
		while (*p == ' ') ++p;
		while (*p >= '0' && *p <= '9') hdiv = hdiv * 10u + uint32_t(*p++ - '0');
		const int rc = nuwa_panel_set_mdp_cfg(src, hdiv, &estKhz);
		IOSleep(60);
		uint32_t wrP = 0, wrA = 0, rdP = 0, vInit = 0;
		nuwa_panel_measure_timing(&wrP, &wrA, &rdP, &vInit);
		const uint32_t busyUs = nuwa_panel_measure_dsi_busy_us();
		char prow[180];
		snprintf(prow, sizeof(prow), "OK mdp-cfg %u/%u rc=%d est=%uMHz wr=%u/%uus busy=%uus rd=%uus\r\n",
		         src, hdiv, rc, estKhz / 1000u, wrP, wrA, busyUs, rdP);
		logRingPush(prow, strlen(prow));
	} else if (strncmp(cmd, "vig-qos ", 8) == 0) {
		uint32_t mode = 0;
		for (const char *p = cmd + 8; *p >= '0' && *p <= '9'; ++p) mode = mode * 10u + uint32_t(*p - '0');
		const int rc = nuwa_panel_set_vig_qos(mode);
		IOSleep(60);
		uint32_t wrP = 0, wrA = 0, rdP = 0, vInit = 0;
		nuwa_panel_measure_timing(&wrP, &wrA, &rdP, &vInit);
		const uint32_t busyUs = nuwa_panel_measure_dsi_busy_us();
		char prow[160];
		snprintf(prow, sizeof(prow), "OK vig-qos %u rc=%d wr=%u/%uus busy=%uus rd=%uus\r\n",
		         mode, rc, wrP, wrA, busyUs, rdP);
		logRingPush(prow, strlen(prow));
	} else if (strcmp(cmd, "dpu") == 0) {
		char row[288];
		const uint32_t dirCnt = static_cast<unsigned>(native_legacy_direct[0]);
		const uint32_t latMax = static_cast<unsigned>(native_legacy_direct[4]);
		const uint32_t latAvg = dirCnt ? static_cast<unsigned>(native_legacy_direct[5] / dirCnt) : 0u;
		snprintf(row, sizeof(row),
		         "DPU  off=%ux%u/%u wp=%d/%d au=%d/%d map=%u/%u lat_us=%u ll=%u/%uus str=%x slen=%u sfmt=%08x/%u sc=%x/%u/%u/%u\r\n",
		         0u, 0u, 0u, 0, -1,
		         (1 ? __atomic_load_n(&nuwa_audio_stage, __ATOMIC_RELAXED) : 0),
		         (1 ? __atomic_load_n(&nuwa_audio_status, __ATOMIC_RELAXED) : -1),
		         static_cast<unsigned>(native_legacy_direct[1]),
		         static_cast<unsigned>(native_legacy_direct[6]),
		         static_cast<unsigned>(native_legacy_direct[11]),
		         latMax, latAvg,
		         (gMdpVa ? gMdpVa[0x4024 / 4] : 0u),
		         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[2]) : 0u),
		         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[0]) : 0u),
		         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[1]) : 0u),
		         static_cast<unsigned>(native_legacy_direct[24]),
		         static_cast<unsigned>(native_legacy_direct[25]),
		         static_cast<unsigned>(native_legacy_direct[26]),
		         static_cast<unsigned>(native_legacy_direct[27]));
		logRingPush(row, strlen(row));
		char srow[256];
		snprintf(srow, sizeof(srow),
		         "SWAP ok=%u rej=%u r=%u sm=%x m=%x/%x/%x r0=%u,%u,%u,%u r1=%u,%u,%u,%u opt=%x/%x/%x surf=%llux%llu fmt=%08x pl=%u str=%llu nl=%u->%u\r\n",
		         0u, 0u, 0u,
		         0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
		         0ULL, 0ULL, 0u, 0u, 0ULL, 0u, 0u);
		logRingPush(srow, strlen(srow));
	} else if (strcmp(cmd, "fps") == 0) {
		const uint32_t f10 = __atomic_load_n(&gDispFpsX10, __ATOMIC_RELAXED);
		const uint32_t pk10 = __atomic_load_n(&gPeakFpsX10, __ATOMIC_RELAXED);
		const uint32_t avg10 = __atomic_load_n(&gAvgFpsX10, __ATOMIC_RELAXED);
		const uint32_t low10 = __atomic_load_n(&gLow1FpsX10, __ATOMIC_RELAXED);
		char row[160];
		snprintf(row, sizeof(row), "FPS cur=%u.%u pk=%u.%u avg=%u.%u low1=%u.%u flips=%u w8=%u\r\n",
		         f10 / 10u, f10 % 10u, pk10 / 10u, pk10 % 10u,
		         avg10 / 10u, avg10 % 10u, low10 / 10u, low10 % 10u,
		         __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED),
		         static_cast<unsigned>(native_legacy_direct[8]));
		logRingPush(row, strlen(row));
	} else if (strcmp(cmd, "fps-reset") == 0) {
		__atomic_store_n(&gPeakFpsX10, 0u, __ATOMIC_RELAXED);
		__atomic_store_n(&gPeakDirFpsX10, 0u, __ATOMIC_RELAXED);
		__atomic_store_n(&gAvgFpsX10, 0u, __ATOMIC_RELAXED);
		__atomic_store_n(&gLow1FpsX10, 0u, __ATOMIC_RELAXED);
		__atomic_fetch_add(&gFpsResetSeq, 1u, __ATOMIC_RELEASE);
		const char *r = "OK fps-reset\r\n";
		logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "gpu") == 0) {
		char row[160];
		snprintf(row, sizeof(row), "GPU cp_ap=%x/%x/%x/%x b=%u,%u,%u,%u\r\n",
		         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[0]) : 0u),
		         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[1]) : 0u),
		         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[2]) : 0u),
		         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[3]) : 0u),
		         (&native_adreno_fence_wait[0] != nullptr ? static_cast<unsigned>(native_adreno_fence_wait[0]) : 0u),
		         (&native_adreno_fence_wait[0] != nullptr ? static_cast<unsigned>(native_adreno_fence_wait[1]) : 0u),
		         (&native_adreno_fence_wait[0] != nullptr ? static_cast<unsigned>(native_adreno_fence_wait[2]) : 0u),
		         (&native_adreno_fence_wait[0] != nullptr ? static_cast<unsigned>(native_adreno_fence_wait[3]) : 0u));
		logRingPush(row, strlen(row));
	} else if (strcmp(cmd, "wifi") == 0) {
		char wrow[300] = {};
		if (1) nuwa_wifi_status_row(wrow, sizeof(wrow));
		logRingPush(wrow[0] ? wrow : "WIFI unavailable", wrow[0] ? strlen(wrow) : 16u);
		logRingPush("\r\n", 2);
		char prow[280];
		const uint32_t aks = (&native_aks_opens != nullptr) ? __atomic_load_n(&native_aks_opens, __ATOMIC_RELAXED) : 0u;
		const uint32_t aksc = (&native_aks_calls != nullptr) ? __atomic_load_n(&native_aks_calls, __ATOMIC_RELAXED) : 0u;
		const uint32_t m86c = (&nuwa_wifi_aj_stats[0] != nullptr) ? __atomic_load_n(&nuwa_wifi_aj_stats[0], __ATOMIC_RELAXED) : 0u;
		const uint32_t m86e = (&nuwa_wifi_aj_stats[1] != nullptr) ? __atomic_load_n(&nuwa_wifi_aj_stats[1], __ATOMIC_RELAXED) : 0u;
		const uint32_t ac   = (&nuwa_wifi_aj_stats[2] != nullptr) ? __atomic_load_n(&nuwa_wifi_aj_stats[2], __ATOMIC_RELAXED) : 0u;
		const uint32_t ae   = (&nuwa_wifi_aj_stats[3] != nullptr) ? __atomic_load_n(&nuwa_wifi_aj_stats[3], __ATOMIC_RELAXED) : 0u;
		const uint32_t ar   = (&nuwa_wifi_aj_stats[4] != nullptr) ? __atomic_load_n(&nuwa_wifi_aj_stats[4], __ATOMIC_RELAXED) : 0u;
		const uint32_t pe   = (&nuwa_wifi_aj_stats[5] != nullptr) ? __atomic_load_n(&nuwa_wifi_aj_stats[5], __ATOMIC_RELAXED) : 0u;
		const uint32_t s10  = (&nuwa_wifi_scan_stats[0] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[0], __ATOMIC_RELAXED) : 0u;
		const uint32_t s86  = (&nuwa_wifi_scan_stats[1] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[1], __ATOMIC_RELAXED) : 0u;
		const uint32_t st3  = (&nuwa_wifi_scan_stats[2] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[2], __ATOMIC_RELAXED) : 0u;
		const uint32_t spc  = (&nuwa_wifi_scan_stats[3] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[3], __ATOMIC_RELAXED) : 0u;
		const uint32_t sair = (&nuwa_wifi_scan_stats[4] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[4], __ATOMIC_RELAXED) : 0u;
		const uint32_t sr11 = (&nuwa_wifi_scan_stats[5] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[5], __ATOMIC_RELAXED) : 0u;
		const uint32_t spid = (&nuwa_wifi_scan_stats[6] != nullptr) ? __atomic_load_n(&nuwa_wifi_scan_stats[6], __ATOMIC_RELAXED) : 0u;
		const int64_t known27 = probeFileSize("/private/var/preferences/SystemConfiguration/com.apple.wifi-networks.plist");
		const int64_t known = (known27 >= 0) ? known27 : probeFileSize("/private/var/preferences/com.apple.wifi.known-networks.plist");
		snprintf(prow, sizeof(prow),
		         "WIFIP known=%lld scwifi=%lld kc=%lld aks=%u/%u aj=m86:%u/%u assoc:%u/%u/%u pwr_ev:%u sc=%u/%u/t3:%u/pc:%u/air:%u/r11:%u/p:%u\r\n",
		         static_cast<long long>(known),
		         static_cast<long long>(probeFileSize("/private/var/preferences/SystemConfiguration/com.apple.wifi.plist")),
		         static_cast<long long>(probeFileSize("/private/var/Keychains/keychain-2.db")),
		         aks, aksc, m86c, m86e, ac, ae, ar, pe, s10, s86, st3, spc, sair, sr11, spid);
		logRingPush(prow, strlen(prow));
		if (&nuwa_wifi_traffic_row != nullptr) {
			char trow[192] = {};
			nuwa_wifi_traffic_row(trow, sizeof(trow));
			if (trow[0]) { logRingPush(trow, strlen(trow)); logRingPush("\r\n", 2); }
		}
	} else if (strcmp(cmd, "wifi-log") == 0) {
		static char wlog[4096];
		wlog[0] = '\0';
		if (&nuwa_wifi_dump_notes != nullptr) nuwa_wifi_dump_notes(wlog, sizeof(wlog), 48u);
		logRingPush(wlog[0] ? wlog : "WIFI_LOG unavailable\r\n", wlog[0] ? strlen(wlog) : 22u);
	} else if (strcmp(cmd, "wifi-scan") == 0) {
		static char sbuf[1536];
		sbuf[0] = '\0';
		if (1) nuwa_wifi_scan_now(sbuf, sizeof(sbuf));
		logRingPush(sbuf[0] ? sbuf : "WIFI_SCAN_NOW unavailable\r\n", sbuf[0] ? strlen(sbuf) : 27u);
	} else if (strcmp(cmd, "adsp") == 0) {
		char arow[200] = {};
		if (1) nuwa_adsp_status_row(arow, sizeof(arow));
		logRingPush(arow[0] ? arow : "ADSP unavailable", arow[0] ? strlen(arow) : 16u);
		logRingPush("\r\n", 2);
		if (&nuwa_sensor_frpc_trace[0] != nullptr) {
			logRingPush("FRPC_TRACE: ", 12);
			const size_t tlen = strnlen(nuwa_sensor_frpc_trace, sizeof(nuwa_sensor_frpc_trace));
			logRingPush(tlen ? nuwa_sensor_frpc_trace : "(empty)", tlen ? tlen : 7u);
			logRingPush("\r\n", 2);
		}
	} else if (strcmp(cmd, "spk") == 0) {
		char srow[160] = {};
		if (1) nuwa_speaker_status_row(srow, sizeof(srow));
		logRingPush(srow[0] ? srow : "SPK unavailable", srow[0] ? strlen(srow) : 15u);
		logRingPush("\r\n", 2);
	} else if (strcmp(cmd, "haptics") == 0) {
		int rc = (1) ? nuwa_haptics_tap(500u) : -19;
		IOSleep(80);
		char hrow[192];
		snprintf(hrow, sizeof(hrow),
		         "HAPTICS tap_rc=%d st=%d id=%x/%x rev=%x taps=%d pulses=%d err=%d flt=%x\r\n",
		         rc,
		         (&native_haptics_stats[0] != nullptr) ? static_cast<int>(native_haptics_stats[0]) : -99,
		         (&native_haptics_stats[0] != nullptr) ? static_cast<unsigned>(native_haptics_stats[1]) : 0u,
		         (&native_haptics_stats[0] != nullptr) ? static_cast<unsigned>(native_haptics_stats[2]) : 0u,
		         (&native_haptics_stats[0] != nullptr) ? static_cast<unsigned>(native_haptics_stats[4]) : 0u,
		         (&native_haptics_stats[0] != nullptr) ? static_cast<int>(native_haptics_stats[6]) : 0,
		         (&native_haptics_stats[0] != nullptr) ? static_cast<int>(native_haptics_stats[7]) : 0,
		         (&native_haptics_stats[0] != nullptr) ? static_cast<int>(native_haptics_stats[8]) : 0,
		         (&native_haptics_stats[0] != nullptr) ? static_cast<unsigned>((native_haptics_stats[5] >> 8) & 0xff) : 0u);
		logRingPush(hrow, strlen(hrow));
	} else if (strcmp(cmd, "bt") == 0) {
		char btrow[224] = {};
		if (1) nuwa_bt_status_row(btrow, sizeof(btrow));
		logRingPush(btrow[0] ? btrow : "BT unavailable", btrow[0] ? strlen(btrow) : 14u);
		logRingPush("\r\n", 2);
	} else if (strcmp(cmd, "flash") == 0) {
		int rc = (1) ? nuwa_flash_pulse_safe(60u, 120u) : -19;
		char frow[180];
		snprintf(frow, sizeof(frow),
		         "FLASH pulse_rc=%d st=%d apid=%d own=%d id=%x on=%d ma=%d sts=%x err=%d\r\n",
		         rc,
		         (&native_flash_stats[0] != nullptr) ? static_cast<int>(native_flash_stats[0]) : -99,
		         (&native_flash_stats[0] != nullptr) ? static_cast<int>(native_flash_stats[1]) : -1,
		         (&native_flash_stats[0] != nullptr) ? static_cast<int>(native_flash_stats[2]) : -1,
		         (&native_flash_stats[0] != nullptr) ? static_cast<unsigned>(native_flash_stats[3]) : 0u,
		         (&native_flash_stats[0] != nullptr) ? static_cast<int>(native_flash_stats[4]) : 0,
		         (&native_flash_stats[0] != nullptr) ? static_cast<int>(native_flash_stats[5]) : 0,
		         (&native_flash_stats[0] != nullptr) ? static_cast<unsigned>(native_flash_stats[6]) : 0u,
		         (&native_flash_stats[0] != nullptr) ? static_cast<int>(native_flash_stats[7]) : 0);
		logRingPush(frow, strlen(frow));
	} else if (strcmp(cmd, "auth") == 0) {
		char arow[180] = {};
		if (1) nuwa_charge_auth_status_row(arow, sizeof(arow));
		logRingPush(arow[0] ? arow : "AUTH unavailable", arow[0] ? strlen(arow) : 16u);
		logRingPush("\r\n", 2);
	} else if (strcmp(cmd, "sleep") == 0) {
		char srow[180] = {};
		if (1) nuwa_sleep_status_row(srow, sizeof(srow));
		logRingPush(srow[0] ? srow : "SLEEP unavailable", srow[0] ? strlen(srow) : 17u);
		logRingPush("\r\n", 2);
	} else if (strcmp(cmd, "gnss start") == 0 || strcmp(cmd, "gnss stop") == 0) {
		const int st = (strcmp(cmd, "gnss start") == 0) ? 1 : 0;
		const int grc = (&nuwa_bb_gnss_ctl != nullptr) ? nuwa_bb_gnss_ctl(st) : -19;
		char grow[96];
		snprintf(grow, sizeof(grow), "GNSS %s rc=%d\r\n", st ? "start" : "stop", grc);
		logRingPush(grow, strlen(grow));
	} else if (strcmp(cmd, "gnss status") == 0 || strcmp(cmd, "gnss") == 0) {
		char grow[200] = {};
		if (&nuwa_bb_gnss_status != nullptr) nuwa_bb_gnss_status(grow, sizeof(grow));
		logRingPush(grow[0] ? grow : "GNSS unavailable", grow[0] ? strlen(grow) : 16u);
		logRingPush("\r\n", 2);
	} else if (strcmp(cmd, "cam probe") == 0) {
		char crow[200] = {};
		if (&nuwa_cam_imx989_probe_text != nullptr) nuwa_cam_imx989_probe_text(crow, sizeof(crow));
		logRingPush(crow[0] ? crow : "CAM probe unavailable", crow[0] ? strlen(crow) : 21u);
		logRingPush("\r\n", 2);
	} else if (strcmp(cmd, "vpu") == 0) {
		if (1) {
			char vbuf[1536] = {};
			nuwa_video_diag_dump(vbuf, sizeof(vbuf));
			logRingPush(vbuf[0] ? vbuf : "VPU unavailable\r\n", vbuf[0] ? strlen(vbuf) : 17u);
		} else {
			char vrow[224] = {};
			if (1) nuwa_video_status_row(vrow, sizeof(vrow));
			logRingPush(vrow[0] ? vrow : "VPU unavailable", vrow[0] ? strlen(vrow) : 15u);
			logRingPush("\r\n", 2);
		}
	} else if (strcmp(cmd, "mic-test") == 0) {
		uint32_t frames = 0, periods = 0, nz = 0;
		int32_t peak = 0;
		int rc = (1) ? nuwa_adsp_mic_test(400u, &frames, &periods, &nz, &peak) : -19;
		char mrow[160];
		snprintf(mrow, sizeof(mrow), "MIC_TEST rc=%d frames=%u periods=%u nz=%u peak=%d\r\n",
		         rc, static_cast<unsigned>(frames), static_cast<unsigned>(periods),
		         static_cast<unsigned>(nz), static_cast<int>(peak));
		logRingPush(mrow, strlen(mrow));
	} else if (strcmp(cmd, "rtc") == 0) {
		clock_sec_t curSec = 0;
		clock_usec_t curUsec = 0;
		clock_get_calendar_microtime(&curSec, &curUsec);
		int64_t off = 0;
		uint32_t rest = 0, saves = 0, errs = 0;
		if (1) nuwa_rtc_persist_stats(&off, &rest, &saves, &errs);
		char row[192];
		snprintf(row, sizeof(row), "RTC wall=%llu raw=%u st=%d offset=%lld restored=%u saves=%u errs=%u\r\n",
		         static_cast<unsigned long long>(curSec),
		         (1 ? __atomic_load_n(&nuwa_rtc_raw, __ATOMIC_RELAXED) : 0u),
		         (1 ? __atomic_load_n(&nuwa_rtc_status, __ATOMIC_RELAXED) : -9),
		         static_cast<long long>(off),
		         static_cast<unsigned>(rest),
		         static_cast<unsigned>(saves),
		         static_cast<unsigned>(errs));
		logRingPush(row, strlen(row));
	} else if (strncmp(cmd, "rtc-set ", 8) == 0) {
		uint64_t secs = 0;
		for (const char *p = cmd + 8; *p >= '0' && *p <= '9'; ++p) {
			secs = secs * 10ULL + static_cast<uint64_t>(*p - '0');
		}
		if (secs > 1577836800ULL && secs < 4102444800ULL) {
			clock_set_calendar_microtime(static_cast<clock_sec_t>(secs), 0);
			char row[64];
			snprintf(row, sizeof(row), "OK rtc-set=%llu\r\n", static_cast<unsigned long long>(secs));
			logRingPush(row, strlen(row));
		} else {
			const char *r = "ERR rtc-set range (1577836801..4102444799)\r\n";
			logRingPush(r, strlen(r));
		}
	} else if (strncmp(cmd, "tap ", 4) == 0) {
		int32_t x = 0, y = 0, ms = 50;
		const char *p = cmd + 4;
		auto parseI = [](const char *&s, int32_t &out) -> bool {
			while (*s == ' ') ++s;
			if (!(*s >= '0' && *s <= '9') && *s != '-') return false;
			bool neg = (*s == '-'); if (neg) ++s;
			int32_t v = 0;
			while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); ++s; }
			out = neg ? -v : v;
			return true;
		};
		if (parseI(p, x) && parseI(p, y)) {
			(void)parseI(p, ms);
			if (ms < 10) ms = 10; else if (ms > 2000) ms = 2000;
			if (1 && __atomic_load_n(&nuwa_hid_stage, __ATOMIC_ACQUIRE) == 5u &&
			    1) {
				uint16_t hx = 0, hy = 0;
				nuwa_hid_clamp_scale(x, y, &hx, &hy);
				uint64_t nowNs = 0;
				absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
				gInject = {1u, 0u, x, y, x, y, nowNs, static_cast<uint64_t>(ms) * 1000000ULL, nowNs, hx, hy};
				(void)nuwa_hid_send_1finger(true, hx, hy, 1u, 1u);
				char r[80]; snprintf(r, sizeof(r), "OK tap %d,%d %dms\r\n", x, y, ms); logRingPush(r, strlen(r));
			} else {
				const char *e = "ERR hid not ready\r\n"; logRingPush(e, strlen(e));
			}
		} else {
			const char *e = "ERR usage: tap <x> <y> [ms]\r\n"; logRingPush(e, strlen(e));
		}
	} else if (strncmp(cmd, "swipe ", 6) == 0) {
		int32_t x1 = 0, y1 = 0, x2 = 0, y2 = 0, ms = 300;
		const char *p = cmd + 6;
		auto parseI = [](const char *&s, int32_t &out) -> bool {
			while (*s == ' ') ++s;
			if (!(*s >= '0' && *s <= '9') && *s != '-') return false;
			bool neg = (*s == '-'); if (neg) ++s;
			int32_t v = 0;
			while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); ++s; }
			out = neg ? -v : v;
			return true;
		};
		if (parseI(p, x1) && parseI(p, y1) && parseI(p, x2) && parseI(p, y2)) {
			(void)parseI(p, ms);
			if (ms < 40) ms = 40; else if (ms > 3000) ms = 3000;
			if (1 && __atomic_load_n(&nuwa_hid_stage, __ATOMIC_ACQUIRE) == 5u &&
			    1) {
				uint16_t hx = 0, hy = 0;
				nuwa_hid_clamp_scale(x1, y1, &hx, &hy);
				uint64_t nowNs = 0;
				absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
				gInject = {1u, 0u, x1, y1, x2, y2, nowNs, static_cast<uint64_t>(ms) * 1000000ULL, nowNs, hx, hy};
				(void)nuwa_hid_send_1finger(true, hx, hy, 1u, 1u);
				char r[96]; snprintf(r, sizeof(r), "OK swipe %d,%d->%d,%d %dms\r\n", x1, y1, x2, y2, ms); logRingPush(r, strlen(r));
			} else {
				const char *e = "ERR hid not ready\r\n"; logRingPush(e, strlen(e));
			}
		} else {
			const char *e = "ERR usage: swipe <x1> <y1> <x2> <y2> [ms]\r\n"; logRingPush(e, strlen(e));
		}
	} else if (strncmp(cmd, "key ", 4) == 0) {
		uint8_t mask = 0;
		const char *p = cmd + 4;
		if (strncmp(p, "power", 5) == 0) { mask = 0x02u; p += 5; }
		else if (strncmp(p, "volup", 5) == 0) { mask = 0x04u; p += 5; }
		else if (strncmp(p, "voldown", 7) == 0) { mask = 0x08u; p += 7; }
		else if (strncmp(p, "home", 4) == 0) { mask = 0x01u; p += 4; }
		int32_t ms = 100;
		while (*p == ' ') ++p;
		if (*p >= '0' && *p <= '9') {
			ms = 0;
			while (*p >= '0' && *p <= '9') { ms = ms * 10 + (*p - '0'); ++p; }
		}
		if (ms < 20) ms = 20; else if (ms > 2000) ms = 2000;
		if (mask && __atomic_load_n(&nuwa_hid_stage, __ATOMIC_ACQUIRE) == 5u) {
			uint64_t nowNs = 0;
			absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
			gInject = {2u, mask, 0, 0, 0, 0, nowNs, static_cast<uint64_t>(ms) * 1000000ULL, nowNs, 0, 0};
			(void)nuwa_hid_send_buttons(mask);
			char r[64]; snprintf(r, sizeof(r), "OK key=0x%x %dms\r\n", mask, ms); logRingPush(r, strlen(r));
		} else {
			const char *e = "ERR usage: key <power|volup|voldown|home> [ms]\r\n"; logRingPush(e, strlen(e));
		}
	} else if (strcmp(cmd, "boot-time") == 0) {
		if (&nuwa_boot_timing_dump != nullptr) {
			char btbuf[3072];
			int bn = nuwa_boot_timing_dump(btbuf, sizeof(btbuf));
			if (bn > 0) logRingPush(btbuf, static_cast<size_t>(bn));
		} else {
			const char *e = "BOOT_TIME unavailable\r\n";
			logRingPush(e, strlen(e));
		}
	} else if (strcmp(cmd, "pid1-trace") == 0) {
		if (&nuwa_pid1_trace_dump != nullptr) {
			static char p1buf[16384];
			p1buf[0] = '\0';
			const int pn = nuwa_pid1_trace_dump(p1buf, sizeof(p1buf));
			if (pn > 0) {
				for (int off = 0; off < pn; off += 512) {
					const int chunk = (pn - off < 512) ? (pn - off) : 512;
					logRingPush(p1buf + off, static_cast<size_t>(chunk));
				}
			}
		} else {
			const char *e = "PID1_TRACE unavailable\r\n";
			logRingPush(e, strlen(e));
		}
	} else if (strncmp(cmd, "sysctl-u32 ", 11) == 0) {
		strlcpy(gPendPath, cmd + 11, sizeof(gPendPath));
		__atomic_store_n(&gPendOp, kPendSysctlU32, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "sysctl-u32") == 0) {
		const char *e = "ERR usage: sysctl-u32 <oid> [u32_val]\r\n";
		logRingPush(e, strlen(e));
	} else if (strcmp(cmd, "netlog-sysctl-test") == 0) {
		__atomic_store_n(&gPendOp, kPendNetlogSysctlTest, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "ufs-bench") == 0) {
		__atomic_store_n(&gPendOp, kPendUfsBench, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "ufs-wbench") == 0) {
		__atomic_store_n(&gPendOp, kPendUfsWbench, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "snap") == 0 || strcmp(cmd, "snap preview") == 0) {
		__atomic_store_n(&gPendOp, kPendSnapPreview, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "snap full") == 0) {
		__atomic_store_n(&gPendOp, kPendSnapFull, __ATOMIC_RELEASE);
	} else if (strncmp(cmd, "ls ", 3) == 0) {
		strlcpy(gPendPath, cmd + 3, sizeof(gPendPath));
		__atomic_store_n(&gPendOp, kPendLs, __ATOMIC_RELEASE);
	} else if (strncmp(cmd, "cat ", 4) == 0) {
		const char *p = cmd + 4;
		size_t i = 0;
		while (p[i] && p[i] != ' ' && i + 1u < sizeof(gPendPath)) { gPendPath[i] = p[i]; ++i; }
		gPendPath[i] = '\0';
		uint64_t off = 0; uint32_t len = 65536u;
		p += i;
		while (*p == ' ') ++p;
		if (*p >= '0' && *p <= '9') {
			while (*p >= '0' && *p <= '9') { off = off * 10ULL + static_cast<uint64_t>(*p - '0'); ++p; }
			while (*p == ' ') ++p;
			if (*p >= '0' && *p <= '9') {
				len = 0;
				while (*p >= '0' && *p <= '9') { len = len * 10u + static_cast<uint32_t>(*p - '0'); ++p; }
			}
		}
		gPendOff = off; gPendLen = len;
		__atomic_store_n(&gPendOp, kPendCat, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "klog") == 0 || strncmp(cmd, "klog ", 5) == 0) {
		uint32_t n = 16384u;
		if (cmd[4] == ' ') {
			n = 0;
			for (const char *p = cmd + 5; *p >= '0' && *p <= '9'; ++p) n = n * 10u + static_cast<uint32_t>(*p - '0');
		}
		gPendLen = n;
		__atomic_store_n(&gPendOp, kPendKlog, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "crash") == 0) {
		__atomic_store_n(&gPendOp, kPendCrash, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "procs") == 0) {
		__atomic_store_n(&gPendOp, kPendProcs, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "trace-start") == 0) {
		nuwa_trace_start();
		const char *r = "OK trace-start\r\n"; logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "trace-stop") == 0) {
		nuwa_trace_stop();
		char r[64]; snprintf(r, sizeof(r), "OK trace-stop count=%u\r\n", nuwa_trace_count()); logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "trace-dump") == 0) {
		__atomic_store_n(&gPendOp, kPendTraceDump, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "gpu-clients") == 0) {
		char row[192];
		logRingPush("=== GPU CLIENTS ===\r\n", 21);
		if (1) {
			snprintf(row, sizeof(row), "MF why=%u rc=%x q=%u fail=%u\r\n",
			         native_adreno_mount_fail[0], native_adreno_mount_fail[1],
			         native_adreno_mount_fail[2], native_adreno_mount_fail[3]);
			logRingPush(row, strlen(row));
		}
		if (1) {
			for (unsigned i = 0; i < 12u; ++i) {
				if (!native_adreno_metal_askers[i].name[0]) continue;
				snprintf(row, sizeof(row), "ASK[%u] %.19s r=%u\r\n",
				         i, native_adreno_metal_askers[i].name, native_adreno_metal_askers[i].reads);
				logRingPush(row, strlen(row));
			}
		}
		if (1) {
			const uint32_t oc = (1) ? native_adreno_open_log_count : 0u;
			snprintf(row, sizeof(row), "OPEN_CNT=%u\r\n", oc);
			logRingPush(row, strlen(row));
			for (unsigned i = 0; i < 8u; ++i) {
				if (!native_adreno_open_log[i].name[0]) continue;
				snprintf(row, sizeof(row), "OPN[%u] %.19s t=%u macf=%u res=%x att=%u f=%u\r\n",
				         i, native_adreno_open_log[i].name, native_adreno_open_log[i].type,
				         native_adreno_open_log[i].macf, native_adreno_open_log[i].res,
				         native_adreno_open_log[i].attach, native_adreno_open_log[i].foreign);
				logRingPush(row, strlen(row));
			}
		}
		if (1) {
			for (unsigned i = 0; i < 8u; ++i) {
				if (!native_adreno_client_log[i].name[0]) continue;
				snprintf(row, sizeof(row), "CLI[%u] %.19s op=%u ref=%u cl=%u sl=%u pk=%u lr=%x\r\n",
				         i, native_adreno_client_log[i].name, native_adreno_client_log[i].opens,
				         native_adreno_client_log[i].refused, native_adreno_client_log[i].closes,
				         native_adreno_client_log[i].slot, native_adreno_client_log[i].peak_mib,
				         native_adreno_client_log[i].last_refusal);
				logRingPush(row, strlen(row));
			}
		}
		if (1) {
			for (unsigned i = 0; i < 8u; ++i) {
				if (!native_adreno_client_text[i].name[0]) continue;
				snprintf(row, sizeof(row), "TXT[%u] %.19s: %.63s\r\n",
				         i, native_adreno_client_text[i].name, native_adreno_client_text[i].text);
				logRingPush(row, strlen(row));
			}
		}
		if (1) {
			for (unsigned i = 0; i < 5u; ++i) {
				const uint32_t live = native_adreno_client_stats[i][0];
				const uint32_t peak = native_adreno_client_stats[i][1];
				const uint32_t ref  = native_adreno_client_stats[i][2];
				const uint32_t st   = native_adreno_client_stats[i][3];
				const uint32_t req  = native_adreno_client_stats[i][4];
				const uint32_t va   = native_adreno_client_stats[i][5];
				const uint32_t mb0  = (1) ? native_adreno_client_bytes[i][0] : 0u;
				const uint32_t mb1  = (1) ? native_adreno_client_bytes[i][1] : 0u;
				if (!peak && !ref && !va && !mb1) continue;
				snprintf(row, sizeof(row), "BO[%u] live=%u pk=%u ref=%u st=%x req=%u va=%u mb=%u/%u\r\n",
				         i, live, peak, ref, st, req, va, mb0, mb1);
				logRingPush(row, strlen(row));
			}
		}
		if (1) {
			for (unsigned m = 1u; m < 20u; ++m) {
				const uint32_t calls = native_adreno_method_stats[m][0];
				const uint32_t fails = native_adreno_method_stats[m][1];
				if (!fails) continue;
				snprintf(row, sizeof(row), "METH[%u] c=%u f=%u st=%x\r\n",
				         m, calls, fails, native_adreno_method_stats[m][2]);
				logRingPush(row, strlen(row));
			}
		}
		if (1 && native_adreno_map_fail[0][1]) {
			snprintf(row, sizeof(row), "MAPF st=%x(%u) sp=%u/%u pg=%x h=%x\r\n",
			         native_adreno_map_fail[0][0], native_adreno_map_fail[0][1],
			         native_adreno_map_fail[5][0], native_adreno_map_fail[5][1],
			         native_adreno_map_fail[6][0], native_adreno_map_fail[6][1]);
			logRingPush(row, strlen(row));
		}
		if (1) {
			snprintf(row, sizeof(row), "VIEW c=%u n=%u hit=%u f=%u/%u in=%u\r\n",
			         native_adreno_view_diag[0], native_adreno_view_diag[1],
			         native_adreno_view_diag[2], native_adreno_view_diag[3],
			         native_adreno_view_diag[4], native_adreno_view_diag[5]);
			logRingPush(row, strlen(row));
		}
		logRingPush("=== END GPU CLIENTS ===\r\n", 25);
	} else if (strcmp(cmd, "xm-scan") == 0) {
		char row[1024] = "ERR nuwa_adsp_xm_scan missing\r\n";
		(void)nuwa_adsp_xm_scan(row, sizeof(row));
		logRingPush(row, strlen(row));
	} else if (strcmp(cmd, "pmic-usb") == 0) {
		/* Pure read-only SPMI v7 Observer (EE=0) scan of PM8550B (SID=7) charger/USB peripherals. */
		IODeviceMemory *mCore = IODeviceMemory::withRange(0x0C400000ULL, 0x10000u);
		IODeviceMemory *mCnfg = IODeviceMemory::withRange(0x0C42D000ULL, 0x1000u);
		IODeviceMemory *mObs  = IODeviceMemory::withRange(0x0C440000ULL, 0x10000u);
		IOMemoryMap *pCore = mCore ? mCore->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		IOMemoryMap *pCnfg = mCnfg ? mCnfg->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		IOMemoryMap *pObs  = mObs  ? mObs->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (!pCore || !pCnfg || !pObs) {
			logRingPush("ERR pmic-usb map fail\r\n", 23);
		} else {
			volatile uint8_t *vCore = reinterpret_cast<volatile uint8_t *>(pCore->getVirtualAddress());
			volatile uint8_t *vCnfg = reinterpret_cast<volatile uint8_t *>(pCnfg->getVirtualAddress());
			volatile uint8_t *vObs  = reinterpret_cast<volatile uint8_t *>(pObs->getVirtualAddress());
			auto obsRd = [&](uint16_t apid, uint16_t addr, uint8_t *out) -> bool {
				const uint32_t chOff = static_cast<uint32_t>(apid) * 0x20u;
				if (chOff + 0x20u > 0x8000u) return false;
				const uint32_t c = (0x1u << 27) | ((static_cast<uint32_t>(addr) & 0xFFu) << 4);
				wr32(vObs, chOff + 0x00u, c);
				for (unsigned t = 0; t < 2000u; ++t) {
					const uint32_t st = rd32(vObs, chOff + 0x08u);
					if (st & 0x0Eu) return false;
					if (st & 0x01u) { *out = static_cast<uint8_t>(rd32(vObs, chOff + 0x18u) & 0xFFu); return true; }
				}
				return false;
			};
			logRingPush("=== PM8550B SPMI SID=7 ===\r\n", 28);
			for (uint16_t apid = 0; apid < 1024u; ++apid) {
				const uint32_t ppid = (rd32(vCore, 0x2000u + apid * 4u) >> 8) & 0xFFFu;
				if ((ppid >> 8) != 7u) continue;
				const uint8_t periph = static_cast<uint8_t>(ppid & 0xFFu);
				if (!((periph >= 0x10u && periph <= 0x3Fu) || periph == 0xFDu)) continue;
				const uint32_t owner = rd32(vCnfg, apid * 4u) & 0x7u;
				uint8_t pt = 0, ps = 0, r6 = 0, r7 = 0, r8 = 0, r9 = 0, ra = 0, rb = 0;
				uint8_t c40 = 0, c45 = 0, c50 = 0, c51 = 0, c52 = 0, c60 = 0, c68 = 0, c80 = 0;
				bool ok = false;
				if (1) nuwa_spmi_lock();
				ok = obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x04u, &pt) &&
				     obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x05u, &ps);
				if (ok) {
					(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x06u, &r6);
					(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x07u, &r7);
					(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x08u, &r8);
					(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x09u, &r9);
					(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x0Au, &ra);
					(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x0Bu, &rb);
					if (periph == 0x29u) {
						(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x40u, &c40);
						(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x45u, &c45);
						(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x50u, &c50);
						(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x51u, &c51);
						(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x52u, &c52);
						(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x60u, &c60);
						(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x68u, &c68);
						(void)obsRd(apid, static_cast<uint16_t>(periph << 8) | 0x80u, &c80);
					}
				}
				if (1) nuwa_spmi_unlock();
				char row[180];
				if (periph == 0x29u) {
					snprintf(row, sizeof(row), "PPID=%03x apid=%u ee=%u type=%02x/%02x r6..b=%02x %02x %02x %02x %02x %02x c40=%02x c45=%02x c50..52=%02x %02x %02x c60=%02x c68=%02x c80=%02x\r\n",
					         ppid, apid, owner, pt, ps, r6, r7, r8, r9, ra, rb, c40, c45, c50, c51, c52, c60, c68, c80);
				} else {
					snprintf(row, sizeof(row), "PPID=%03x apid=%u ee=%u type=%02x/%02x r6..b=%02x %02x %02x %02x %02x %02x\r\n",
					         ppid, apid, owner, pt, ps, r6, r7, r8, r9, ra, rb);
				}
				logRingPush(row, strlen(row));
			}
			logRingPush("=== END PM8550B ===\r\n", 21);
		}
		if (pObs) pObs->release();
		if (pCnfg) pCnfg->release();
		if (pCore) pCore->release();
		if (mObs) mObs->release();
		if (mCnfg) mCnfg->release();
		if (mCore) mCore->release();
	} else if (strcmp(cmd, "aes-probe") == 0) {
		char row[200] = "ERR nuwa_aes_probe_row missing\r\n";
		nuwa_aes_probe_row(row, sizeof(row));
		logRingPush(row, strlen(row));
	} else if (strcmp(cmd, "aes-start") == 0) {
		nuwa_aes_install();
		const char *r = "OK aes-start queued\r\n"; logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "last-hang") == 0) {
		nuwa_lasthang_dump_to_usb(false);
	} else if (strcmp(cmd, "last-hang klog") == 0) {
		nuwa_lasthang_dump_to_usb(true);
	} else if (strcmp(cmd, "fb-clients") == 0) {
		if (&native_legacy_clients_dump == nullptr) {
			const char *na = "FB_CLIENTS n/a\r\n";
			logRingPush(na, strlen(na));
		} else {
			static char fbuf[4096];
			fbuf[0] = '\0';
			unsigned n = native_legacy_clients_dump(fbuf, sizeof(fbuf));
			if (n > sizeof(fbuf) - 1u) n = sizeof(fbuf) - 1u;
			const char *hdr = "=== FB CLIENTS ===\r\n";
			logRingPush(hdr, strlen(hdr));
			for (unsigned off = 0u; off < n; off += 512u) {
				unsigned chunk = (n - off < 512u) ? (n - off) : 512u;
				logRingPush(fbuf + off, chunk);
			}
			const char *end = "=== END FB CLIENTS ===\r\n";
			logRingPush(end, strlen(end));
		}
	} else if (strcmp(cmd, "prev-log") == 0) {
		const uint8_t *pv = (&boot_log_prev != nullptr)
			? __atomic_load_n(&boot_log_prev, __ATOMIC_ACQUIRE) : nullptr;
		const uint32_t pvLen = (&boot_log_prev_bytes != nullptr) ? boot_log_prev_bytes : 0u;
		if (!pv || pvLen < 8192u) {
			const char *none = "PREV_LOG none\r\n";
			logRingPush(none, strlen(none));
		} else {
			/* Exact offsets from BootLog.c struct boot_log_header (after 4 KiB SHPREV01 prefix). */
			const uint8_t *hdr = pv + 4096u;
			uint32_t msgBytes = 0u, uptimeS = 0u, rounds = 0u, wErr = 0u, st = 0u, mode = 0u;
			uint32_t headLo = 0u, headHi = 0u;
			memcpy(&msgBytes, hdr + 44u, 4u);
			memcpy(&uptimeS, hdr + 64u, 4u);
			memcpy(&rounds, hdr + 68u, 4u);
			memcpy(&wErr, hdr + 72u, 4u);
			memcpy(&st, hdr + 84u, 4u);
			memcpy(&mode, hdr + 148u, 4u);
			memcpy(&headLo, hdr + 156u, 4u);
			memcpy(&headHi, hdr + 160u, 4u);
			const uint64_t head = (uint64_t)headLo | ((uint64_t)headHi << 32);
			char lhdr[224];
			snprintf(lhdr, sizeof(lhdr),
			         "=== PREV_LOG magic=%.8s st=%u mode=%u up=%us r=%u err=%u msg=%uB head=%llu buf=%uB ===\r\n",
			         reinterpret_cast<const char *>(hdr), st, mode, uptimeS, rounds, wErr, msgBytes,
			         (unsigned long long)head, pvLen);
			logRingPush(lhdr, strlen(lhdr));
			const uint32_t avail = (pvLen - 8192u < 131072u) ? (pvLen - 8192u) : 131072u;
			if (mode == 1u && avail > 0u) {
				const uint64_t valid64 = (head < avail) ? head : (uint64_t)avail;
				const uint32_t keep = (valid64 > 16384u) ? 16384u : (uint32_t)valid64;
				const uint32_t start = (keep > 0u) ? (uint32_t)((head - keep) % avail) : 0u;
				const uint8_t *ring = pv + 8192u;
				uint32_t sent = 0u;
				while (sent < keep) {
					const uint32_t pos = (start + sent) % avail;
					const uint32_t tillEnd = avail - pos;
					uint32_t n = keep - sent;
					if (n > tillEnd) n = tillEnd;
					if (n > 512u) n = 512u;
					logRingPush(reinterpret_cast<const char *>(ring + pos), n);
					sent += n;
				}
			} else {
				const uint32_t use = (msgBytes <= avail) ? msgBytes : avail;
				const uint32_t keep = (use > 16384u) ? 16384u : use;
				const uint8_t *msg = pv + 8192u + (use - keep);
				for (uint32_t off = 0u; off < keep; off += 512u) {
					const uint32_t n = (keep - off < 512u) ? (keep - off) : 512u;
					logRingPush(reinterpret_cast<const char *>(msg + off), n);
				}
			}
			const char *end = "\r\n=== END PREV_LOG ===\r\n";
			logRingPush(end, strlen(end));
		}
	} else if (strcmp(cmd, "touch-recover") == 0) {
		if (&nuwa_touch_request_recover != nullptr) {
			nuwa_touch_request_recover();
			const char *r = "OK touch-recover\r\n";
			logRingPush(r, strlen(r));
		} else {
			const char *r = "ERR no touch\r\n";
			logRingPush(r, strlen(r));
		}
	} else if (strcmp(cmd, "passcode-clear") == 0) {
		vfs_context_t ctx = vfs_context_kernel();
		unsigned cleared = 0u, present = 0u;
		for (unsigned i = 0u; i < NUWA_PASSCODE_ESCAPE_PATH_COUNT; ++i) {
			const char *p = nuwa_passcode_escape_path(i);
			if (!p) continue;
			vnode_t vp = NULL;
			if (vnode_lookup(p, 0, &vp, ctx) == 0 && vp) {
				present++;
				struct vnode_attr va;
				VATTR_INIT(&va);
				VATTR_SET(&va, va_data_size, 0);
				if (vnode_setattr(vp, &va, ctx) == 0) cleared++;
				vnode_put(vp);
			}
		}
		if (&native_aks_keybag_force_reset) native_aks_keybag_force_reset();
		char r[96];
		snprintf(r, sizeof(r), "PASSCODE_CLEAR %s present=%u cleared=%u\r\n",
		         (cleared == present) ? "ok" : "err", present, cleared);
		logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "!!!FB") == 0) {
		nuwa_lasthang_capture_lockless(NUWA_LH_REASON_OOB_FASTBOOT);
		__atomic_store_n(&gRebootAction, 2u, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "reboot-fastboot") == 0 || strcmp(cmd, "fastboot") == 0) {
		const char *r = "OK reboot-fastboot\r\n";
		logRingPush(r, strlen(r));
		__atomic_store_n(&gRebootAction, 2u, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "chg-status") == 0) {
		char r[192];
		r[0] = '\0';
		if (nuwa_chg_ctrl_row) nuwa_chg_ctrl_row(r, sizeof(r));
		if (r[0]) { logRingPush(r, strlen(r)); logRingPush("\r\n", 2); }
		else { const char *m = "ERR no chg ctrl\r\n"; logRingPush(m, strlen(m)); }
	} else if (strncmp(cmd, "chg-bypass ", 11) == 0) {
		unsigned v = (unsigned)(cmd[11] >= '0' && cmd[11] <= '9' ? cmd[11] - '0' : 99);
		int rc = nuwa_chg_set_bypass_mode ? nuwa_chg_set_bypass_mode(v) : -1;
		char r[64];
		snprintf(r, sizeof(r), "OK chg-bypass=%u rc=%d\r\n", v, rc);
		logRingPush(r, strlen(r));
	} else if (strncmp(cmd, "chg-limit ", 10) == 0) {
		unsigned v = 0;
		for (const char *p = cmd + 10; *p >= '0' && *p <= '9'; ++p) v = v * 10u + (unsigned)(*p - '0');
		int rc = nuwa_chg_set_limit_soc ? nuwa_chg_set_limit_soc(v) : -1;
		char r[64];
		snprintf(r, sizeof(r), "OK chg-limit=%u rc=%d\r\n", v, rc);
		logRingPush(r, strlen(r));
	} else if (strncmp(cmd, "chg-floor ", 10) == 0) {
		unsigned v = 0;
		for (const char *p = cmd + 10; *p >= '0' && *p <= '9'; ++p) v = v * 10u + (unsigned)(*p - '0');
		int rc = nuwa_chg_set_bypass_floor ? nuwa_chg_set_bypass_floor(v) : -1;
		char r[64];
		snprintf(r, sizeof(r), "OK chg-floor=%u rc=%d\r\n", v, rc);
		logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "reboot") == 0) {
		const char *r = "OK reboot\r\n";
		logRingPush(r, strlen(r));
		__atomic_store_n(&gRebootAction, 1u, __ATOMIC_RELEASE);
	} else if (strncmp(cmd, "fw-open ", 8) == 0) {
		handleFwOpen(cmd + 8);
	} else if (strncmp(cmd, "fw-hex ", 7) == 0) {
		handleFwHex(cmd + 7);
	} else if (strcmp(cmd, "fw-close") == 0) {
		handleFwClose();
	} else if (strcmp(cmd, "fix-p12-perm") == 0) {
		handleFixP12Perm();
	} else if (strncmp(cmd, "bl ", 3) == 0) {
		unsigned lvl = 0;
		for (const char *p = cmd + 3; *p >= '0' && *p <= '9'; ++p) {
			lvl = lvl * 10u + static_cast<unsigned>(*p - '0');
			if (lvl > 2047u) {
				lvl = 2047u;
				break;
			}
		}
		nuwa_backlight_force(lvl);
		char r[64];
		snprintf(r, sizeof(r), "OK bl=%u\r\n", lvl);
		logRingPush(r, strlen(r));
	} else if (cmd[0]) {
		const char *r = "ERR unknown cmd (type 'help')\r\n";
		logRingPush(r, strlen(r));
	}
}

static void handleStringDesc(uint8_t idx, uint16_t wLength) {
	uint8_t *dst = gDmaVa + kEp0DataOff;
	size_t len = 0;
	if (idx == 0u) {
		dst[0] = 4; dst[1] = 3; dst[2] = 0x09; dst[3] = 0x04;
		len = 4;
	} else {
		const char *s = (idx == 1u) ? "UniXNU" :
		                (idx == 2u) ? "nuwa USB Debug" : "NUWA-SM8550";
		const size_t sl = strlen(s);
		len = 2u + sl * 2u;
		dst[0] = static_cast<uint8_t>(len);
		dst[1] = 3u;
		for (size_t i = 0; i < sl; ++i) {
			dst[2u + i * 2u] = static_cast<uint8_t>(s[i]);
			dst[3u + i * 2u] = 0u;
		}
	}
	if (len > wLength) len = wLength;
	queueEp0Data(true, len);
}

static void handleSetup(const UsbSetupPkt &s) {
	gEp0DataOut = false;
	gEp0PendingReq = s.bRequest;

	/* Vendor Control: bmRequestType=0x40, bRequest=0xFB -> reboot (wValue=1) / reboot-fastboot (wValue=2). */
	if (s.bmRequestType == 0x40u && s.bRequest == 0xfbu) {
		if (s.wValue == 2u || s.wValue == 1u) {
			__atomic_store_n(&gRebootAction, s.wValue, __ATOMIC_RELEASE);
			expectEp0Status(true, false);
			return;
		}
		stallEp0();
		return;
	}

	/* CDC Class Requests. */
	if ((s.bmRequestType & 0x60u) == 0x20u) {
		if (s.bRequest == 0x20u && s.wLength == 7u) { /* SET_LINE_CODING */
			gEp0DataOut = true;
			queueEp0Data(false, 7u);
			return;
		}
		if (s.bRequest == 0x21u) { /* GET_LINE_CODING */
			size_t n = s.wLength < 7u ? s.wLength : 7u;
			memcpy(gDmaVa + kEp0DataOff, gLineCoding, n);
			queueEp0Data(true, n);
			return;
		}
		if (s.bRequest == 0x22u) { /* SET_CONTROL_LINE_STATE */
			gDtr = (s.wValue & 1u) != 0u;
			expectEp0Status(true, false);
			return;
		}
		expectEp0Status(true, false);
		return;
	}

	/* Standard Requests. */
	if ((s.bmRequestType & 0x60u) == 0x00u) {
		switch (s.bRequest) {
		case 0x00u: { /* GET_STATUS */
			gDmaVa[kEp0DataOff] = 0x01u; /* self-powered */
			gDmaVa[kEp0DataOff + 1] = 0x00u;
			queueEp0Data(true, s.wLength < 2u ? s.wLength : 2u);
			return;
		}
		case 0x01u: /* CLEAR_FEATURE */
			expectEp0Status(true, false);
			return;
		case 0x05u: { /* SET_ADDRESS */
			uint32_t dcfg = rd32(gDwc3, kDcfg);
			dcfg = (dcfg & ~(0x7fu << 3)) | ((static_cast<uint32_t>(s.wValue) & 0x7fu) << 3);
			wr32(gDwc3, kDcfg, dcfg);
			expectEp0Status(true, false);
			return;
		}
		case 0x06u: { /* GET_DESCRIPTOR */
			const uint8_t type = static_cast<uint8_t>(s.wValue >> 8);
			const uint8_t idx  = static_cast<uint8_t>(s.wValue & 0xffu);
			if (type == 1u) {
				size_t n = s.wLength < sizeof(kDevDesc) ? s.wLength : sizeof(kDevDesc);
				memcpy(gDmaVa + kEp0DataOff, kDevDesc, n);
				queueEp0Data(true, n);
				return;
			}
			if (type == 2u) {
				size_t n = s.wLength < sizeof(kCfgDesc) ? s.wLength : sizeof(kCfgDesc);
				memcpy(gDmaVa + kEp0DataOff, kCfgDesc, n);
				queueEp0Data(true, n);
				return;
			}
			if (type == 3u) {
				handleStringDesc(idx, s.wLength);
				return;
			}
			if (type == 6u) {
				size_t n = s.wLength < sizeof(kDevQualDesc) ? s.wLength : sizeof(kDevQualDesc);
				memcpy(gDmaVa + kEp0DataOff, kDevQualDesc, n);
				queueEp0Data(true, n);
				return;
			}
			stallEp0();
			return;
		}
		case 0x08u: { /* GET_CONFIGURATION */
			gDmaVa[kEp0DataOff] = gConfigVal;
			queueEp0Data(true, 1u);
			return;
		}
		case 0x09u: { /* SET_CONFIGURATION */
			gConfigVal = static_cast<uint8_t>(s.wValue & 0xffu);
			if (gConfigVal) {
				configureDataEps();
			}
			expectEp0Status(true, false);
			return;
		}
		default:
			break;
		}
	}
	stallEp0();
}

static void processEvents() {
	uint32_t cnt = rd32(gDwc3, kGevntCount) & 0xfffcu;
	if (cnt == 0u) return;
	dmaInv(gDmaVa + kEvtRingOff, kEvtRingBytes);
	const uint32_t nEv = cnt / 4u;
	gEvtTotal = gEvtTotal + nEv;
	for (uint32_t i = 0; i < nEv; ++i) {
		const uint32_t ev = *reinterpret_cast<const uint32_t *>(gDmaVa + kEvtRingOff + gEvtOff);
		gEvtOff = (gEvtOff + 4u) & (kEvtRingBytes - 1u);

		if (ev & 1u) {
			/* Device-specific event. */
			const uint32_t etype = (ev >> 8) & 0xfu;
			if (etype == 1u) { /* USBRST */
				__atomic_fetch_add(&gBusResets, 1u, __ATOMIC_RELAXED);
				gUsbSuspended = false;
				if (gBulkOutArmed && gBulkOutRsc) {
					(void)depCmd(2u, kCmdEndTransfer | (1u << 11) | (gBulkOutRsc << 16), 0u, 0u, 0u);
				}
				if (gBulkInBusy && gBulkInRsc) {
					(void)depCmd(3u, kCmdEndTransfer | (1u << 11) | (gBulkInRsc << 16), 0u, 0u, 0u);
				}
				gConfigVal = 0u;
				gDtr = false;
				gBulkInBusy = false;
				gBulkOutArmed = false;
				gBulkInRsc = 0u;
				gBulkOutRsc = 0u;
				stopEp0();
				uint32_t dcfg = rd32(gDwc3, kDcfg);
				wr32(gDwc3, kDcfg, dcfg & ~(0x7fu << 3));
				wr32(gDwc3, kDalepena, 0x3u);
			} else if (etype == 2u) { /* CONNECTDONE */
				configureEp0(gEp0Configured);
				queueEp0Setup();
			} else if (etype == 0u) { /* DISCONNEVT */
				gUsbSuspended = false;
				if (gBulkOutArmed && gBulkOutRsc) {
					(void)depCmd(2u, kCmdEndTransfer | (1u << 11) | (gBulkOutRsc << 16), 0u, 0u, 0u);
				}
				if (gBulkInBusy && gBulkInRsc) {
					(void)depCmd(3u, kCmdEndTransfer | (1u << 11) | (gBulkInRsc << 16), 0u, 0u, 0u);
				}
				gConfigVal = 0u;
				gDtr = false;
				gBulkInBusy = false;
				gBulkOutArmed = false;
				gBulkInRsc = 0u;
				gBulkOutRsc = 0u;
				stopEp0();
			} else if (etype == 3u) { /* U3/L2 LINK STATE CHANGE */
				const uint32_t lst = (ev >> 16) & 0xfu;
				gUsbSuspended = (lst == 3u || lst == 7u);
			}
		} else {
			/* Endpoint-specific event. */
			const uint32_t pep   = (ev >> 1) & 0x1fu;
			const uint32_t etype = (ev >> 6) & 0xfu;
			if (etype == 3u && (pep == 0u || pep == 1u)) { /* XFERNOTREADY on EP0 */
				const uint32_t st = (ev >> 12) & 3u;
				if (st == 2u) { /* DEPEVT_STATUS_CONTROL_STATUS */
					if (gEp0State == kEp0WaitStatus2In) {
						queueEp0Status(true, false);
					} else if (gEp0State == kEp0WaitStatus3In) {
						queueEp0Status(true, true);
					} else if (gEp0State == kEp0WaitStatus3Out) {
						queueEp0Status(false, true);
					}
				}
			} else if (etype == 1u) { /* XFERCOMPLETE */
				if (pep == 0u) {
					gEp0OutRsc = 0u;
					Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kEp0OutTrbOff);
					dmaInv(trb, sizeof(*trb));
					const uint32_t ctl = trb->ctrl & (0x3fu << 4);
					if (ctl == kTrbCtlSetup) {
						gEp0OutArmed = false;
						dmaInv(gDmaVa + kSetupBufOff, 64u);
						UsbSetupPkt s;
						memcpy(&s, gDmaVa + kSetupBufOff, sizeof(s));
						handleSetup(s);
					} else if (ctl == kTrbCtlCtrlData) {
						if (gEp0DataOut && gEp0PendingReq == 0x20u) {
							dmaInv(gDmaVa + kEp0DataOff, 7u);
							memcpy(gLineCoding, gDmaVa + kEp0DataOff, 7u);
						}
						expectEp0Status(true, true);
					} else {
						queueEp0Setup();
					}
				} else if (pep == 1u) {
					gEp0InRsc = 0u;
					Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kEp0InTrbOff);
					dmaInv(trb, sizeof(*trb));
					const uint32_t ctl = trb->ctrl & (0x3fu << 4);
					if (ctl == kTrbCtlCtrlData) {
						expectEp0Status(false, true);
					} else {
						queueEp0Setup();
					}
				} else if (pep == 3u) { /* Bulk IN complete */
					gBulkInBusy = false;
				} else if (pep == 2u) { /* Bulk OUT complete */
					gBulkOutArmed = false;
					Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kBulkOutTrbOff);
					dmaInv(trb, sizeof(*trb));
					const uint32_t rem = trb->size & 0x00ffffffu;
					const uint32_t got = (rem <= kBulkOutMax) ? (kBulkOutMax - rem) : 0u;
					if (got > 0u) {
						dmaInv(gDmaVa + kBulkOutBufOff, got);
						gRxBytes = gRxBytes + got;
						const char *rx = reinterpret_cast<const char *>(gDmaVa + kBulkOutBufOff);
						for (uint32_t k = 0; k < got; ++k) {
							const char c = rx[k];
							if (c == '\r' || c == '\n') {
								gCmdLine[gCmdLen] = '\0';
								if (gCmdLen > 0u) handleBulkCmd(gCmdLine);
								gCmdLen = 0u;
							} else if (gCmdLen + 1u < sizeof(gCmdLine)) {
								gCmdLine[gCmdLen++] = c;
							}
						}
					}
					armBulkOut();
				}
			}
		}
	}
	wr32(gDwc3, kGevntCount, cnt);
}

static void executeReboot(uint32_t action) {
	if (action == 1u || action == 2u) {
		/* Update SPMI v7 SDAM SID 0, 0x7148 bits 7:1: 0 = normal reboot, 2 = bootloader (fastboot). */
		int findRc = -1, setRc = -1;
		int apid = -1, owner = -1;
		uint8_t before = 0, after = 0;
		IODeviceMemory *mCore = IODeviceMemory::withRange(kSpmiCoreBase, 0x3000u);
		IODeviceMemory *mCnfg = IODeviceMemory::withRange(kSpmiCnfgBase, 0x4000u);
		IODeviceMemory *mObs  = IODeviceMemory::withRange(kSpmiObsBase, 0x80000u);
		IODeviceMemory *mChn  = IODeviceMemory::withRange(kSpmiChnlsBase, 0x400000u);
		IOMemoryMap *pCore = mCore ? mCore->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		IOMemoryMap *pCnfg = mCnfg ? mCnfg->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		IOMemoryMap *pObs  = mObs  ? mObs->map(kIOMapAnywhere | kIOMapInhibitCache)  : nullptr;
		IOMemoryMap *pChn  = mChn  ? mChn->map(kIOMapAnywhere | kIOMapInhibitCache)  : nullptr;
		if (pCore && pCnfg && pObs && pChn) {
			struct br_arbiter arb = {
				reinterpret_cast<volatile uint32_t *>(pCore->getVirtualAddress()),
				reinterpret_cast<volatile uint32_t *>(pCnfg->getVirtualAddress()),
				0u
			};
			struct br_found found = {};
			findRc = br_find(&arb, &found);
			apid = found.apid;
			owner = found.owner;
			if (findRc == 0 && found.apid >= 0) {
				if (action == 2u) {
					setRc = br_set_bootloader(
					    reinterpret_cast<volatile uint32_t *>(pObs->getVirtualAddress()),
					    reinterpret_cast<volatile uint32_t *>(pChn->getVirtualAddress()),
					    &arb, found.apid, &before, &after);
				} else {
					setRc = br_clear_reboot_reason(
					    reinterpret_cast<volatile uint32_t *>(pObs->getVirtualAddress()),
					    reinterpret_cast<volatile uint32_t *>(pChn->getVirtualAddress()),
					    &arb, found.apid, &before, &after);
				}
			}
		}
		if (pChn) pChn->release(); if (mChn) mChn->release();
		if (pObs) pObs->release(); if (mObs) mObs->release();
		if (pCnfg) pCnfg->release(); if (mCnfg) mCnfg->release();
		if (pCore) pCore->release(); if (mCore) mCore->release();

		char msg[128];
		snprintf(msg, sizeof(msg),
		         "SDAM(%s) find=%d apid=%d own=%d set=%d b=%02x a=%02x -> PSCI_RESET2\r\n",
		         action == 2u ? "fb" : "norm", findRc, apid, owner, setRc, before, after);
		logRingPush(msg, strlen(msg));
	}

	/* Drain any pending reply/SDAM telemetry (~60ms) before dropping USB. */
	for (unsigned i = 0; i < 30u; ++i) {
		processEvents();
		kickBulkIn();
		IOSleep(2);
	}

	/* Capture lockless DRAM last-hang snapshot before dropping USB / PSCI reset. */
	nuwa_lasthang_capture_lockless(action == 2u ? NUWA_LH_REASON_REBOOT_FASTBOOT : NUWA_LH_REASON_REBOOT);

	/* Restore charging before PSCI reset if bypass/limit was active (#10). */
	if (nuwa_battery_prepare_reboot) nuwa_battery_prepare_reboot();
	/* Soft-mute & shut down CS35L41 amps (PDN_DONE + RESET_N low) before PSCI reset (#26). */
	if (::nuwa_audio_reboot_quiesce) ::nuwa_audio_reboot_quiesce(0);

	/* Quiesce DWC3 before rebooting so host sees clean USB disconnect. */
	if (gDwc3) {
		wr32(gDwc3, kDctl, rd32(gDwc3, kDctl) & ~(1u << 31));
		IOSleep(5);
	}

	/* On SM8550, PSCI_1_1_FN64_SYSTEM_RESET2 (0xc4000012, reset_type=0 SYSTEM_WARM_RESET)
	 * preserves PMIC SDAM 0x7148 (fastboot) AND DRAM last-hang snapshot (0xA6FE0000). */
	if (action == 1u || action == 2u) {
		register uint64_t x0 __asm__("x0") = 0xc4000012ULL;
		register uint64_t x1 __asm__("x1") = 0; /* SYSTEM_WARM_RESET */
		register uint64_t x2 __asm__("x2") = 0;
		register uint64_t x3 __asm__("x3") = 0;
		__asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) ::
		                 "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10",
		                 "x11", "x12", "x13", "x14", "x15", "x16", "x17");
	}

	/* Fallback / normal reboot: PSCI SYSTEM_RESET (0x84000009). */
	register uint64_t x0 __asm__("x0") = 0x84000009ULL;
	register uint64_t x1 __asm__("x1") = 0;
	register uint64_t x2 __asm__("x2") = 0;
	register uint64_t x3 __asm__("x3") = 0;
	__asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) ::
	                 "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10",
	                 "x11", "x12", "x13", "x14", "x15", "x16", "x17");
}

extern "C" vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

extern "C" {
extern volatile uint32_t native_gpu_dcvs[16];
}

static volatile uint8_t *gLastHangVa = nullptr;
static struct nuwa_lasthang_record gPrevHang = {};
static bool gPrevHangValid = false;
static struct nuwa_lasthang_record gCapHang = {};
static volatile uint32_t gCapBusy = 0u;

static void initLastHangRamoops(void) {
	vm_offset_t va = ml_io_map(NUWA_LASTHANG_PHYS, NUWA_LASTHANG_SIZE);
	if (!va) return;
	gLastHangVa = reinterpret_cast<volatile uint8_t *>(va);
	uint8_t *dst = reinterpret_cast<uint8_t *>(&gPrevHang);
	for (size_t i = 0; i < sizeof(gPrevHang); ++i)
		dst[i] = gLastHangVa[i];
	if (nuwa_lasthang_verify(&gPrevHang)) {
		gPrevHangValid = true;
		*reinterpret_cast<volatile uint32_t *>(gLastHangVa) = 0u;
		nuwa_lasthang_flush_poc(gLastHangVa, 64u);
	} else {
		memset(&gPrevHang, 0, sizeof(gPrevHang));
		gPrevHangValid = false;
	}
}

extern "C" void nuwa_lasthang_capture_lockless(uint32_t reason) {
	if (!gLastHangVa) return;
	if (__atomic_exchange_n(&gCapBusy, 1u, __ATOMIC_ACQUIRE) != 0u) return;
	struct nuwa_lasthang_record *r = &gCapHang;
	memset(r, 0, sizeof(*r));
	uint64_t ns = 0ULL;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	r->uptime_ns = ns;
#if defined(__aarch64__)
	uint64_t mpidr = 0ULL, pc = 0ULL, lr = 0ULL, sp = 0ULL;
	__asm__ volatile(
		"mrs %0, mpidr_el1\n"
		"adr %1, .\n"
		"mov %2, x30\n"
		"mov %3, sp\n"
		: "=r"(mpidr), "=r"(pc), "=r"(lr), "=r"(sp));
	r->cpu_id = mpidr & 0xFFFFFFULL;
	r->pc = pc;
	r->lr = lr;
	r->sp = sp;
#endif
	volatile uint8_t *gm = nullptr;
	const size_t gmSz = 0u;
	if (gm && gmSz >= (0x0930u * 4u)) {
		auto rd = [gm](uint32_t reg) -> uint32_t {
			return *reinterpret_cast<volatile uint32_t *>(gm + reg * 4u);
		};
		r->hw_valid   = 1u;
		r->hw_rbbm    = rd(0x0210u);
		r->hw_rptr    = rd(0x0806u);
		r->hw_wptr    = rd(0x0807u);
		r->hw_ib1_lo  = rd(0x0928u);
		r->hw_ib1_hi  = rd(0x0929u);
		r->hw_ib1_rem = rd(0x092au);
		r->hw_ib2_lo  = rd(0x092bu);
		r->hw_ib2_hi  = rd(0x092cu);
		r->hw_ib2_rem = rd(0x092du);
		r->hw_cp_flt  = rd(0x0821u);
		r->hw_cp_ist  = rd(0x0823u);
	}
	if (1) {
		for (unsigned i = 0; i < 8u; ++i) r->gpu_fence[i] = native_adreno_fence_wait[i];
	}
	r->fps_flips = native_legacy_swapstat[11];
	r->fps_dir = native_legacy_direct[0];
	if (1) {
		r->gpu_busy = native_gpu_dcvs[4];
		r->gpu_mhz  = native_gpu_dcvs[2];
	}
	if (reason == NUWA_LH_REASON_PANIC && &boot_progress_panic_text && boot_progress_panic_text[0]) {
		size_t plen = 0;
		while (plen < 2048u && plen < (NUWA_LASTHANG_KLOG_CAP - 1u) && boot_progress_panic_text[plen]) {
			r->klog[plen] = boot_progress_panic_text[plen];
			++plen;
		}
		if (plen < NUWA_LASTHANG_KLOG_CAP - 1u) r->klog[plen++] = '\n';
		uint32_t tailLen = 0;
		if (msgbufp && msgbufp->msg_magic == MSG_MAGIC && msgbufp->msg_bufc && msgbufp->msg_size > 0 &&
		    plen + 64u < NUWA_LASTHANG_KLOG_CAP) {
			tailLen = nuwa_lasthang_copy_klog_tail(
				msgbufp->msg_bufc, static_cast<uint32_t>(msgbufp->msg_size),
				static_cast<uint32_t>(msgbufp->msg_bufx), r->klog + plen,
				static_cast<uint32_t>(NUWA_LASTHANG_KLOG_CAP - plen));
		}
		r->klog_len = static_cast<uint32_t>(plen) + tailLen;
	} else if (msgbufp && msgbufp->msg_magic == MSG_MAGIC && msgbufp->msg_bufc && msgbufp->msg_size > 0) {
		r->klog_len = nuwa_lasthang_copy_klog_tail(
			msgbufp->msg_bufc, static_cast<uint32_t>(msgbufp->msg_size),
			static_cast<uint32_t>(msgbufp->msg_bufx), r->klog, NUWA_LASTHANG_KLOG_CAP);
	}
	nuwa_lasthang_seal(r, reason);
	const uint8_t *src = reinterpret_cast<const uint8_t *>(r);
	for (size_t i = 0; i < sizeof(*r); ++i) gLastHangVa[i] = src[i];
	nuwa_lasthang_flush_poc(gLastHangVa, sizeof(*r));
	__atomic_store_n(&gCapBusy, 0u, __ATOMIC_RELEASE);
}

extern "C" void nuwa_lasthang_dump_to_usb(bool withKlog) {
	if (!gPrevHangValid) {
		const char *none = "LAST_HANG none\r\n";
		logRingPush(none, strlen(none));
		return;
	}
	const struct nuwa_lasthang_record *r = &gPrevHang;
	char line[256];
	logRingPush("=== LAST_HANG ===\r\n", 19);
	snprintf(line, sizeof(line),
	         "LH_HDR reason=%s uptime=%llu.%03llus cpu=0x%llx pc=0x%llx lr=0x%llx sp=0x%llx klog=%uB\r\n",
	         nuwa_lasthang_reason_str(r->reason),
	         static_cast<unsigned long long>(r->uptime_ns / 1000000000ULL),
	         static_cast<unsigned long long>((r->uptime_ns / 1000000ULL) % 1000ULL),
	         static_cast<unsigned long long>(r->cpu_id),
	         static_cast<unsigned long long>(r->pc),
	         static_cast<unsigned long long>(r->lr),
	         static_cast<unsigned long long>(r->sp),
	         r->klog_len);
	logRingPush(line, strlen(line));
	if (r->hw_valid) {
		const uint64_t ib1 = (static_cast<uint64_t>(r->hw_ib1_hi) << 32) | r->hw_ib1_lo;
		const uint64_t ib2 = (static_cast<uint64_t>(r->hw_ib2_hi) << 32) | r->hw_ib2_lo;
		snprintf(line, sizeof(line),
		         "LH_GPU_HW rbbm=0x%x rptr=0x%x wptr=0x%x ib1=0x%llx(rem=%u) ib2=0x%llx(rem=%u) flt=0x%x ist=0x%x\r\n",
		         r->hw_rbbm, r->hw_rptr, r->hw_wptr,
		         static_cast<unsigned long long>(ib1), r->hw_ib1_rem,
		         static_cast<unsigned long long>(ib2), r->hw_ib2_rem,
		         r->hw_cp_flt, r->hw_cp_ist);
		logRingPush(line, strlen(line));
	}
	snprintf(line, sizeof(line),
	         "LH_STATE flips=%u dir=%u gpu=%uMHz busy=%u%% | FENCE=%u,%u,%u,%u,%u,%u,%u,%u\r\n",
	         r->fps_flips, r->fps_dir, r->gpu_mhz, r->gpu_busy,
	         r->gpu_fence[0], r->gpu_fence[1], r->gpu_fence[2], r->gpu_fence[3],
	         r->gpu_fence[4], r->gpu_fence[5], r->gpu_fence[6], r->gpu_fence[7]);
	logRingPush(line, strlen(line));
	if (withKlog && r->klog_len > 0u) {
		logRingPush("--- LH_KLOG ---\r\n", 17);
		for (uint32_t off = 0u; off < r->klog_len; off += 512u) {
			const uint32_t n = (r->klog_len - off < 512u) ? (r->klog_len - off) : 512u;
			logRingPush(r->klog + off, n);
		}
		logRingPush("\r\n--- END LH_KLOG ---\r\n", 23);
	}
	logRingPush("=== END LAST_HANG ===\r\n", 23);
}

/* Pre-mapped SPMI v7 pointers for zero-allocation panic-to-fastboot (36 KiB total). */
static volatile uint32_t *gPanicSpmiCore = nullptr;
static volatile uint32_t *gPanicSpmiCnfg = nullptr;
static volatile uint32_t *gPanicSpmiObs  = nullptr;
static volatile uint32_t *gPanicSpmiChn  = nullptr;
static int gPanicSpmiApid = -1;

/* Persistent read-only PM8550B PPID=0x729 SPMI Observer + QSCRATCH mappings for hot-plug state machine. */
static IOMemoryMap *gQscratchMap = nullptr;
static volatile uint8_t *gQscratchVa = nullptr;
static IOMemoryMap *gPmicUsbObsMap = nullptr;
static volatile uint8_t *gPmicUsbObsChVa = nullptr;
static int gPmicUsbApid = -1;
static bool gHpEnabled = true;
static NuwaUsbHpMachine gHp = {};

static void initPmicUsbObserver(void) {
	if (gPmicUsbApid >= 0) return;
	IODeviceMemory *mCore = IODeviceMemory::withRange(kSpmiCoreBase, 0x3000u);
	IODeviceMemory *mCnfg = IODeviceMemory::withRange(kSpmiCnfgBase, 0x4000u);
	IOMemoryMap *pCore = mCore ? mCore->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	IOMemoryMap *pCnfg = mCnfg ? mCnfg->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (mCore) mCore->release();
	if (mCnfg) mCnfg->release();
	int foundApid = -1;
	if (pCore && pCnfg && pCore->getLength() >= 0x3000u && pCnfg->getLength() >= 0x4000u &&
	    pCore->getVirtualAddress() != 0 && pCnfg->getVirtualAddress() != 0) {
		volatile uint8_t *vCore = reinterpret_cast<volatile uint8_t *>(pCore->getVirtualAddress());
		volatile uint8_t *vCnfg = reinterpret_cast<volatile uint8_t *>(pCnfg->getVirtualAddress());
		const uint32_t ver = rd32(vCore, 0x0u);
		const uint32_t apids = rd32(vCore, 0x4u) & 0x7FFu;
		if (ver >= 0x70000000u && ver < 0x80000000u && apids > 0u && apids <= 1024u) {
			for (uint32_t i = 0; i < apids; ++i) {
				const uint32_t ppid = (rd32(vCore, 0x2000u + 4u * i) >> 8) & 0xFFFu;
				if (ppid != 0x729u) continue;
				const uint32_t owner = rd32(vCnfg, 4u * i) & 0x7u;
				if (foundApid < 0 || owner == 0u) {
					foundApid = static_cast<int>(i);
				}
			}
		}
	}
	if (pCore) pCore->release();
	if (pCnfg) pCnfg->release();
	if (foundApid < 0) return;

	const uint64_t chOff = static_cast<uint64_t>(foundApid) * 0x20ULL;
	const uint64_t pagePa = (kSpmiObsBase + chOff) & ~0xFFFULL;
	const uint64_t inPage = (kSpmiObsBase + chOff) & 0xFFFULL;
	IODeviceMemory *mObs = IODeviceMemory::withRange(pagePa, 0x1000u);
	IOMemoryMap *pObs = mObs ? mObs->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (mObs) mObs->release();
	if (!pObs || pObs->getLength() < 0x1000u || pObs->getVirtualAddress() == 0 || inPage + 0x20ULL > 0x1000ULL) {
		if (pObs) pObs->release();
		return;
	}
	gPmicUsbObsMap = pObs;
	gPmicUsbObsChVa = reinterpret_cast<volatile uint8_t *>(pObs->getVirtualAddress()) + inPage;
	gPmicUsbApid = foundApid;
}

static bool obsReadByte729(uint8_t regOff, uint8_t *out) {
	if (!gPmicUsbObsChVa || !out) return false;
	const uint32_t cmd = (0x1u << 27) | (static_cast<uint32_t>(regOff) << 4);
	wr32(gPmicUsbObsChVa, 0x00u, cmd);
	for (unsigned t = 0; t < 2000u; ++t) {
		const uint32_t st = rd32(gPmicUsbObsChVa, 0x08u);
		if (st & 0x0Eu) return false;
		if (st & 0x01u) {
			*out = static_cast<uint8_t>(rd32(gPmicUsbObsChVa, 0x18u) & 0xFFu);
			return true;
		}
	}
	return false;
}

static bool readPmicUsbRegs(uint8_t *r6, uint8_t *rA, uint8_t *rB) {
	if (gPmicUsbApid < 0 || !gPmicUsbObsChVa) return false;
	bool ok = false;
	if (1) nuwa_spmi_lock();
	ok = obsReadByte729(0x06u, r6) && obsReadByte729(0x0Au, rA) && obsReadByte729(0x0Bu, rB);
	if (1) nuwa_spmi_unlock();
	return ok;
}

static void setDwc3Pullup(bool enable) {
	if (!gDwc3) return;
	if (!enable) {
		if (gBulkOutArmed && gBulkOutRsc) {
			(void)depCmd(2u, kCmdEndTransfer | (1u << 11) | (gBulkOutRsc << 16), 0u, 0u, 0u);
		}
		if (gBulkInBusy && gBulkInRsc) {
			(void)depCmd(3u, kCmdEndTransfer | (1u << 11) | (gBulkInRsc << 16), 0u, 0u, 0u);
		}
		stopEp0();
		wr32(gDwc3, kDctl, rd32(gDwc3, kDctl) & ~(1u << 31)); /* RunStop = 0 */
		for (unsigned i = 0; i < 30u; ++i) {
			if (rd32(gDwc3, kDsts) & (1u << 22)) break; /* DEVCTRLHLT */
			IOSleep(1);
		}
		gConfigVal = 0u;
		gDtr = false;
		gBulkInBusy = false;
		gBulkOutArmed = false;
		gBulkInRsc = 0u;
		gBulkOutRsc = 0u;
		gCmdLen = 0u;
		uint32_t dcfg = rd32(gDwc3, kDcfg);
		wr32(gDwc3, kDcfg, dcfg & ~(0x7fu << 3));
		wr32(gDwc3, kDalepena, 0x3u);
		/* Drain any stale pre-disconnect events from the ring without re-arming EPs. */
		const uint32_t staleCnt = rd32(gDwc3, kGevntCount) & 0xfffcu;
		if (staleCnt > 0u) {
			gEvtOff = (gEvtOff + staleCnt) & (kEvtRingBytes - 1u);
			wr32(gDwc3, kGevntCount, staleCnt);
		}
		if (gQscratchVa) {
			/* Clear UTMI_OTG_VBUS_VALID (bit 20), keep SW_SESSVLD_SEL (bit 28) so D+ goes clean Hi-Z. */
			uint32_t hpc = rd32(gQscratchVa, kQscratchHsPhyCtrl);
			hpc = (hpc & ~(1u << 20)) | (1u << 28);
			wr32(gQscratchVa, kQscratchHsPhyCtrl, hpc);
		}
	} else {
		if (gQscratchVa) {
			uint32_t hpc = rd32(gQscratchVa, kQscratchHsPhyCtrl);
			hpc |= (1u << 20) | (1u << 28);
			wr32(gQscratchVa, kQscratchHsPhyCtrl, hpc);
			IOSleep(20); /* Let QSCRATCH UTMI_OTG_VBUS_VALID settle into eUSB2 PHY before RunStop=1. */
		}
		gEp0Configured = false;
		gEp0OutArmed = false;
		configureEp0(false);
		queueEp0Setup();
		wr32(gDwc3, kDevten, (1u << 0) | (1u << 1) | (1u << 2));
		wr32(gDwc3, kDctl, rd32(gDwc3, kDctl) | (1u << 31)); /* RunStop = 1 */
	}
}

static void premapPanicSpmi(void) {
	if (gPanicSpmiApid >= 0) return;
	vm_offset_t vaCore = ml_io_map(kSpmiCoreBase, 0x3000u);
	vm_offset_t vaCnfg = ml_io_map(kSpmiCnfgBase, 0x4000u);
	if (!vaCore || !vaCnfg) return;
	struct br_arbiter arb = {
		reinterpret_cast<volatile uint32_t *>(vaCore),
		reinterpret_cast<volatile uint32_t *>(vaCnfg),
		0u
	};
	struct br_found found = {};
	if (br_find(&arb, &found) != 0 || found.apid < 0) return;
	const uint64_t obsOff  = static_cast<uint64_t>(found.apid) * 0x20ULL;
	const uint64_t obsBase = (kSpmiObsBase + obsOff) & ~0xFFFULL;
	const uint64_t chnOff  = static_cast<uint64_t>(found.apid) * 0x1000ULL;
	vm_offset_t vaObsPage  = ml_io_map(obsBase, 0x1000u);
	vm_offset_t vaChnPage  = ml_io_map(kSpmiChnlsBase + chnOff, 0x1000u);
	if (!vaObsPage || !vaChnPage) return;
	gPanicSpmiCore = reinterpret_cast<volatile uint32_t *>(vaCore);
	gPanicSpmiCnfg = reinterpret_cast<volatile uint32_t *>(vaCnfg);
	gPanicSpmiObs  = reinterpret_cast<volatile uint32_t *>(vaObsPage + ((kSpmiObsBase + obsOff) & 0xFFFULL) - obsOff);
	gPanicSpmiChn  = reinterpret_cast<volatile uint32_t *>(vaChnPage - chnOff);
	__atomic_store_n(&gPanicSpmiApid, found.apid, __ATOMIC_RELEASE);
}

/* Early-panic recovery hook called from osfmk/kern/debug.c (default ON, opt-out via
 * nuwa-panic-fastboot=0). Busy-waits 3s on cntpct_el0 so the panic screen is readable,
 * uses pre-mapped SPMI pages (or falls back to minimal 36 KiB ml_io_map for pre-IOKit
 * panics) to write PMIC SDAM 0x7148, and issues PSCI_1_1_FN64_SYSTEM_RESET2. */
extern "C" void nuwa_panic_reboot_fastboot(void) {
	static volatile uint32_t gInPanicFastboot = 0;
	if (__atomic_exchange_n(&gInPanicFastboot, 1u, __ATOMIC_ACQ_REL) != 0u) {
		return;
	}
	nuwa_lasthang_capture_lockless(NUWA_LH_REASON_PANIC);
	if (&boot_log_panic_flush != nullptr) {
		boot_log_panic_flush();
	}
	uint64_t freq = 0, t0 = 0, now = 0;
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
	__asm__ volatile("mrs %0, cntpct_el0" : "=r"(t0));
	if (freq == 0) freq = 19200000ULL;
	const uint64_t waitTicks = freq * 3ULL;
	do {
		__asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
	} while ((now - t0) < waitTicks);

	int apid = __atomic_load_n(&gPanicSpmiApid, __ATOMIC_ACQUIRE);
	if (apid >= 0 && gPanicSpmiCore && gPanicSpmiCnfg && gPanicSpmiObs && gPanicSpmiChn) {
		struct br_arbiter arb = { gPanicSpmiCore, gPanicSpmiCnfg, 0u };
		uint8_t before = 0, after = 0;
		(void)br_set_bootloader(gPanicSpmiObs, gPanicSpmiChn, &arb, apid, &before, &after);
	} else {
		vm_offset_t vaCore = ml_io_map(kSpmiCoreBase, 0x3000u);
		vm_offset_t vaCnfg = ml_io_map(kSpmiCnfgBase, 0x4000u);
		if (vaCore && vaCnfg) {
			struct br_arbiter arb = {
				reinterpret_cast<volatile uint32_t *>(vaCore),
				reinterpret_cast<volatile uint32_t *>(vaCnfg),
				0u
			};
			struct br_found found = {};
			if (br_find(&arb, &found) == 0 && found.apid >= 0) {
				const uint64_t obsOff  = static_cast<uint64_t>(found.apid) * 0x20ULL;
				const uint64_t obsBase = (kSpmiObsBase + obsOff) & ~0xFFFULL;
				const uint64_t chnOff  = static_cast<uint64_t>(found.apid) * 0x1000ULL;
				vm_offset_t vaObsPage  = ml_io_map(obsBase, 0x1000u);
				vm_offset_t vaChnPage  = ml_io_map(kSpmiChnlsBase + chnOff, 0x1000u);
				if (vaObsPage && vaChnPage) {
					volatile uint32_t *obsPtr = reinterpret_cast<volatile uint32_t *>(
					    vaObsPage + ((kSpmiObsBase + obsOff) & 0xFFFULL) - obsOff);
					volatile uint32_t *chnPtr = reinterpret_cast<volatile uint32_t *>(
					    vaChnPage - chnOff);
					uint8_t before = 0, after = 0;
					(void)br_set_bootloader(obsPtr, chnPtr, &arb, found.apid, &before, &after);
				}
			}
		}
	}
	if (::nuwa_audio_reboot_quiesce) ::nuwa_audio_reboot_quiesce(1);
	register uint64_t x0 __asm__("x0") = 0xc4000012ULL; /* PSCI_1_1_FN64_SYSTEM_RESET2 */
	register uint64_t x1 __asm__("x1") = 0;             /* SYSTEM_WARM_RESET */
	register uint64_t x2 __asm__("x2") = 0;
	register uint64_t x3 __asm__("x3") = 0;
	__asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) ::
	                 "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10",
	                 "x11", "x12", "x13", "x14", "x15", "x16", "x17");
}

static uint32_t smmuRd(void *ctx, unsigned off) {
	return rd32(reinterpret_cast<volatile uint8_t *>(ctx), off);
}

static void smmuWr(void *ctx, unsigned off, uint32_t val) {
	wr32(reinterpret_cast<volatile uint8_t *>(ctx), off, val);
}

static void dwc3ReinitController(void) {
	if (!gDwc3) return;
	setDwc3Pullup(false);
	wr32(gDwc3, kDevten, 0u);
	wr32(gDwc3, kDctl, (1u << 30)); /* CSftRst */
	for (unsigned i = 0; i < 50u; ++i) {
		if ((rd32(gDwc3, kDctl) & (1u << 30)) == 0u) break;
		IOSleep(1);
	}
	uint32_t gctl = rd32(gDwc3, kGctl);
	gctl = (gctl & ~(3u << 12)) | (2u << 12) | 1u;
	wr32(gDwc3, kGctl, gctl);
	uint32_t phy2 = rd32(gDwc3, kGusb2PhyCfg);
	phy2 &= ~((1u << 6) | (1u << 8));
	wr32(gDwc3, kGusb2PhyCfg, phy2);
	uint32_t dcfg = rd32(gDwc3, kDcfg);
	dcfg &= ~(0x7u | (0x7fu << 3) | (0x1fu << 17));
	dcfg |= (4u << 17);
	wr32(gDwc3, kDcfg, dcfg);
	gEvtOff = 0u;
	wr32(gDwc3, kGevntAdrLo, static_cast<uint32_t>((gDmaPa + kEvtRingOff) & 0xffffffffu));
	wr32(gDwc3, kGevntAdrHi, static_cast<uint32_t>((gDmaPa + kEvtRingOff) >> 32));
	const uint32_t gevntSiz = (gDwc3IrqEnabled && nuwa_dwc3_irq_should_rearm(&gDwc3Irq))
		? kEvtRingBytes : (kEvtRingBytes | (1u << 31));
	wr32(gDwc3, kGevntSiz, gevntSiz);
	wr32(gDwc3, kGevntCount, 0u);
	gUsbSuspended = false;
	IOSleep(450);
	setDwc3Pullup(true);
}

static void usbDebugThread(void *, wait_result_t) {
	uint32_t tick = 0;
	uint64_t fpsWinStartNs = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &fpsWinStartNs);
	uint32_t fpsWinFlips = __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED);
	uint32_t fpsWinDir = native_legacy_direct[0];
	constexpr uint32_t kFpsHistCap = 64u;
	uint32_t fpsHist[kFpsHistCap] = {};
	uint32_t fpsHistWr = 0;
	uint32_t fpsHistCnt = 0;
	uint32_t reenumCount = 0;
	uint64_t lastReenumNs = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &lastReenumNs);
	nuwa_dwc3_recovery_init(&gDwc3Rec, lastReenumNs);
	uint64_t lastHpNs = 0;
	uint32_t seenFpsReset = 0, lastTracedFlips = 0;
	for (;;) {
		const uint32_t act = __atomic_load_n(&gRebootAction, __ATOMIC_ACQUIRE);
		if (act != 0u) {
			executeReboot(act);
			__atomic_store_n(&gRebootAction, 0u, __ATOMIC_RELEASE);
		}
		if (gHpEnabled && gPmicUsbApid >= 0 && gDwc3) {
			uint64_t nowHpNs = 0;
			absolutetime_to_nanoseconds(mach_absolute_time(), &nowHpNs);
			if (nowHpNs >= lastHpNs + 120000000ULL) {
				lastHpNs = nowHpNs;
				uint8_t r6 = 0, rA = 0, rB = 0;
				if (readPmicUsbRegs(&r6, &rA, &rB)) {
					const NuwaUsbHpAction hpAct = nuwa_usb_hp_step(&gHp, r6, rA, rB, nowHpNs);
					if (hpAct == kNuwaHpActDisconnect) {
						setDwc3Pullup(false);
						reenumCount = 0;
					} else if (hpAct == kNuwaHpActConnect) {
						setDwc3Pullup(true);
						reenumCount = 0;
					}
				}
			}
		}
		processEvents();
		tickInject();
		if (gConfigVal) {
			uint64_t nowRecNs = 0;
			absolutetime_to_nanoseconds(mach_absolute_time(), &nowRecNs);
			(void)nuwa_dwc3_recovery_eval(
				&gDwc3Rec, nowRecNs,
				(!gHpEnabled || gHp.state == kNuwaHpHostData),
				true, gUsbSuspended, static_cast<uint32_t>(gEp0State),
				gEvtTotal, __atomic_load_n(&gBusResets, __ATOMIC_RELAXED));
			runPendingOp();
			reenumCount = 0;
			armBulkOut();
			kickBulkIn();
		} else if (gDwc3) {
			uint64_t nowRecNs = 0;
			absolutetime_to_nanoseconds(mach_absolute_time(), &nowRecNs);
			const bool vbusData = (!gHpEnabled || gHp.state == kNuwaHpHostData);
			const enum nuwa_dwc3_rec_action recAct = nuwa_dwc3_recovery_eval(
				&gDwc3Rec, nowRecNs, vbusData, false, gUsbSuspended,
				static_cast<uint32_t>(gEp0State), gEvtTotal,
				__atomic_load_n(&gBusResets, __ATOMIC_RELAXED));
			if (recAct == NUWA_DWC3_REC_L1_SOFT_RECONN) {
				++reenumCount;
				setDwc3Pullup(false);
				IOSleep(450);
				setDwc3Pullup(true);
			} else if (recAct == NUWA_DWC3_REC_L2_REINIT_CTRL) {
				++reenumCount;
				dwc3ReinitController();
			}
			(void)lastReenumNs;
			(void)reenumCount;
		}
		{
			const uint32_t rs = __atomic_load_n(&gFpsResetSeq, __ATOMIC_ACQUIRE);
			if (rs != seenFpsReset) {
				seenFpsReset = rs;
				fpsHistWr = 0;
				fpsHistCnt = 0;
				fpsWinFlips = __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED);
				fpsWinDir = __atomic_load_n(&native_legacy_direct[0], __ATOMIC_RELAXED);
				absolutetime_to_nanoseconds(mach_absolute_time(), &fpsWinStartNs);
			}
			/* DPU cat=4 trace events are now emitted directly from NativeLegacyDisplay::latchTick/retireSwap. */
			(void)lastTracedFlips;
		}
		if ((++tick & 0x3fu) == 0u) {
			uint64_t nowNs = 0;
			absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
			if (nowNs >= fpsWinStartNs + 1000000000ULL) {
				const uint64_t dtNs = nowNs - fpsWinStartNs;
				const uint32_t curFlips = __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED);
				const uint32_t curDir = __atomic_load_n(&native_legacy_direct[0], __ATOMIC_RELAXED);
				const uint32_t dFlips = curFlips - fpsWinFlips;
				const uint32_t dDir = curDir - fpsWinDir;
				const uint32_t curFps10 = static_cast<uint32_t>((uint64_t(dFlips) * 10000000000ULL) / dtNs);
				const uint32_t curDir10 = static_cast<uint32_t>((uint64_t(dDir) * 10000000000ULL) / dtNs);
				__atomic_store_n(&gDispFpsX10, curFps10, __ATOMIC_RELAXED);
				__atomic_store_n(&gDirFpsX10, curDir10, __ATOMIC_RELAXED);
				if (curFps10 > __atomic_load_n(&gPeakFpsX10, __ATOMIC_RELAXED))
					__atomic_store_n(&gPeakFpsX10, curFps10, __ATOMIC_RELAXED);
				if (curDir10 > __atomic_load_n(&gPeakDirFpsX10, __ATOMIC_RELAXED))
					__atomic_store_n(&gPeakDirFpsX10, curDir10, __ATOMIC_RELAXED);
				if (dFlips >= 5u) {
					fpsHist[fpsHistWr] = curFps10;
					fpsHistWr = (fpsHistWr + 1u) % kFpsHistCap;
					if (fpsHistCnt < kFpsHistCap) ++fpsHistCnt;
					uint64_t sum = 0;
					uint32_t minFps10 = curFps10;
					for (uint32_t i = 0; i < fpsHistCnt; ++i) {
						const uint32_t v = fpsHist[i];
						sum += v;
						if (v < minFps10) minFps10 = v;
					}
					__atomic_store_n(&gAvgFpsX10, static_cast<uint32_t>(sum / fpsHistCnt), __ATOMIC_RELAXED);
					__atomic_store_n(&gLow1FpsX10, minFps10, __ATOMIC_RELAXED);
				}
				fpsWinStartNs = nowNs;
				fpsWinFlips = curFlips;
				fpsWinDir = curDir;
			}
			const uint32_t dsts = gDwc3 ? rd32(gDwc3, kDsts) : 0u;
			snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row),
			         "USB cfg=%u dtr=%u ev=%u tx=%u rx=%u ds=%x hp=%u/%u/%x/%x/%u/%u/%u",
			         gConfigVal, gDtr ? 1u : 0u, gEvtTotal, gTxBytes, gRxBytes, dsts & 0xffffffu,
			         gHp.state, static_cast<unsigned>(gHp.lastVbus),
			         static_cast<unsigned>(gHp.lastApsdSts), static_cast<unsigned>(gHp.lastApsdRes),
			         gHp.attachCnt, gHp.unplugCnt, gHp.dcpCnt);
		}
		const bool irqArmed = gDwc3IrqEnabled && nuwa_dwc3_irq_should_rearm(&gDwc3Irq);
		if (irqArmed && gDwc3) {
			wr32(gDwc3, kGevntSiz, kEvtRingBytes);
		}
		const bool hasPend = (__atomic_load_n(&gPendOp, __ATOMIC_ACQUIRE) != kPendNone) ||
		                     (__atomic_load_n(&gRebootAction, __ATOMIC_ACQUIRE) != 0u) ||
		                     (gConfigVal && !gBulkInBusy &&
		                      __atomic_load_n(&gLogWr, __ATOMIC_ACQUIRE) != __atomic_load_n(&gLogRd, __ATOMIC_ACQUIRE));
		const uint32_t pollMs = nuwa_usb_poll_sleep_ms(
			(gConfigVal && gDtr) ? 1u : 0u,
			(gInject.mode != 0u) ? 1u : 0u,
			(&nuwa_panel_is_sleeping && nuwa_panel_is_sleeping()) ? 1u : 0u);
		const uint32_t waitMs = nuwa_dwc3_wait_timeout_ms(
			irqArmed, (gConfigVal && gDtr), (gInject.mode != 0u),
			(&nuwa_panel_is_sleeping && nuwa_panel_is_sleeping()),
			hasPend, pollMs);
		if (waitMs > 0u) {
			if (irqArmed) {
				const uint32_t seenSeq = __atomic_load_n(&gUsbWakeSeq, __ATOMIC_ACQUIRE);
				assert_wait_timeout((event_t)&gUsbWakeSeq, THREAD_UNINT, waitMs, 1000000u);
				const bool workNow = (__atomic_load_n(&gPendOp, __ATOMIC_ACQUIRE) != kPendNone) ||
				                     (__atomic_load_n(&gRebootAction, __ATOMIC_ACQUIRE) != 0u) ||
				                     (gDwc3 && (rd32(gDwc3, kGevntCount) & 0xfffcu) != 0u);
				if (nuwa_dwc3_should_skip_block(seenSeq, __atomic_load_n(&gUsbWakeSeq, __ATOMIC_ACQUIRE), workNow)) {
					clear_wait(current_thread(), THREAD_AWAKENED);
				} else {
					thread_block(THREAD_CONTINUE_NULL);
				}
			} else {
				IOSleep(waitMs);
			}
		}
	}
}

}  // namespace

extern "C" void nuwa_usb_log_putc(char c) {
	logRingPush(&c, 1u);
}

extern "C" void nuwa_usb_log_write(const char *s, size_t n) {
	if (s && n) logRingPush(s, n);
}

extern "C" void nuwa_usb_debug_install(void) {
	if (gStarted) return;
	gStarted = true;

	unsigned en = 1u;
	(void)PE_parse_boot_argn("nuwa-usb", &en, sizeof(en));
	if (!en) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB off");
		return;
	}

	/* 1. Verify GCC USB30_PRIM GDSC & clocks are ON before touching DWC3 MMIO. */
	uint32_t gdsc = 0, mCbcr = 0x80000000u, aCbcr = 0x80000000u;
	if (IODeviceMemory *m = IODeviceMemory::withRange(kGccUsbBase, 0x1000u)) {
		if (IOMemoryMap *mp = m->map(kIOMapAnywhere | kIOMapInhibitCache)) {
			volatile uint8_t *b = reinterpret_cast<volatile uint8_t *>(mp->getVirtualAddress());
			if (b && mp->getLength() >= 0x1000u) {
				gdsc  = rd32(b, 0x004u);
				mCbcr = rd32(b, 0x018u);
				aCbcr = rd32(b, 0x088u);
			}
			mp->release();
		}
		m->release();
	}
	if (((gdsc & 0x80000000u) == 0u) || ((mCbcr & 0x80000000u) != 0u) || ((aCbcr & 0x80000000u) != 0u)) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row),
		         "USB gated g=%x m=%x a=%x", gdsc >> 24, mCbcr >> 24, aCbcr >> 24);
		return;
	}

	/* 2. Map DWC3 and verify GSNPSID. */
	gDwc3Mem = IODeviceMemory::withRange(kDwc3Base, kDwc3Size);
	gDwc3Map = gDwc3Mem ? gDwc3Mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (!gDwc3Map || !gDwc3Map->getVirtualAddress() || gDwc3Map->getLength() < kDwc3Size) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB dwc3 map fail");
		return;
	}
	gDwc3 = reinterpret_cast<volatile uint8_t *>(gDwc3Map->getVirtualAddress());
	const uint32_t snpsid = rd32(gDwc3, kGsnpsid);
	const uint32_t hi = snpsid & 0xffff0000u;
	if (hi != 0x55330000u && hi != 0x33310000u && hi != 0x33320000u) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB bad id=%08x", snpsid);
		return;
	}

	/* 3. Quiesce UEFI DWC3 cleanly before touching apps-smmu or DMA. */
	wr32(gDwc3, kDevten, 0u);
	wr32(gDwc3, kDctl, rd32(gDwc3, kDctl) & ~(1u << 31));
	for (unsigned i = 0; i < 50u; ++i) {
		if (rd32(gDwc3, kDsts) & (1u << 22)) break;
		IOSleep(1);
	}
	wr32(gDwc3, kDctl, (1u << 30)); /* CSftRst */
	for (unsigned i = 0; i < 50u; ++i) {
		if ((rd32(gDwc3, kDctl) & (1u << 30)) == 0u) break;
		IOSleep(1);
	}

	/* 4. Allocate 64 KiB 36-bit page-aligned physically contiguous DMA buffer
	 * (matches apps-smmu iova-width=36 & NuwaTouchProbe; nuwa RAM sits above 4 GiB). */
	gDmaDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
	    kernel_task, (IOOptionBits)kIODirectionInOut | (IOOptionBits)kIOMemoryPhysicallyContiguous,
	    kDmaBufBytes, 0x0000000FFFFFF000ULL);
	if (!gDmaDesc || gDmaDesc->prepare() != kIOReturnSuccess) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB dma alloc fail");
		return;
	}
	gDmaVa = reinterpret_cast<uint8_t *>(gDmaDesc->getBytesNoCopy());
	IOByteCount segLen = 0;
	gDmaPa = gDmaDesc->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone);
	if (!gDmaVa || !gDmaPa || segLen < kDmaBufBytes) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB dma seg fail");
		return;
	}
	memset(gDmaVa, 0, kDmaBufBytes);
	dmaClean(gDmaVa, kDmaBufBytes);

	/* 5. Configure apps-smmu SID 0x40 shared bypass via bounded SmmuBypass.h.
	 * UEFI fastboot often leaves an exact (mask==0) SMR entry for SID 0x40 pointing
	 * at UEFI's own context bank. Because DWC3 is already quiesced (RunStop=0 + CSftRst),
	 * we can safely repoint that exact SID 0x40 slot to the shared bypass bank. */
	const char *smmuErr = "smmu map";
	if (IODeviceMemory *sm = IODeviceMemory::withRange(kAppsSmmuBase, kAppsSmmuSize)) {
		if (IOMemoryMap *smp = sm->map(kIOMapAnywhere | kIOMapInhibitCache)) {
			if (smp->getVirtualAddress() && smp->getLength() >= kAppsSmmuSize) {
				AppsSmmuLock smmuLock;
				struct smmu_io sio = {
					reinterpret_cast<void *>(smp->getVirtualAddress()),
					smmuRd,
					smmuWr
				};
				struct smmu_plan plan = smmu_plan_bypass(&sio, kUsbSmmuSid, gDmaPa, kDmaBufBytes);
				if (plan.error && strcmp(plan.error, "conflicting stream mapping") == 0 &&
				    plan.slot < 128u) {
					const uint32_t idr0 = smmuRd(sio.ctx, 0x20u);
					const uint32_t idr1 = smmuRd(sio.ctx, 0x24u);
					unsigned count = idr0 & 0xffu;
					if (count > 128u) count = 128u;
					const unsigned banks = idr1 & 0xffu;
					const unsigned pages = 1u << (((idr1 >> 28) & 7u) + 1u);
					unsigned exactMatches = 0u, otherMatches = 0u;
					for (unsigned i = 0; i < count; ++i) {
						const uint32_t smr = smmuRd(sio.ctx, 0x800u + 4u * i);
						if ((smr & 0x80000000u) == 0u) continue;
						const uint32_t mask = (smr >> 16) & 0x7fffu;
						if (((smr ^ kUsbSmmuSid) & 0x7fffu & ~mask) == 0u) {
							if (mask == 0u && i == plan.slot) ++exactMatches;
							else ++otherMatches;
						}
					}
					if (exactMatches == 1u && otherMatches == 0u && banks >= 2u &&
					    (pages + banks) * 4096u <= kAppsSmmuSize) {
						const unsigned bank = banks - 1u;
						const unsigned cb = (pages + bank) * 4096u;
						const uint32_t sctlr = smmuRd(sio.ctx, cb);
						const uint32_t cbar  = smmuRd(sio.ctx, 0x1000u + 4u * bank);
						const uint32_t cba2r = smmuRd(sio.ctx, 0x1800u + 4u * bank);
						if ((sctlr & 1u) == 0u) {
							if (!(sctlr == 0u && cbar == 0x10000u && cba2r == 1u)) {
								smmuWr(sio.ctx, cb, 0u);
								smmuWr(sio.ctx, 0x1800u + 4u * bank, 1u);
								smmuWr(sio.ctx, 0x1000u + 4u * bank, 0x10000u);
							}
							if (smmuRd(sio.ctx, cb) == 0u &&
							    smmuRd(sio.ctx, 0x1800u + 4u * bank) == 1u &&
							    smmuRd(sio.ctx, 0x1000u + 4u * bank) == 0x10000u) {
								smmuWr(sio.ctx, 0x800u + 4u * plan.slot, 0u);
								smmuWr(sio.ctx, 0xc00u + 4u * plan.slot, bank);
								smmuWr(sio.ctx, 0x800u + 4u * plan.slot, 0x80000000u | kUsbSmmuSid);
								if (smmuRd(sio.ctx, 0x800u + 4u * plan.slot) == (0x80000000u | kUsbSmmuSid) &&
								    smmuRd(sio.ctx, 0xc00u + 4u * plan.slot) == bank) {
									smmuErr = nullptr;
								} else {
									smmuErr = "SMMU repoint readback";
								}
							} else {
								smmuErr = "SMMU repoint bank readback";
							}
						} else {
							smmuErr = "SMMU top bank active";
						}
					} else {
						smmuErr = plan.error;
					}
				} else {
					smmuErr = smmu_configure_bypass(&sio, &plan, kUsbSmmuSid);
				}
			}
			smp->release();
		}
		sm->release();
	}
	if (smmuErr) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB smmu: %.60s", smmuErr);
		return;
	}

	/* 6. Map QSCRATCH persistently and discover read-only PM8550B PPID=0x729 SPMI Observer
	 * for the DWC3 hot-plug VBUS/APSD state machine (zero PM8550B register writes). */
	if (IODeviceMemory *qm = IODeviceMemory::withRange(kQscratchBase, kQscratchSize)) {
		IOMemoryMap *qmp = qm->map(kIOMapAnywhere | kIOMapInhibitCache);
		qm->release();
		if (qmp && qmp->getVirtualAddress() && qmp->getLength() >= kQscratchSize) {
			gQscratchMap = qmp;
			gQscratchVa = reinterpret_cast<volatile uint8_t *>(qmp->getVirtualAddress());
		} else if (qmp) {
			qmp->release();
		}
	}
	unsigned hpArg = 1u;
	(void)PE_parse_boot_argn("nuwa-usb-hotplug", &hpArg, sizeof(hpArg));
	gHpEnabled = (hpArg != 0u);
	unsigned forceArg = 0u;
	(void)PE_parse_boot_argn("nuwa-usb-force", &forceArg, sizeof(forceArg));
	gHp.forcePullup = (forceArg != 0u) ? 1u : 0u;
	if (gHpEnabled) {
		initPmicUsbObserver();
	}

	/* Keep D+ released (RunStop=0, wait DEVCTRLHLT, VBUS_VALID=0) until APSD completes on initial boot. */
	wr32(gDwc3, kDctl, rd32(gDwc3, kDctl) & ~(1u << 31));
	for (unsigned i = 0; i < 30u; ++i) {
		if (rd32(gDwc3, kDsts) & (1u << 22)) break; /* DEVCTRLHLT */
		IOSleep(1);
	}
	if (gQscratchVa) {
		uint32_t hpc = rd32(gQscratchVa, kQscratchHsPhyCtrl);
		hpc = (hpc & ~(1u << 20)) | (1u << 28);
		wr32(gQscratchVa, kQscratchHsPhyCtrl, hpc);
	}
	/* Minimum clean SE0 disconnect window (450 ms) so BC 1.2 hub + host xHCI fully detach
	 * previous UEFI fastboot device even if APSD_DONE is already 1 on warm reboot. */
	IOSleep(450);

	/* 7. Initialize DWC3 High-Speed Device Mode (preserving UEFI eUSB2 PHY & PM8550B repeater). */
	uint32_t gctl = rd32(gDwc3, kGctl);
	gctl = (gctl & ~(3u << 12)) | (2u << 12) | 1u; /* PRTCAPDIR=Device, DSBLCLKGTNG=1 */
	wr32(gDwc3, kGctl, gctl);

	uint32_t phy2 = rd32(gDwc3, kGusb2PhyCfg);
	phy2 &= ~((1u << 6) | (1u << 8)); /* clear SUSPHY, ENBLSLPM per nuwa DT */
	wr32(gDwc3, kGusb2PhyCfg, phy2);

	/* High-Speed (DEVSPD = 0), addr = 0, NUMP = 4. */
	uint32_t dcfg = rd32(gDwc3, kDcfg);
	dcfg &= ~(0x7u | (0x7fu << 3) | (0x1fu << 17));
	dcfg |= (4u << 17);
	wr32(gDwc3, kDcfg, dcfg);

	/* Program Event Buffer 0 masked first; unmask only after GIC SPI 0x85 attaches. */
	gEvtOff = 0u;
	wr32(gDwc3, kGevntAdrLo, static_cast<uint32_t>((gDmaPa + kEvtRingOff) & 0xffffffffu));
	wr32(gDwc3, kGevntAdrHi, static_cast<uint32_t>((gDmaPa + kEvtRingOff) >> 32));
	wr32(gDwc3, kGevntSiz, kEvtRingBytes | (1u << 31));
	wr32(gDwc3, kGevntCount, 0u);
	unsigned useIrqArg = 1u;
	(void)PE_parse_boot_argn("nuwa-usb-irq", &useIrqArg, sizeof(useIrqArg));
	nuwa_dwc3_irq_init(&gDwc3Irq, useIrqArg != 0u);
	if (useIrqArg != 0u && &armcpu_spi_share != nullptr) {
		if (armcpu_spi_share(kDwc3SpiIntid, dwc3EventIrq, nullptr) == 0) {
			gDwc3IrqEnabled = true;
			wr32(gDwc3, kGevntSiz, kEvtRingBytes);
		} else {
			nuwa_dwc3_irq_init(&gDwc3Irq, false);
		}
	} else {
		nuwa_dwc3_irq_init(&gDwc3Irq, false);
	}

	/* Wait for PM8550B APSD_DONE (max 800 ms) before pulling D+ up on SDP/CDP; skip pull-up on DCP/unplugged. */
	bool startConnect = true;
	if (gHpEnabled && gPmicUsbApid >= 0) {
		startConnect = false;
		uint64_t t0Ns = 0;
		absolutetime_to_nanoseconds(mach_absolute_time(), &t0Ns);
		for (unsigned w = 0; w < 45u; ++w) {
			uint64_t nowNs = 0;
			absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
			uint8_t r6 = 0, rA = 0, rB = 0;
			if (!readPmicUsbRegs(&r6, &rA, &rB)) {
				startConnect = true;
				gHp.state = kNuwaHpHostData;
				gHp.attachCnt++;
				break;
			}
			const NuwaUsbHpAction act = nuwa_usb_hp_step(&gHp, r6, rA, rB, nowNs);
			if (act == kNuwaHpActConnect) {
				startConnect = true;
				break;
			}
			if (gHp.state == kNuwaHpUnplugged || gHp.state == kNuwaHpWallDcp) {
				break;
			}
			if (nowNs >= t0Ns + kNuwaApsdTimeoutNs) {
				startConnect = true;
				gHp.state = kNuwaHpHostData;
				gHp.attachCnt++;
				break;
			}
			IOSleep(20);
		}
	} else {
		unsigned cdpDelayMs = 500u;
		(void)PE_parse_boot_argn("nuwa-usb-cdp-delay-ms", &cdpDelayMs, sizeof(cdpDelayMs));
		if (cdpDelayMs > 2000u) cdpDelayMs = 2000u;
		if (cdpDelayMs > 0u) IOSleep(cdpDelayMs);
	}
	if (startConnect) {
		setDwc3Pullup(true);
	}

	premapPanicSpmi();
	initLastHangRamoops();
	const char *hello = "\r\n[nuwa-usb-debug] DWC3 HS CDC-ACM ready (cmds: ping|status|reboot|reboot-fastboot)\r\n";
	logRingPush(hello, strlen(hello));
	snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB id=%x up", snpsid & 0xffffu);

	thread_t th = nullptr;
	if (kernel_thread_start(usbDebugThread, nullptr, &th) == KERN_SUCCESS) {
		thread_deallocate(th);
	}
}

extern "C" int32_t nuwa_usb_vbus_state(void) {
	if (gPmicUsbApid < 0 || !gPmicUsbObsChVa) return -1;
	return __atomic_load_n(&gHp.lastVbus, __ATOMIC_RELAXED) ? 1 : 0;
}
