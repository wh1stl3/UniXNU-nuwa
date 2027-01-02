#!/usr/bin/env bash
# Unified host C/C++ ASan+UBSan+-Werror unit test runner.
# Shared by local verification and .github/workflows/ci.yml to eliminate drift.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BOARD_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
cd "${BOARD_ROOT}"

TMP_BIN="$(mktemp /tmp/nuwa_host_test.XXXXXX)"
TMP_SRC="$(mktemp /tmp/nuwa_asan_smoke.XXXXXX.c)"
trap 'rm -f "${TMP_BIN}" "${TMP_SRC}"' EXIT

printf 'int main(void) { return 0; }\n' > "${TMP_SRC}"

asan_smoke_ok() {
  local compiler="$1"
  local kind="$2"
  if ! command -v "${compiler}" >/dev/null 2>&1; then
    return 1
  fi
  if [ "${kind}" = "cxx" ]; then
    "${compiler}" -O1 -fsanitize=address,undefined -x c++ "${TMP_SRC}" -o "${TMP_BIN}" >/dev/null 2>&1 || return 1
  else
    "${compiler}" -O1 -fsanitize=address,undefined "${TMP_SRC}" -o "${TMP_BIN}" >/dev/null 2>&1 || return 1
  fi
  "${TMP_BIN}" >/dev/null 2>&1
}

select_cc() {
  if [ -n "${NUWA_HOST_CC:-}" ]; then
    if ! asan_smoke_ok "${NUWA_HOST_CC}" c; then
      echo "ERROR: NUWA_HOST_CC=${NUWA_HOST_CC} failed ASan+UBSan smoke test" >&2
      exit 1
    fi
    HOST_CC="${NUWA_HOST_CC}"
    return
  fi
  if [ -r /proc/sys/vm/mmap_rnd_bits ]; then
    local rnd_bits
    rnd_bits="$(cat /proc/sys/vm/mmap_rnd_bits 2>/dev/null || echo 0)"
    if [ "${rnd_bits}" -ge 30 ] 2>/dev/null && command -v gcc >/dev/null 2>&1; then
      if asan_smoke_ok gcc c; then
        HOST_CC="gcc"
        return
      fi
    fi
  fi
  for cand in clang gcc cc; do
    if asan_smoke_ok "${cand}" c; then
      HOST_CC="${cand}"
      return
    fi
  done
  echo "ERROR: no working C compiler with ASan+UBSan found (tried clang, gcc, cc)" >&2
  exit 1
}

select_cxx() {
  if [ -n "${NUWA_HOST_CXX:-}" ]; then
    if ! asan_smoke_ok "${NUWA_HOST_CXX}" cxx; then
      echo "ERROR: NUWA_HOST_CXX=${NUWA_HOST_CXX} failed ASan+UBSan smoke test" >&2
      exit 1
    fi
    HOST_CXX="${NUWA_HOST_CXX}"
    return
  fi
  local first_list="clang++ g++ c++"
  if [ "${HOST_CC}" = "gcc" ]; then
    first_list="g++ clang++ c++"
  fi
  for cand in ${first_list}; do
    if asan_smoke_ok "${cand}" cxx; then
      HOST_CXX="${cand}"
      return
    fi
  done
  HOST_CXX=""
}

select_cc
select_cxx
echo "Host test toolchain: CC=${HOST_CC} CXX=${HOST_CXX:-<none>}"

PASS_COUNT=0
SKIP_COUNT=0

run_c_test() {
  local name="$1"
  shift
  echo "=== ${name} ==="
  "${HOST_CC}" -O2 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Ipackage -Ipackage/common -Ipackage/nuwa-touch "$@" -o "${TMP_BIN}"
  "${TMP_BIN}"
  PASS_COUNT=$((PASS_COUNT + 1))
}

run_cxx_test() {
  local name="$1"
  shift
  if [ -z "${HOST_CXX}" ]; then
    echo "=== ${name} ==="
    echo "SKIP: no working C++ compiler with ASan+UBSan"
    SKIP_COUNT=$((SKIP_COUNT + 1))
    return
  fi
  echo "=== ${name} ==="
  "${HOST_CXX}" -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -std=c++17 "$@" -o "${TMP_BIN}"
  "${TMP_BIN}"
  PASS_COUNT=$((PASS_COUNT + 1))
}

run_c_test test_battery_wake_policy_host tests/test_battery_wake_policy_host.c
run_c_test test_nuwa_audio_guard_host tests/test_nuwa_audio_guard_host.c package/NuwaCs35l41.c -lm
run_c_test test_nuwa_audio_shutdown_host tests/test_nuwa_audio_shutdown_host.c
run_c_test test_nuwa_bt_sleep_policy_host tests/test_nuwa_bt_sleep_policy_host.c
run_c_test test_nuwa_button_core_host tests/test_nuwa_button_core_host.c
run_c_test test_nuwa_charge_policy_host tests/test_nuwa_charge_policy_host.c package/ShengBattmgr.c
run_c_test test_nuwa_charge_auth_host tests/test_nuwa_charge_auth_host.c package/ShengChargeAuth.c
run_c_test test_nuwa_cpumon_policy_host tests/test_nuwa_cpumon_policy_host.c
run_c_test test_nuwa_ftm5_irq_host tests/test_nuwa_ftm5_irq_host.c
run_c_test test_nuwa_gpu_ledger_host tests/test_nuwa_gpu_ledger_host.c
run_c_test test_nuwa_haptics_host tests/test_nuwa_haptics_host.c
run_c_test test_nuwa_rest_policy_host tests/test_nuwa_rest_policy_host.c
run_c_test test_nuwa_touch_edge_host tests/test_nuwa_touch_edge_host.c
run_c_test test_nuwa_wake_ramp_host tests/test_nuwa_wake_ramp_host.c
run_c_test test_nuwa_backlight_curve_host tests/test_nuwa_backlight_curve_host.c
run_c_test test_nuwa_power_opt_host tests/test_nuwa_power_opt_host.c
run_c_test test_nuwa_wifi_scan_cursor_host tests/test_nuwa_wifi_scan_cursor_host.c
run_c_test test_nuwa_ufs_async_host tests/test_nuwa_ufs_async_host.c -Ipackage/nuwa-ufs -pthread
run_c_test test_nuwa_perf_thermal_policy_host tests/test_nuwa_perf_thermal_policy_host.c
run_c_test test_nuwa_sched_policy_host tests/test_nuwa_sched_policy_host.c
run_c_test test_nuwa_baseband_phase1_host tests/test_nuwa_baseband_phase1_host.c \
  package/baseband/NuwaBasebandGate.c package/baseband/NuwaModemQrtr.c \
  package/baseband/NuwaModemRmtfs.c package/baseband/NuwaModemTftp.c -Ipackage/baseband
run_c_test test_nuwa_boot_timing_host tests/test_nuwa_boot_timing_host.c
run_c_test test_nuwa_thermal_probe_host tests/test_nuwa_thermal_probe_host.c
run_c_test test_nuwa_ufs_telemetry_host tests/test_nuwa_ufs_telemetry_host.c -Ipackage/nuwa-ufs
run_c_test test_nuwa_tlbirange_param_host tests/test_nuwa_tlbirange_param_host.c
run_c_test test_nuwa_pid1_trace_host tests/test_nuwa_pid1_trace_host.c
run_c_test test_nuwa_net_log_sysctl_host tests/test_nuwa_net_log_sysctl_host.c
run_c_test test_nuwa_panel_ltpo_host package/tests/test_nuwa_panel_ltpo_host.c
run_c_test test_nuwa_ufs_window_host package/tests/test_nuwa_ufs_window_host.c -Ipackage/nuwa-ufs
run_c_test test_nuwa_sensors_wave1_host tests/test_nuwa_sensors_wave1_host.c \
  package/sensors/SensorsSsc.c package/sensors/SensorsPb.c package/sensors/NuwaSensorsHid.c \
  -Ipackage/sensors -std=c11
run_c_test test_nuwa_camera_wave2_host tests/test_nuwa_camera_wave2_host.c \
  package/nuwa-usb-debug/NuwaAutotestCore.c -Ipackage/nuwa-usb-debug -std=c11
run_c_test test_nuwa_baseband_phase2_host tests/test_nuwa_baseband_phase2_host.c \
  package/baseband/NuwaModemTftp.c -Ipackage/baseband -std=c11
run_c_test test_nuwa_passcode_escape_host tests/test_nuwa_passcode_escape_host.c -Ipackage -std=c11
run_c_test test_nuwa_passcode_acm_host tests/test_nuwa_passcode_acm_host.c -Ipackage -std=c11
run_c_test test_nuwa_appleid_conf_host tests/test_nuwa_appleid_conf_host.c -Ipackage -Iuserland -std=c11
run_c_test test_nuwa_16k_pages_host tests/test_nuwa_16k_pages_host.c -std=c11
run_c_test test_nuwa_cshash_overlap_host tests/test_nuwa_cshash_overlap_host.c -std=c11
run_c_test test_nuwa_wave3_host tests/test_nuwa_wave3_host.c -std=c11
run_c_test test_nuwa_metal_cache_policy_host tests/test_nuwa_metal_cache_policy_host.c -std=c11
run_c_test test_nuwa_cpufreq_policy_host tests/test_nuwa_cpufreq_policy_host.c -std=c11
run_c_test test_nuwa_wifi_scan_gen_host tests/test_nuwa_wifi_scan_gen_host.c -std=c11
run_c_test test_nuwa_wifi_offload_host tests/test_nuwa_wifi_offload_host.c -std=c11
run_c_test test_nuwa_kmem_meta_host tests/test_nuwa_kmem_meta_host.c -std=c11
run_c_test test_nuwa_16k_va_gap_host tests/test_nuwa_16k_va_gap_host.c -std=c11
run_c_test test_nuwa_jetsam_policy_host tests/test_nuwa_jetsam_policy_host.c -std=c11
run_c_test test_nuwa_gpu_ifpc_align_host tests/test_nuwa_gpu_ifpc_align_host.c -std=c11
run_c_test test_nuwa_gpu_hurry_policy_host tests/test_nuwa_gpu_hurry_policy_host.c -std=c11
run_c_test test_nuwa_em_cycle_debounce_host tests/test_nuwa_em_cycle_debounce_host.c -std=c11
run_c_test test_nuwa_prime_park_host tests/test_nuwa_prime_park_host.c -std=c11
run_c_test test_nuwa_sleep_usb_poll_host tests/test_nuwa_sleep_usb_poll_host.c -std=c11
run_c_test test_nuwa_gnss_loc_host tests/test_nuwa_gnss_loc_host.c -std=c11
run_c_test test_nuwa_cam_imx989_host tests/test_nuwa_cam_imx989_host.c -std=c11
run_c_test test_nuwa_gpu_dark_policy_host tests/test_nuwa_gpu_dark_policy_host.c -std=c11
run_c_test test_nuwa_dwc3_recovery_host tests/test_nuwa_dwc3_recovery_host.c -Ipackage/nuwa-usb-debug -std=c11
run_c_test test_nuwa_dwc3_irq_host tests/test_nuwa_dwc3_irq_host.c -Ipackage/nuwa-usb-debug -std=c11

AKS_DIR=""
for cand in ../UniXNU/drivers/AppleKeyStoreState ../../UniXNU-upstream/drivers/AppleKeyStoreState; do
  if [ -d "${cand}" ]; then
    AKS_DIR="${cand}"
    break
  fi
done
if [ -n "${AKS_DIR}" ]; then
  run_cxx_test test_nuwa_aks_keybag_host -Ipackage -I"${AKS_DIR}" tests/test_nuwa_aks_keybag_host.cpp
else
  echo "=== test_nuwa_aks_keybag_host ==="
  echo "SKIP: AppleKeyStoreState headers not present"
  SKIP_COUNT=$((SKIP_COUNT + 1))
fi

GOP_DIR=""
for cand in ../UniXNU/drivers/GopFramebuffer ../../UniXNU-upstream/drivers/GopFramebuffer; do
  if [ -d "${cand}" ]; then
    GOP_DIR="${cand}"
    break
  fi
done
SM8550_PLAT="../UniXNU-sm8550-common/kits/Sm8550Platform"
if [ -d "${SM8550_PLAT}" ] && [ -n "${GOP_DIR}" ]; then
  run_cxx_test nuwa_dpu9_backend_host -DNUWA_DPU9_HOST_TEST -Dweak_import=weak \
    -I"${GOP_DIR}" -I"${SM8550_PLAT}" package/tests/nuwa_dpu9_backend_host.cpp
else
  echo "=== nuwa_dpu9_backend_host ==="
  echo "SKIP: Sm8550Platform or GopFramebuffer headers not present"
  SKIP_COUNT=$((SKIP_COUNT + 1))
fi

run_c_test test_nuwa_cpu_gpu_wait_host tests/test_nuwa_cpu_gpu_wait_host.c
run_c_test test_nuwa_wave9_batch_a_host tests/test_nuwa_wave9_batch_a_host.c
run_c_test test_nuwa_wave10_batch_b_host tests/test_nuwa_wave10_batch_b_host.c
run_c_test test_nuwa_wave11_batch_c_host tests/test_nuwa_wave11_batch_c_host.c
run_c_test test_nuwa_wave12_batch_a_host tests/test_nuwa_wave12_batch_a_host.c
run_c_test test_nuwa_wave12_batch_b_host tests/test_nuwa_wave12_batch_b_host.c
run_c_test test_nuwa_wave12_batch_c_host tests/test_nuwa_wave12_batch_c_host.c
echo "HOST_C_TESTS_OK pass=${PASS_COUNT} skip=${SKIP_COUNT} total=$((PASS_COUNT + SKIP_COUNT))"
