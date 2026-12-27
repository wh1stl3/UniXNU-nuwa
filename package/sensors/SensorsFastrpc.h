/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Unified SM8550 FastRPC remote_arg / invoke_buf / phy_page wire packer
 * for ADSP sensors_pd (zero overlap between metadata and inline payloads).
 *
 * Standard layout inside metadata buffer (size meta_cap >= 24*N + 16*total_pages):
 *   [0 .. 16*N - 1]                         : rpra[N]       ({uint64_t pv, uint64_t len})
 *   [16*N .. 24*N - 1]                      : invoke_buf[N] ({uint32_t num_pages, uint32_t pgidx})
 *   [24*N .. 24*N + 16*total_pages - 1]     : phy_page[P]   ({uint64_t addr, uint64_t size})
 */
#ifndef NUWA_SENSORS_FASTRPC_H
#define NUWA_SENSORS_FASTRPC_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Non-overlapping DMA offsets within the 256 KiB sensor FastRPC window:
 *   Region A (0x00000..0x1ffff): INIT_ATTACH_SNS and LISTENER_NEXT2 (128 KiB)
 *   Region B (0x20000..0x20fff): OPEN(adsp_default_listener) (4 KiB)
 */
#define SFRPC_META_CAP         1024u

#define SFRPC_A_META_OFF       0x0000u
#define SFRPC_A_IN0_OFF        0x0400u
#define SFRPC_A_OUT0_OFF       0x0500u
#define SFRPC_A_REQ_OFF        0x2000u
#define SFRPC_A_REQ_CAP        0x10000u /* 64 KiB (fits largest nuwa ODM json 29 KiB) */
#define SFRPC_A_PBUF_OFF       0x12000u
#define SFRPC_A_PBUF_CAP       0x10000u /* 64 KiB */
#define SFRPC_A_WINDOW_SIZE    0x30000u /* 192 KiB */

#define SFRPC_B_META_OFF       0x30000u
#define SFRPC_B_IN0_OFF        0x30400u
#define SFRPC_B_URI_OFF        0x30480u
#define SFRPC_B_OUT0_OFF       0x30500u
#define SFRPC_B_OUT1_OFF       0x30600u
#define SFRPC_B_OUT1_CAP       0x0100u  /* 256 B */
#define SFRPC_B_WINDOW_SIZE    0x1000u  /* 4 KiB */
#define SFRPC_TOTAL_WINDOW_SIZE 0x40000u /* 256 KiB */

typedef struct {
    uint64_t dsp_addr;
    uint64_t len;
    uint64_t page_addr;
    uint64_t page_size;
} SfrpcBuf;

typedef struct __attribute__((packed)) {
    uint64_t pv;
    uint64_t len;
} SfrpcRemoteArg;

typedef struct __attribute__((packed)) {
    uint32_t num_pages;
    uint32_t pgidx;
} SfrpcInvokeBuf;

typedef struct __attribute__((packed)) {
    uint64_t addr;
    uint64_t size;
} SfrpcPhyPage;

static inline void sfrpc_zero_wc(uint8_t *dst, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        dst[i] = 0u;
    }
}

static inline void sfrpc_copy_wc(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

/* Packs rpra[nbufs], invoke_buf[nbufs], and phy_page[total_pages] into meta[0..meta_cap).
 * Returns 0 on success, -1 on bounds overflow or invalid non-empty buffer descriptor.
 */
static inline int sfrpc_pack_meta(uint8_t *meta, size_t meta_cap,
                                  const SfrpcBuf *bufs, uint32_t nbufs,
                                  uint32_t *out_total_pages) {
    if (!meta || (nbufs > 0u && !bufs)) {
        return -1;
    }
    uint32_t total_pages = 0u;
    for (uint32_t i = 0; i < nbufs; ++i) {
        if (bufs[i].len > 0u) {
            if (bufs[i].dsp_addr == 0u || bufs[i].page_addr == 0u || bufs[i].page_size == 0u) {
                return -1;
            }
            int dup = 0;
            for (uint32_t j = 0; j < i; ++j) {
                if (bufs[j].len > 0u &&
                    bufs[j].page_addr == bufs[i].page_addr &&
                    bufs[j].page_size == bufs[i].page_size) {
                    dup = 1;
                    break;
                }
            }
            if (!dup) {
                ++total_pages;
            }
        }
    }
    const size_t rpra_bytes = (size_t)nbufs * sizeof(SfrpcRemoteArg);
    const size_t inv_bytes  = (size_t)nbufs * sizeof(SfrpcInvokeBuf);
    const size_t phy_bytes  = (size_t)total_pages * sizeof(SfrpcPhyPage);
    if (rpra_bytes + inv_bytes + phy_bytes > meta_cap) {
        return -1;
    }
    sfrpc_zero_wc(meta, meta_cap);

    uint32_t pg = 0u;
    for (uint32_t i = 0; i < nbufs; ++i) {
        SfrpcRemoteArg ra;
        SfrpcInvokeBuf ib;
        if (bufs[i].len > 0u) {
            uint32_t found = pg;
            for (uint32_t j = 0; j < i; ++j) {
                if (bufs[j].len > 0u &&
                    bufs[j].page_addr == bufs[i].page_addr &&
                    bufs[j].page_size == bufs[i].page_size) {
                    SfrpcInvokeBuf prev_ib;
                    memcpy(&prev_ib, meta + rpra_bytes + (size_t)j * sizeof(SfrpcInvokeBuf), sizeof(prev_ib));
                    found = prev_ib.pgidx;
                    break;
                }
            }
            ra.pv = bufs[i].dsp_addr;
            ra.len = bufs[i].len;
            ib.num_pages = 1u;
            ib.pgidx = found;
            if (found == pg) {
                SfrpcPhyPage pp;
                pp.addr = bufs[i].page_addr;
                pp.size = bufs[i].page_size;
                sfrpc_copy_wc(meta + rpra_bytes + inv_bytes + (size_t)pg * sizeof(SfrpcPhyPage),
                              &pp, sizeof(pp));
                ++pg;
            }
        } else {
            ra.pv = 0u;
            ra.len = 0u;
            ib.num_pages = 0u;
            ib.pgidx = 0u;
        }
        sfrpc_copy_wc(meta + (size_t)i * sizeof(SfrpcRemoteArg), &ra, sizeof(ra));
        sfrpc_copy_wc(meta + rpra_bytes + (size_t)i * sizeof(SfrpcInvokeBuf), &ib, sizeof(ib));
    }
    if (out_total_pages) {
        *out_total_pages = total_pages;
    }
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_SENSORS_FASTRPC_H */
