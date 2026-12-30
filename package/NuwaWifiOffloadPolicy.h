/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure C11 Wi-Fi hardware checksum offload policy for nuwa Ath12kWifi (#52 item 5). */
#ifndef NUWA_WIFI_OFFLOAD_POLICY_H
#define NUWA_WIFI_OFFLOAD_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mirrors nw_abi.h NW_CSUM_* bits (kept self-contained for host unit tests). */
#define NUWA_WIFI_CSUM_RX_VALID  (1u << 0)
#define NUWA_WIFI_CSUM_TX_TCP4   (1u << 1)
#define NUWA_WIFI_CSUM_TX_UDP4   (1u << 2)
#define NUWA_WIFI_CSUM_TX_TCP6   (1u << 3)
#define NUWA_WIFI_CSUM_TX_UDP6   (1u << 4)

/* Mirrors XNU mbuf_csum_request_flags_t bits. */
#define NUWA_MBUF_REQ_TCP4       0x0002u
#define NUWA_MBUF_REQ_UDP4       0x0004u
#define NUWA_MBUF_REQ_TCP6       0x0010u
#define NUWA_MBUF_REQ_UDP6       0x0020u

/* Mirrors XNU mbuf_csum_performed_flags_t bits. */
#define NUWA_MBUF_DID_IP         0x0100u
#define NUWA_MBUF_IP_GOOD        0x0200u
#define NUWA_MBUF_DID_DATA       0x0400u
#define NUWA_MBUF_PSEUDO_HDR     0x0800u

static inline uint32_t nuwa_wifi_tx_csum_flags(bool enabled,
                                               bool req_tcp4,
                                               bool req_udp4,
                                               bool req_tcp6,
                                               bool req_udp6) {
    if (!enabled) return 0u;
    uint32_t out = 0u;
    if (req_tcp4) out |= NUWA_WIFI_CSUM_TX_TCP4;
    if (req_udp4) out |= NUWA_WIFI_CSUM_TX_UDP4;
    if (req_tcp6) out |= NUWA_WIFI_CSUM_TX_TCP6;
    if (req_udp6) out |= NUWA_WIFI_CSUM_TX_UDP6;
    return out;
}

typedef enum nuwa_wifi_rx_csum_kind {
    NUWA_RX_CSUM_NONE = 0,
    NUWA_RX_CSUM_IPV4_ONLY = 1,
    NUWA_RX_CSUM_IPV4_L4_GOOD = 2,
    NUWA_RX_CSUM_IPV6_L4_GOOD = 3,
} nuwa_wifi_rx_csum_kind_t;

/* Classify hardware RX checksum status from Ethernet frame bytes.
 * Never marks fragmented IPv4, IPv4 options (IHL != 20), truncated headers,
 * or zero-checksum UDP frames as L4-good. */
static inline nuwa_wifi_rx_csum_kind_t nuwa_wifi_rx_csum_classify(bool enabled,
                                                                  const uint8_t *frame,
                                                                  size_t held,
                                                                  size_t length,
                                                                  uint32_t csum_flags) {
    if (!enabled || !frame || !(csum_flags & NUWA_WIFI_CSUM_RX_VALID) || held < 34u || length < held) {
        return NUWA_RX_CSUM_NONE;
    }
    const unsigned eth_type = ((unsigned)frame[12] << 8) | (unsigned)frame[13];
    if (eth_type == 0x0800u) {
        const uint8_t *ip = frame + 14;
        const unsigned version = (unsigned)(ip[0] >> 4);
        const unsigned ihl = (unsigned)(ip[0] & 0x0fu) * 4u;
        const unsigned total = ((unsigned)ip[2] << 8) | (unsigned)ip[3];
        const unsigned frag = (((unsigned)ip[6] << 8) | (unsigned)ip[7]) & 0x3fffu;
        if (version != 4u || ihl != 20u || frag != 0u || total < 20u || 14u + total > length) {
            return NUWA_RX_CSUM_NONE;
        }
        const uint8_t proto = ip[9];
        if (proto == 6u && total >= 40u) {
            return NUWA_RX_CSUM_IPV4_L4_GOOD;
        }
        if (proto == 17u && total >= 28u && held >= 42u && ((frame[40] | frame[41]) != 0u)) {
            return NUWA_RX_CSUM_IPV4_L4_GOOD;
        }
        return NUWA_RX_CSUM_IPV4_ONLY;
    }
    if (eth_type == 0x86ddu && held >= 62u) {
        const uint8_t *ip6 = frame + 14;
        const unsigned version = (unsigned)(ip6[0] >> 4);
        const unsigned plen = ((unsigned)ip6[4] << 8) | (unsigned)ip6[5];
        const uint8_t nh = ip6[6];
        if (version != 6u || 14u + 40u + plen > length) {
            return NUWA_RX_CSUM_NONE;
        }
        if (nh == 6u && plen >= 20u) {
            return NUWA_RX_CSUM_IPV6_L4_GOOD;
        }
        if (nh == 17u && plen >= 8u && ((frame[60] | frame[61]) != 0u)) {
            return NUWA_RX_CSUM_IPV6_L4_GOOD;
        }
    }
    return NUWA_RX_CSUM_NONE;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_WIFI_OFFLOAD_POLICY_H */
