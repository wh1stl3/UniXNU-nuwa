/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ShengGmuVotes.h"
#include "NuwaGmuVotesSource.h"

AdrenoHfiStartupStatus
ShengGmuBuildStartup(const ShengGmuVoteInputs *in, AdrenoHfiStartupConfig *out)
{
	if (!in || !out) {
		return AdrenoHfiStartupInvalid;
	}
	if (in->chip_id != NUWA_GMU_VOTES_CHIP_ID) {
		return AdrenoHfiStartupInvalid;
	}
	if (in->gmxc_present > 1u || in->enable_acd != 0u || in->enable_ifpc > 1u) {
		return AdrenoHfiStartupInvalid;
	}

	AdrenoHfiStartupConfig cfg;
	memset(&cfg, 0, sizeof(cfg));

	uint32_t gpu_votes[NUWA_GMU_GPU_OPP_COUNT];
	uint32_t gmu_votes[NUWA_GMU_CX_OPP_COUNT];
	const ShengGmuAux gpu_sec = in->gmxc_present ? in->gmxc : in->mx;

	AdrenoHfiStartupStatus st = AdrenoHfiArcVotes(
		nuwa_gpu_opp_levels, NUWA_GMU_GPU_OPP_COUNT,
		in->gfx.data, in->gfx.bytes,
		gpu_sec.data, gpu_sec.bytes,
		gpu_votes, NUWA_GMU_GPU_OPP_COUNT);
	if (st != AdrenoHfiStartupSuccess) {
		return st;
	}

	st = AdrenoHfiArcVotes(
		nuwa_gmu_opp_levels, NUWA_GMU_CX_OPP_COUNT,
		in->cx.data, in->cx.bytes,
		in->mx.data, in->mx.bytes,
		gmu_votes, NUWA_GMU_CX_OPP_COUNT);
	if (st != AdrenoHfiStartupSuccess) {
		return st;
	}

	cfg.gpu_count = NUWA_GMU_GPU_OPP_COUNT;
	for (unsigned i = 0; i < NUWA_GMU_GPU_OPP_COUNT; ++i) {
		cfg.gpu[i].hz = nuwa_gpu_opp_hz[i];
		cfg.gpu[i].vote = gpu_votes[i];
	}

	cfg.gmu_count = NUWA_GMU_CX_OPP_COUNT;
	for (unsigned i = 0; i < NUWA_GMU_CX_OPP_COUNT; ++i) {
		cfg.gmu[i].hz = nuwa_gmu_opp_hz[i];
		cfg.gmu[i].vote = gmu_votes[i];
	}

	cfg.enable_ifpc = in->enable_ifpc;

	AdrenoHfiBcm bcms[NUWA_GMU_BCM_COUNT];
	memset(bcms, 0, sizeof(bcms));

	bcms[0].address = in->sh0.address;
	bcms[0].buswidth = NUWA_GMU_BCM_SH0_BUSWIDTH;
	bcms[0].fixed = NUWA_GMU_BCM_SH0_FIXED;
	bcms[0].perfmode = NUWA_GMU_BCM_SH0_PERFMODE;
	bcms[0].perfmode_kbps = NUWA_GMU_BCM_SH0_PERFMODE_KBPS;
	st = AdrenoHfiBcmAux(&bcms[0], in->sh0.aux.data, in->sh0.aux.bytes);
	if (st != AdrenoHfiStartupSuccess) {
		return st;
	}

	bcms[1].address = in->mc0.address;
	bcms[1].buswidth = NUWA_GMU_BCM_MC0_BUSWIDTH;
	bcms[1].fixed = NUWA_GMU_BCM_MC0_FIXED;
	bcms[1].perfmode = NUWA_GMU_BCM_MC0_PERFMODE;
	bcms[1].perfmode_kbps = NUWA_GMU_BCM_MC0_PERFMODE_KBPS;
	st = AdrenoHfiBcmAux(&bcms[1], in->mc0.aux.data, in->mc0.aux.bytes);
	if (st != AdrenoHfiStartupSuccess) {
		return st;
	}

	bcms[2].address = in->acv.address;
	bcms[2].buswidth = NUWA_GMU_BCM_ACV_BUSWIDTH;
	bcms[2].fixed = NUWA_GMU_BCM_ACV_FIXED;
	bcms[2].perfmode = NUWA_GMU_BCM_ACV_PERFMODE;
	bcms[2].perfmode_kbps = NUWA_GMU_BCM_ACV_PERFMODE_KBPS;
	st = AdrenoHfiBcmAux(&bcms[2], in->acv.aux.data, in->acv.aux.bytes);
	if (st != AdrenoHfiStartupSuccess) {
		return st;
	}

	st = AdrenoHfiBuildBandwidth(
		nuwa_gpu_bw_kbps, NUWA_GMU_BW_COUNT,
		bcms, NUWA_GMU_BCM_COUNT,
		in->cn0_address, &cfg);
	if (st != AdrenoHfiStartupSuccess) {
		return st;
	}

	st = AdrenoHfiStartupValidate(&cfg);
	if (st != AdrenoHfiStartupSuccess) {
		return st;
	}

	*out = cfg;
	return AdrenoHfiStartupSuccess;
}

unsigned
ShengGmuPerfVote(unsigned perf, unsigned *bandwidth)
{
	if (perf < 1u) {
		perf = 1u;
	} else if (perf >= NUWA_GMU_GPU_OPP_COUNT) {
		perf = NUWA_GMU_GPU_OPP_COUNT - 1u;
	}
	if (bandwidth) {
		*bandwidth = nuwa_gpu_opp_bw_index[perf];
	}
	return perf;
}
