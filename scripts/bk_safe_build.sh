#!/usr/bin/env bash
# One-click safe build & anti-omission verification wrapper for nuwa-ios18.
# - Checks ext4 bind mounts for .bk-cache / .bk-work (and ../offline-sources if present)
# - Mirrors caller's proxy env without hardcoding any proxy URL in Git
# - Runs bk check inputs, porting-record check, unified host C/C++ ASan+UBSan tests, Python unittest
# - Optionally builds --to <target> (default: vendor_boot) and prints output size + SHA-256
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BOARD_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
cd "${BOARD_ROOT}"

PROFILE="${NUWA_BK_PROFILE:-profiles/nuwa-ios18/profile.json}"
TARGET="vendor_boot"
CHECK_ONLY=0
WHY_REBUILD=0
SKIP_HOST_TESTS=0

while [ $# -gt 0 ]; do
  case "$1" in
    --profile) PROFILE="$2"; shift 2 ;;
    --to) TARGET="$2"; shift 2 ;;
    --check-only) CHECK_ONLY=1; shift ;;
    --why-rebuild) WHY_REBUILD=1; shift ;;
    --skip-host-tests) SKIP_HOST_TESTS=1; shift ;;
    -h|--help)
      echo "Usage: $0 [--profile path] [--to node] [--check-only] [--why-rebuild] [--skip-host-tests]"
      exit 0
      ;;
    *)
      echo "ERROR: unknown argument: $1" >&2
      exit 2
      ;;
  esac
done

# 1. Verify ext4 bind mounts so buildkit caches never land on slow NTFS/drvfs.
check_ext4() {
  local p="$1"
  if [ ! -e "${p}" ]; then
    return 0
  fi
  local fstype
  fstype="$(stat -f -c '%T' "${p}" 2>/dev/null || echo unknown)"
  if [ "${fstype}" != "ext2/ext3" ] && [ "${fstype}" != "ext4" ]; then
    echo "ERROR: ${p} is on '${fstype}', expected ext4 bind mount (set NUWA_ALLOW_NON_EXT4=1 to override)." >&2
    if [ "${NUWA_ALLOW_NON_EXT4:-0}" != "1" ]; then
      exit 1
    fi
  else
    echo "OK mount: ${p} (${fstype})"
  fi
}

check_ext4 ".bk-cache"
check_ext4 ".bk-work"
check_ext4 "../offline-sources"

# 2. Pass through caller's proxy env consistently (never hardcode URLs here).
if [ -n "${HTTP_PROXY:-}" ] && [ -z "${http_proxy:-}" ]; then export http_proxy="${HTTP_PROXY}"; fi
if [ -n "${http_proxy:-}" ] && [ -z "${HTTP_PROXY:-}" ]; then export HTTP_PROXY="${http_proxy}"; fi
if [ -n "${HTTPS_PROXY:-}" ] && [ -z "${https_proxy:-}" ]; then export https_proxy="${HTTPS_PROXY}"; fi
if [ -n "${https_proxy:-}" ] && [ -z "${HTTPS_PROXY:-}" ]; then export HTTPS_PROXY="${https_proxy}"; fi

# 3. Locate buildkit module.
if [ -n "${BUILDKIT_DIR:-}" ] && [ -d "${BUILDKIT_DIR}/bk" ]; then
  export PYTHONPATH="${BUILDKIT_DIR}${PYTHONPATH:+:${PYTHONPATH}}"
elif ! python3 -c "import bk" >/dev/null 2>&1; then
  for cand in ../../buildkit ../buildkit; do
    if [ -d "${cand}/bk" ]; then
      export PYTHONPATH="$(cd "${cand}" && pwd)${PYTHONPATH:+:${PYTHONPATH}}"
      break
    fi
  done
fi

# 4. Run anti-omission checks.
echo "=== [1/4] bk check inputs ==="
python3 -m bk check inputs --profile "${PROFILE}" --deny-history

echo "=== [2/4] porting-record check ==="
PORTING_CHECK=""
for cand in ../../UniXNU-upstream/scripts/porting-record.py ../UniXNU/scripts/porting-record.py; do
  if [ -f "${cand}" ]; then
    PORTING_CHECK="${cand}"
    break
  fi
done
if [ -n "${PORTING_CHECK}" ]; then
  python3 "${PORTING_CHECK}" check --device .
else
  echo "ERROR: porting-record.py not found" >&2
  exit 1
fi

if [ "${SKIP_HOST_TESTS}" != "1" ]; then
  echo "=== [3/4] host C/C++ ASan+UBSan+-Werror tests ==="
  bash scripts/run_host_c_tests.sh
else
  echo "=== [3/4] host C/C++ tests (skipped by flag) ==="
fi

echo "=== [4/4] Python unit tests ==="
python3 -m unittest discover -s scripts/tests -p 'test_*.py'

if [ "${CHECK_ONLY}" = "1" ]; then
  echo "SAFE_BUILD_CHECK_ONLY_OK"
  exit 0
fi

# 5. Build target and report artifact SHA-256.
BK_ARGS=(build --profile "${PROFILE}" --to "${TARGET}")
if [ "${WHY_REBUILD}" = "1" ]; then
  BK_ARGS+=(--why-rebuild)
fi
echo "=== bk build --to ${TARGET} ==="
python3 -m bk "${BK_ARGS[@]}"

OUT_IMG=""
if [ -f ".bk-work/${TARGET}/${TARGET}.img" ]; then
  OUT_IMG=".bk-work/${TARGET}/${TARGET}.img"
else
  OUT_IMG="$(find .bk-work -maxdepth 3 -name "${TARGET}.img" -printf '%T@ %p\n' 2>/dev/null | sort -n | tail -n 1 | cut -d' ' -f2- || true)"
fi
if [ -n "${OUT_IMG}" ] && [ -f "${OUT_IMG}" ]; then
  BYTES="$(stat -c '%s' "${OUT_IMG}")"
  HASH="$(sha256sum "${OUT_IMG}" | awk '{print $1}')"
  echo "ARTIFACT path=${OUT_IMG} bytes=${BYTES} sha256=${HASH}"
fi
echo "SAFE_BUILD_OK"
