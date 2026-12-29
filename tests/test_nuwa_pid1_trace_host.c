/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../package/NuwaPid1TraceCore.h"

struct mock_kstack {
	uintptr_t base;
	size_t    size;
	uint8_t   bytes[1024];
};

static int mock_read_frame(void *ctx, uint64_t fp, uint64_t out_pair[2]) {
	const struct mock_kstack *st = (const struct mock_kstack *)ctx;
	if (fp < (uint64_t)st->base || fp + 16ULL > (uint64_t)st->base + (uint64_t)st->size) {
		return -1;
	}
	const size_t off = (size_t)(fp - (uint64_t)st->base);
	memcpy(out_pair, st->bytes + off, 16u);
	return 0;
}

static void write_frame(struct mock_kstack *st, size_t off, uint64_t next_fp, uint64_t lr) {
	assert(off + 16u <= sizeof(st->bytes));
	memcpy(st->bytes + off, &next_fp, 8u);
	memcpy(st->bytes + off + 8u, &lr, 8u);
}

static void test_unwinder_safety(void) {
	struct mock_kstack st;
	memset(&st, 0, sizeof(st));
	st.base = 0xFFFFFE0010000000ULL;
	st.size = sizeof(st.bytes);

	/* Valid 4-frame chain ending at exact top-of-stack boundary (size - 16). */
	write_frame(&st, 0x100u, st.base + 0x140u, 0xFFFFFFF007111110ULL);
	write_frame(&st, 0x140u, st.base + 0x200u, 0xFFFFFFF007222220ULL);
	write_frame(&st, 0x200u, st.base + (sizeof(st.bytes) - 16u), 0xFFFFFFF007333330ULL);
	write_frame(&st, sizeof(st.bytes) - 16u, 0ULL, 0xFFFFFFF007444440ULL);

	uint64_t frames[NUWA_PID1_KFRAMES];
	unsigned n = nuwa_pid1_unwind_fp_bounded(0xFFFFFFF007000004ULL,
	                                         st.base + 0x100u,
	                                         st.base, st.size,
	                                         mock_read_frame, &st,
	                                         frames, NUWA_PID1_KFRAMES);
	assert(n == 5u);
	assert(frames[0] == 0xFFFFFFF007000004ULL);
	assert(frames[1] == 0xFFFFFFF007111110ULL);
	assert(frames[2] == 0xFFFFFFF007222220ULL);
	assert(frames[3] == 0xFFFFFFF007333330ULL);
	assert(frames[4] == 0xFFFFFFF007444440ULL);
	assert(frames[5] == 0ULL);

	/* Misaligned FP must stop immediately after initial LR. */
	n = nuwa_pid1_unwind_fp_bounded(0xFFFFFFF007000004ULL,
	                                st.base + 0x108u,
	                                st.base, st.size,
	                                mock_read_frame, &st,
	                                frames, NUWA_PID1_KFRAMES);
	assert(n == 1u && frames[0] == 0xFFFFFFF007000004ULL && frames[1] == 0ULL);

	/* Out-of-bounds high (only 8 bytes remaining, 16-byte aligned? size-8 is not 16-byte aligned, test size + 0). */
	n = nuwa_pid1_unwind_fp_bounded(0xFFFFFFF007000004ULL,
	                                st.base + sizeof(st.bytes),
	                                st.base, st.size,
	                                mock_read_frame, &st,
	                                frames, NUWA_PID1_KFRAMES);
	assert(n == 1u);

	/* Self-loop / backward FP cycle must terminate after reading the frame once. */
	write_frame(&st, 0x300u, st.base + 0x300u, 0xFFFFFFF007555550ULL);
	n = nuwa_pid1_unwind_fp_bounded(0xFFFFFFF007000004ULL,
	                                st.base + 0x300u,
	                                st.base, st.size,
	                                mock_read_frame, &st,
	                                frames, NUWA_PID1_KFRAMES);
	assert(n == 2u && frames[1] == 0xFFFFFFF007555550ULL);

	write_frame(&st, 0x320u, st.base + 0x300u, 0xFFFFFFF007666660ULL);
	n = nuwa_pid1_unwind_fp_bounded(0xFFFFFFF007000004ULL,
	                                st.base + 0x320u,
	                                st.base, st.size,
	                                mock_read_frame, &st,
	                                frames, NUWA_PID1_KFRAMES);
	assert(n == 2u && frames[1] == 0xFFFFFFF007666660ULL);

	/* Degenerate stack bounds (zero base, <16 size, uintptr_t overflow). */
	assert(nuwa_pid1_unwind_fp_bounded(0x1234ULL, 0x1000ULL, 0u, 4096u,
	                                   mock_read_frame, &st, frames, NUWA_PID1_KFRAMES) == 1u);
	assert(nuwa_pid1_unwind_fp_bounded(0x1234ULL, 0x1000ULL, st.base, 8u,
	                                   mock_read_frame, &st, frames, NUWA_PID1_KFRAMES) == 1u);
	assert(nuwa_pid1_unwind_fp_bounded(0x1234ULL, 0x1000ULL, (uintptr_t)(UINT64_MAX - 16ULL), 64u,
	                                   mock_read_frame, &st, frames, NUWA_PID1_KFRAMES) == 1u);
}

static void test_lifecycle_and_format(void) {
	struct nuwa_pid1_trace_table t;
	memset(&t, 0, sizeof(t));
	const uint64_t frq = 19200000ULL;
	const uint64_t tb = 24000000ULL;

	struct nuwa_pid1_sample s;
	memset(&s, 0, sizeof(s));
	s.cntpct = frq * 20ULL;
	s.source = NUWA_PID1_SRC_WAIT;
	/* Must reject samples while IDLE (before exec:launchd). */
	assert(!nuwa_pid1_record(&t, &s));
	assert(!nuwa_pid1_irq_claim_slot_time(&t, frq * 20ULL, frq / 4ULL));

	struct nuwa_pid1_cs4k_point cs0 = {
		.ready_blobs = 6ULL,
		.parallel_blobs = 0ULL,
		.full_blocks = 120ULL,
		.bytes = 2ULL * 1024ULL * 1024ULL,
		.read_ticks = 240000ULL,
		.hash_ticks = 480000ULL,
		.wall_ticks = 720000ULL,
	};
	assert(nuwa_pid1_arm(&t, frq * 20ULL, frq * 5ULL, frq, tb, &cs0));
	assert(!nuwa_pid1_arm(&t, frq * 21ULL, frq * 5ULL, frq, tb, &cs0));
	assert(t.phase == NUWA_PID1_ACTIVE);

	/* IRQ rate-limiter: 250ms spacing = 4,800,000 ticks at 19.2 MHz. */
	assert(nuwa_pid1_irq_claim_slot_time(&t, frq * 20ULL + 1000ULL, frq / 4ULL));
	assert(!nuwa_pid1_irq_claim_slot_time(&t, frq * 20ULL + 1000000ULL, frq / 4ULL));
	assert(nuwa_pid1_irq_claim_slot_time(&t, frq * 20ULL + 1000ULL + (frq / 4ULL), frq / 4ULL));

	s.cntpct = frq * 21ULL;
	s.source = NUWA_PID1_SRC_WAIT;
	s.thread_count = 3u;
	s.running_count = 0u;
	s.waiting_count = 3u;
	s.th_state = 0x9u;
	s.block_hint = 0x0u;
	s.sched_pri = 47;
	s.wait_event = 0xFFFFFFF007AA1234ULL;
	s.syscall_x16 = 92; /* fcntl */
	s.user_pc = 0x19A102340ULL;
	s.cs_blobs = 24u;
	s.cs_blocks = 80000u;
	s.cs_bytes = 1250ULL * 1024ULL * 1024ULL;
	s.kframes[0] = 0xFFFFFFF007801000ULL;
	s.kframes[1] = 0xFFFFFFF007802000ULL;
	assert(nuwa_pid1_record(&t, &s));

	struct nuwa_pid1_sample s_irq = s;
	s_irq.cntpct = frq * 22ULL;
	s_irq.source = NUWA_PID1_SRC_IRQ_EL1;
	s_irq.running_count = 1u;
	assert(nuwa_pid1_record(&t, &s_irq));

	/* Stop at exec:SpringBoard (23.2s -> 3200ms window). */
	struct nuwa_pid1_cs4k_point cs1 = {
		.ready_blobs = 75ULL,
		.parallel_blobs = 69ULL,
		.full_blocks = 260728ULL,
		.bytes = 4074ULL * 1024ULL * 1024ULL,
		.read_ticks = cs0.read_ticks + tb * 2ULL,
		.hash_ticks = cs0.hash_ticks + tb * 16ULL,
		.wall_ticks = cs0.wall_ticks + tb * 3ULL + (tb / 10ULL), /* +3100ms */
	};
	assert(nuwa_pid1_stop(&t, frq * 23ULL + (frq / 5ULL), &cs1));
	assert(t.phase == NUWA_PID1_STOPPED);
	assert(!nuwa_pid1_stop(&t, frq * 24ULL, &cs1));

	/* Zero steady-state cost: must reject all samples & IRQ claims after STOPPED. */
	assert(!nuwa_pid1_record(&t, &s));
	assert(!nuwa_pid1_irq_claim_slot_time(&t, frq * 30ULL, frq / 4ULL));
	assert(t.count == 2u);

	char out[4096];
	int len = nuwa_pid1_format(&t, out, sizeof(out));
	assert(len > 0 && (size_t)len < sizeof(out));
	assert(strstr(out, "phase=2 samples=2 drop=0 start=20000ms stop=23200ms win=3200ms") != NULL);
	assert(strstr(out, "PID1_CS4K blobs=+69(par=+69) blocks=+260608 MiB=+4072 wall=3100ms cpu_read=2000ms cpu_hash=16000ms") != NULL);
	assert(strstr(out, "WAIT th=3(r0/w3)") != NULL);
	assert(strstr(out, "IRQK") != NULL);

	/* Small-buffer truncation safety. */
	char tiny[24];
	int tlen = nuwa_pid1_format(&t, tiny, sizeof(tiny));
	assert(tlen == (int)(sizeof(tiny) - 1u) && tiny[sizeof(tiny) - 1u] == '\0');
}

static void test_ring_overflow(void) {
	struct nuwa_pid1_trace_table t;
	memset(&t, 0, sizeof(t));
	assert(nuwa_pid1_arm(&t, 1000ULL, 0ULL, 19200000ULL, 24000000ULL, NULL));
	struct nuwa_pid1_sample s;
	memset(&s, 0, sizeof(s));
	s.source = NUWA_PID1_SRC_IRQ_EL0;
	for (unsigned i = 0u; i < NUWA_PID1_MAX_SAMPLES + 12u; ++i) {
		s.cntpct = 1000ULL + (uint64_t)i;
		bool ok = nuwa_pid1_record(&t, &s);
		if (i < NUWA_PID1_MAX_SAMPLES) {
			assert(ok);
		} else {
			assert(!ok);
		}
	}
	assert(t.count == NUWA_PID1_MAX_SAMPLES);
	assert(t.dropped == 12u);
}

int main(void) {
	test_unwinder_safety();
	test_lifecycle_and_format();
	test_ring_overflow();
	printf("PASS test_nuwa_pid1_trace_host\n");
	return 0;
}
