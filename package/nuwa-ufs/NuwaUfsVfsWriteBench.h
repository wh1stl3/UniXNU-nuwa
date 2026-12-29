/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Safe non-destructive kernel VFS temporary-file write benchmark (#33 Item 5).
 * Operates strictly on temporary files in /private/var/tmp/nuwa_ufs_wb_00..15.tmp
 * (validated by nuwa_ufs_wbench_path_ok), never touching raw block devices or partitions.
 * Measures before (sync write fallback) vs after (true async write pipeline) sequential
 * 128 KiB throughput + VNOP_FSYNC and 16-thread concurrent 4 KiB write IOPS across 16
 * pre-allocated files (avoiding single-vnode APFS exclusive lock serialization),
 * verifies every written 4 KiB page via IO_NOCACHE readback, and truncates all scratch
 * files back to 0 bytes on exit. */
#ifndef NUWA_UFS_VFS_WRITE_BENCH_H
#define NUWA_UFS_VFS_WRITE_BENCH_H

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <sys/fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/vnode.h>
#include <sys/vnode_if.h>

#include "NuwaUfsBenchCore.h"

extern "C" {
extern vnode_t rootvnode;
void native_ufs_set_async_write_enable(int en) __attribute__((weak_import));
void native_ufs_async_write_stats(uint64_t *sub, uint64_t *comp) __attribute__((weak_import));
}

namespace nuwa_ufs_wbench {

static constexpr uint32_t kFiles       = 16u;
static constexpr uint32_t kPagesPerF   = 128u; /* 128 * 4 KiB = 512 KiB per file (8 MiB total for QD16) */
static constexpr uint32_t kSeqChunks   = 128u; /* 128 * 128 KiB = 16 MiB sequential test */
static constexpr uint32_t kSeqBytes    = 131072u;

struct WorkerShared {
	vnode_t  vps[kFiles];
	uint8_t *bufs[kFiles];
	uint32_t gen;
	volatile uint32_t readyCount;
	volatile uint32_t startGo;
	volatile uint32_t doneCount;
	volatile uint32_t errCount;
};

struct WorkerArg {
	WorkerShared *sh;
	uint32_t tid;
};

static inline uint64_t nowUs() {
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000ULL;
}

static void qd16WorkerMain(void *arg, wait_result_t) {
	WorkerArg *wa = static_cast<WorkerArg *>(arg);
	WorkerShared *sh = wa->sh;
	const uint32_t tid = wa->tid;
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = sh->vps[tid];
	uint8_t *page = sh->bufs[tid];

	__atomic_fetch_add(&sh->readyCount, 1u, __ATOMIC_ACQ_REL);
	while (__atomic_load_n(&sh->startGo, __ATOMIC_ACQUIRE) == 0u) {
		IODelay(2);
	}

	uint32_t localErr = 0u;
	uint32_t rng = 0x71b30001u ^ (tid * 0x9e3779b9u) ^ sh->gen;
	const uint32_t startOff = nuwa_ufs_bench_xorshift32(&rng) & (kPagesPerF - 1u);
	for (uint32_t i = 0u; i < kPagesPerF; ++i) {
		/* Bijective odd-stride permutation over [0..127] so every page is overwritten in-place. */
		const uint32_t pIdx = (startOff + i * 73u) & (kPagesPerF - 1u);
		nuwa_ufs_wbench_fill_page(page, tid, pIdx, sh->gen);
		int resid = 0;
		const int err = vn_rdwr(UIO_WRITE, vp, reinterpret_cast<caddr_t>(page), 4096,
		                        static_cast<off_t>(pIdx) * 4096LL, UIO_SYSSPACE,
		                        IO_NOAUTH | IO_NOCACHE, vfs_context_ucred(ctx),
		                        &resid, vfs_context_proc(ctx));
		if (err != 0 || resid != 0) ++localErr;
	}
	if (VNOP_FSYNC(vp, MNT_WAIT, ctx) != 0) ++localErr;
	if (localErr) __atomic_fetch_add(&sh->errCount, localErr, __ATOMIC_RELAXED);
	__atomic_fetch_add(&sh->doneCount, 1u, __ATOMIC_ACQ_REL);
	thread_terminate(current_thread());
}

static inline void truncateZero(vnode_t vp, vfs_context_t ctx) {
	if (!vp || !ctx) return;
	struct vnode_attr va;
	VATTR_INIT(&va);
	VATTR_SET(&va, va_data_size, 0);
	(void)vnode_setattr(vp, &va, ctx);
	(void)VNOP_FSYNC(vp, MNT_WAIT, ctx);
}

static inline int run(struct nuwa_ufs_wbench_result *out) {
	if (!out) return -22;
	memset(out, 0, sizeof(*out));
	if (!rootvnode) {
		out->status = -19;
		return -19;
	}
	vfs_context_t ctx = vfs_context_kernel();
	if (!ctx) {
		out->status = -22;
		return -22;
	}

	const char *seqPath = "/private/var/tmp/nuwa_ufs_wbench.bin";
	if (!nuwa_ufs_wbench_path_ok(seqPath)) {
		out->status = -1;
		return -1;
	}

	IOBufferMemoryDescriptor *seqDesc = IOBufferMemoryDescriptor::inTaskWithOptions(
	    kernel_task, static_cast<IOOptionBits>(kIODirectionInOut), kSeqBytes, PAGE_SIZE);
	uint8_t *seqBuf = seqDesc ? static_cast<uint8_t *>(seqDesc->getBytesNoCopy()) : nullptr;
	if (!seqBuf) {
		if (seqDesc) seqDesc->release();
		out->status = -12;
		return -12;
	}

	IOBufferMemoryDescriptor *wDescs[kFiles] = {};
	WorkerShared sh = {};
	bool allocOk = true;
	for (uint32_t f = 0u; f < kFiles; ++f) {
		wDescs[f] = IOBufferMemoryDescriptor::inTaskWithOptions(
		    kernel_task, static_cast<IOOptionBits>(kIODirectionInOut), 4096u, PAGE_SIZE);
		sh.bufs[f] = wDescs[f] ? static_cast<uint8_t *>(wDescs[f]->getBytesNoCopy()) : nullptr;
		if (!sh.bufs[f]) allocOk = false;
	}
	if (!allocOk) {
		for (uint32_t f = 0u; f < kFiles; ++f) if (wDescs[f]) wDescs[f]->release();
		seqDesc->release();
		out->status = -12;
		return -12;
	}

	vnode_t seqVp = NULLVP;
	const int cmode = S_IRUSR | S_IWUSR;
	errno_t oerr = vnode_open(seqPath, FWRITE | FREAD | O_CREAT | O_TRUNC | O_NOFOLLOW,
	                          cmode, 0, &seqVp, ctx);
	if (oerr != 0 || !seqVp || !vnode_isreg(seqVp)) {
		if (seqVp) (void)vnode_close(seqVp, FWRITE | FREAD, ctx);
		for (uint32_t f = 0u; f < kFiles; ++f) wDescs[f]->release();
		seqDesc->release();
		out->status = -(oerr ? static_cast<int>(oerr) : 22);
		return out->status;
	}

	for (uint32_t f = 0u; f < kFiles; ++f) {
		char fpath[64];
		snprintf(fpath, sizeof(fpath), "/private/var/tmp/nuwa_ufs_wb_%02u.tmp", f);
		if (!nuwa_ufs_wbench_path_ok(fpath) ||
		    vnode_open(fpath, FWRITE | FREAD | O_CREAT | O_TRUNC | O_NOFOLLOW, cmode, 0, &sh.vps[f], ctx) != 0 ||
		    !sh.vps[f] || !vnode_isreg(sh.vps[f])) {
			allocOk = false;
			break;
		}
		/* Pre-allocate 512 KiB (4 x 128 KiB) so QD16 measures block I/O, not extent tree growth. */
		memset(seqBuf, 0, kSeqBytes);
		for (uint32_t c = 0u; c < (kPagesPerF * 4096u) / kSeqBytes; ++c) {
			int resid = 0;
			if (vn_rdwr(UIO_WRITE, sh.vps[f], reinterpret_cast<caddr_t>(seqBuf), kSeqBytes,
			            static_cast<off_t>(c) * kSeqBytes, UIO_SYSSPACE,
			            IO_NOAUTH | IO_NOCACHE, vfs_context_ucred(ctx),
			            &resid, vfs_context_proc(ctx)) != 0 || resid != 0) {
				allocOk = false;
				break;
			}
		}
		(void)VNOP_FSYNC(sh.vps[f], MNT_WAIT, ctx);
	}

	if (!allocOk) {
		for (uint32_t f = 0u; f < kFiles; ++f) {
			if (sh.vps[f]) {
				truncateZero(sh.vps[f], ctx);
				(void)vnode_close(sh.vps[f], FWRITE | FREAD, ctx);
			}
			wDescs[f]->release();
		}
		truncateZero(seqVp, ctx);
		(void)vnode_close(seqVp, FWRITE | FREAD, ctx);
		seqDesc->release();
		out->status = -5;
		return -5;
	}

	auto runSeq128k = [&](uint32_t gen) -> uint32_t {
		for (uint32_t p = 0u; p < kSeqBytes / 4096u; ++p) {
			nuwa_ufs_wbench_fill_page(seqBuf + p * 4096u, 99u, p, gen);
		}
		const uint64_t t0 = nowUs();
		for (uint32_t c = 0u; c < kSeqChunks; ++c) {
			int resid = 0;
			if (vn_rdwr(UIO_WRITE, seqVp, reinterpret_cast<caddr_t>(seqBuf), kSeqBytes,
			            static_cast<off_t>(c) * kSeqBytes, UIO_SYSSPACE,
			            IO_NOAUTH | IO_NOCACHE, vfs_context_ucred(ctx),
			            &resid, vfs_context_proc(ctx)) != 0 || resid != 0) {
				out->verify_errors++;
			}
		}
		(void)VNOP_FSYNC(seqVp, MNT_WAIT, ctx);
		return nuwa_ufs_bench_mb_s(static_cast<uint64_t>(kSeqChunks) * kSeqBytes, nowUs() - t0);
	};

	auto runQd16 = [&](uint32_t gen) -> uint32_t {
		sh.gen = gen;
		__atomic_store_n(&sh.readyCount, 0u, __ATOMIC_RELEASE);
		__atomic_store_n(&sh.startGo, 0u, __ATOMIC_RELEASE);
		__atomic_store_n(&sh.doneCount, 0u, __ATOMIC_RELEASE);
		__atomic_store_n(&sh.errCount, 0u, __ATOMIC_RELEASE);
		WorkerArg args[kFiles];
		uint32_t spawned = 0u;
		for (uint32_t f = 0u; f < kFiles; ++f) {
			args[f] = { &sh, f };
			thread_t th = nullptr;
			if (kernel_thread_start(qd16WorkerMain, &args[f], &th) == KERN_SUCCESS && th) {
				thread_deallocate(th);
				++spawned;
			}
		}
		while (__atomic_load_n(&sh.readyCount, __ATOMIC_ACQUIRE) < spawned) {
			IOSleep(1);
		}
		const uint64_t t0 = nowUs();
		__atomic_store_n(&sh.startGo, 1u, __ATOMIC_RELEASE);
		while (__atomic_load_n(&sh.doneCount, __ATOMIC_ACQUIRE) < spawned) {
			IOSleep(1);
		}
		const uint64_t dt = nowUs() - t0;
		out->verify_errors += __atomic_load_n(&sh.errCount, __ATOMIC_ACQUIRE);
		return nuwa_ufs_bench_iops(static_cast<uint64_t>(spawned) * kPagesPerF, dt);
	};

	/* 1. Sync write baseline (async_write temporarily disabled) */
	if (&native_ufs_set_async_write_enable != nullptr) native_ufs_set_async_write_enable(0);
	out->sync_seq128k_mbs = runSeq128k(1u);
	out->sync_w4k_qd16_iops = runQd16(2u);

	/* 2. True Async Write pipeline enabled */
	if (&native_ufs_set_async_write_enable != nullptr) native_ufs_set_async_write_enable(1);
	uint64_t wSub0 = 0, wComp0 = 0, wSub1 = 0, wComp1 = 0;
	if (&native_ufs_async_write_stats != nullptr) native_ufs_async_write_stats(&wSub0, &wComp0);

	out->async_seq128k_mbs = runSeq128k(3u);

	/* Single-thread 4K QD1 write in-place on file 0 (256 ops = 2 passes over 128 pages) */
	{
		const uint64_t t0 = nowUs();
		for (uint32_t i = 0u; i < 256u; ++i) {
			const uint32_t pIdx = i & (kPagesPerF - 1u);
			nuwa_ufs_wbench_fill_page(sh.bufs[0], 0u, pIdx, 4u);
			int resid = 0;
			if (vn_rdwr(UIO_WRITE, sh.vps[0], reinterpret_cast<caddr_t>(sh.bufs[0]), 4096,
			            static_cast<off_t>(pIdx) * 4096LL, UIO_SYSSPACE,
			            IO_NOAUTH | IO_NOCACHE, vfs_context_ucred(ctx),
			            &resid, vfs_context_proc(ctx)) != 0 || resid != 0) {
				out->verify_errors++;
			}
		}
		(void)VNOP_FSYNC(sh.vps[0], MNT_WAIT, ctx);
		out->async_w4k_qd1_iops = nuwa_ufs_bench_iops(256ULL, nowUs() - t0);
	}

	/* 16-thread concurrent 4K QD16 async write (2048 ops + fsync) */
	out->async_w4k_qd16_iops = runQd16(5u);

	if (&native_ufs_async_write_stats != nullptr) native_ufs_async_write_stats(&wSub1, &wComp1);
	out->aq_w_delta = (wComp1 >= wComp0) ? (wComp1 - wComp0) : 0ULL;

	/* 3. End-to-end IO_NOCACHE readback integrity verification across all 16 files */
	for (uint32_t f = 0u; f < kFiles; ++f) {
		for (uint32_t p = 0u; p < kPagesPerF; ++p) {
			memset(sh.bufs[f], 0, 4096u);
			int resid = 0;
			const int rerr = vn_rdwr(UIO_READ, sh.vps[f], reinterpret_cast<caddr_t>(sh.bufs[f]), 4096,
			                         static_cast<off_t>(p) * 4096LL, UIO_SYSSPACE,
			                         IO_NOAUTH | IO_NOCACHE, vfs_context_ucred(ctx),
			                         &resid, vfs_context_proc(ctx));
			if (rerr != 0 || resid != 0 || !nuwa_ufs_wbench_verify_page(sh.bufs[f], f, p, 5u)) {
				out->verify_errors++;
			}
		}
	}

	/* 4. Non-destructive cleanup: truncate all scratch files to 0 bytes & close */
	for (uint32_t f = 0u; f < kFiles; ++f) {
		truncateZero(sh.vps[f], ctx);
		(void)vnode_close(sh.vps[f], FWRITE | FREAD, ctx);
		wDescs[f]->release();
	}
	truncateZero(seqVp, ctx);
	(void)vnode_close(seqVp, FWRITE | FREAD, ctx);
	seqDesc->release();

	out->status = (out->verify_errors == 0u) ? 0 : -5;
	return out->status;
}

} /* namespace nuwa_ufs_wbench */

#endif /* NUWA_UFS_VFS_WRITE_BENCH_H */
