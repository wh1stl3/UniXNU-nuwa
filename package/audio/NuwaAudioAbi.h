/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Shared ABI between kernel IOService NuwaAudio (NuwaAudioService.cpp / NuwaAdsp.cpp)
 * and userspace iOS AudioServerPlugIn (NuwaAudio.driver / NuwaAudioDriver.c).
 *
 * Memory type 0: NuwaAudioControl + NuwaAudioDiag (4 KiB page)
 * Memory type 1: Stereo 16-bit LE playback ring (65536 frames = 256 KiB)
 * Memory type 2: Mono 16-bit LE capture ring (65536 frames = 128 KiB)
 */
#ifndef NUWA_AUDIO_ABI_H
#define NUWA_AUDIO_ABI_H

#include <stdint.h>

#define NUWA_AUDIO_CLASS         "NuwaAudio"
#define NUWA_AUDIO_MAGIC         0x4E554155u  /* 'NUAU' */
#define NUWA_AUDIO_VERSION       1u
#define NUWA_AUDIO_RATE          48000u
#define NUWA_AUDIO_OUT_CHANNELS  2u
#define NUWA_AUDIO_IN_CHANNELS   1u
#define NUWA_AUDIO_PERIOD_FRAMES 480u         /* 10 ms at 48 kHz */
#define NUWA_AUDIO_RING_FRAMES   65536u       /* 1.365 s */

enum {
	NuwaAudioMemoryControl = 0,
	NuwaAudioMemoryOutput  = 1,
	NuwaAudioMemoryInput   = 2,
};

enum {
	NuwaAudioStartOutput  = 0,
	NuwaAudioStopOutput   = 1,
	NuwaAudioStartInput   = 2,
	NuwaAudioStopInput    = 3,
	NuwaAudioSetHostClock = 4,
	NuwaAudioSetHaptic    = 5,
	NuwaAudioSetTorch     = 6,
};

enum {
	NuwaAudioOutputRunning = 1u << 0,
	NuwaAudioInputRunning  = 1u << 1,
	NuwaAudioOutputReady   = 1u << 2,
	NuwaAudioInputReady    = 1u << 3,
};

typedef struct {
	uint32_t magic;
	uint32_t version;
	uint32_t rate;
	uint32_t out_channels;
	uint32_t in_channels;
	uint32_t period_frames;
	uint32_t ring_frames;
	uint32_t lead_frames;
	volatile uint32_t state;
	uint32_t reserved0;
	uint64_t ticks_per_frame_q32;     /* host ticks per frame, 32.32 fixed point */
	volatile uint64_t out_anchor_host;
	volatile uint64_t in_anchor_host;
	volatile uint64_t out_frames;
	volatile uint64_t in_frames;
	volatile uint32_t out_late;
	volatile uint32_t in_late;
	volatile uint32_t out_seq;
	volatile uint32_t in_seq;
	volatile uint64_t out_written;
	volatile uint64_t in_written;
	volatile uint64_t out_written_host;
	volatile uint32_t out_holes;
	uint32_t reserved1;
} NuwaAudioControl;

#define NUWA_AUDIO_DIAG_OFFSET 2048u
#define NUWA_AUDIO_DIAG_SLOTS  16u

typedef struct {
	volatile uint32_t count;
	volatile uint32_t loads;
	volatile uint32_t selector[NUWA_AUDIO_DIAG_SLOTS];
	volatile uint32_t where[NUWA_AUDIO_DIAG_SLOTS];
	volatile uint32_t volume_milli;
	volatile uint32_t volume_sets;
	volatile uint32_t muted;
	volatile uint32_t mix_peak;
	volatile uint32_t writes;
	volatile uint32_t frames_total;
	volatile uint32_t start_io_calls;
	volatile uint32_t stop_io_calls;
	volatile uint32_t host_clock;
	volatile int32_t  host_clock_result;
	volatile uint32_t va_path_len;
	char              va_path[192];
	volatile uint32_t in_reads;
	volatile uint32_t in_misses;
	volatile uint32_t act_writes;
	volatile uint32_t act_signals;
} NuwaAudioDiag;

#endif /* NUWA_AUDIO_ABI_H */
