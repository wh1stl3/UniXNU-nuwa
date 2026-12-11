#!/usr/bin/env bash
set -u

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
DEVICE_DIR=$(cd "$SCRIPT_DIR/../.." && pwd)

if [ "$#" -eq 0 ]; then
    output="$DEVICE_DIR/out/latest"
    cmd=(python3 -B "$SCRIPT_DIR/build.py")
elif [ "$#" -eq 1 ]; then
    output="$1"
    cmd=(python3 -B "$SCRIPT_DIR/build.py")
else
    output="$1"
    shift
    cmd=("$@")
fi

mkdir -p -- "$output" || exit 1
cd -- "$output" || exit 1
printf '%s\n' "$$" > launcher.pid || exit 1

set +e
"${cmd[@]}" > build.log 2>&1
rc=$?
printf '%s\n' "$rc" > exit-code || exit 1
exit "$rc"
