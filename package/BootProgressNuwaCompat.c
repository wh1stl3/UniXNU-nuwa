// SPDX-License-Identifier: MIT
// nuwa iOS 27: symbols referenced by BootProgress.c that this kernel has no
// producer for. NativeVirtioBlock is not built (source-storage UFS only), and
// there is no touch probe; the four counters are read directly by the renderer,
// so they are real zero variables, and the weak touch rows import becomes a
// zero array (native_touch_stage_req stays unresolved/zero, so it is not drawn).
#include <stdint.h>

volatile uint32_t native_virtio_ready;
volatile uint32_t native_virtio_read_requests;
volatile uint32_t native_virtio_read_failures;
volatile uint64_t native_virtio_verified_blocks;
char native_touch_rows[4][120];
