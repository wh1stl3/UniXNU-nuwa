/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for NuwaWifiOffloadPolicy.h (#52 item 5). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../package/NuwaWifiOffloadPolicy.h"

static void build_ipv4_frame(uint8_t *buf, uint8_t ihl_words, uint16_t frag, uint8_t proto, uint16_t ip_len, uint16_t udp_csum) {
    memset(buf, 0, 128);
    buf[12] = 0x08u;
    buf[13] = 0x00u;
    buf[14] = (uint8_t)((4u << 4) | (ihl_words & 0x0fu));
    buf[16] = (uint8_t)(ip_len >> 8);
    buf[17] = (uint8_t)(ip_len & 0xffu);
    buf[20] = (uint8_t)(frag >> 8);
    buf[21] = (uint8_t)(frag & 0xffu);
    buf[23] = proto;
    if (proto == 17u) {
        buf[40] = (uint8_t)(udp_csum >> 8);
        buf[41] = (uint8_t)(udp_csum & 0xffu);
    }
}

static void build_ipv6_frame(uint8_t *buf, uint8_t nh, uint16_t plen, uint16_t udp_csum) {
    memset(buf, 0, 128);
    buf[12] = 0x86u;
    buf[13] = 0xddu;
    buf[14] = 0x60u;
    buf[18] = (uint8_t)(plen >> 8);
    buf[19] = (uint8_t)(plen & 0xffu);
    buf[20] = nh;
    if (nh == 17u) {
        buf[60] = (uint8_t)(udp_csum >> 8);
        buf[61] = (uint8_t)(udp_csum & 0xffu);
    }
}

int main(void) {
    /* TX checksum flag mapping */
    assert(nuwa_wifi_tx_csum_flags(false, true, true, true, true) == 0u);
    assert(nuwa_wifi_tx_csum_flags(true, false, false, false, false) == 0u);
    assert(nuwa_wifi_tx_csum_flags(true, true, false, false, false) == NUWA_WIFI_CSUM_TX_TCP4);
    assert(nuwa_wifi_tx_csum_flags(true, false, true, false, false) == NUWA_WIFI_CSUM_TX_UDP4);
    assert(nuwa_wifi_tx_csum_flags(true, false, false, true, false) == NUWA_WIFI_CSUM_TX_TCP6);
    assert(nuwa_wifi_tx_csum_flags(true, false, false, false, true) == NUWA_WIFI_CSUM_TX_UDP6);
    assert(nuwa_wifi_tx_csum_flags(true, true, true, true, true) ==
           (NUWA_WIFI_CSUM_TX_TCP4 | NUWA_WIFI_CSUM_TX_UDP4 | NUWA_WIFI_CSUM_TX_TCP6 | NUWA_WIFI_CSUM_TX_UDP6));

    /* RX checksum classification */
    uint8_t f[128];
    build_ipv4_frame(f, 5u, 0u, 6u, 40u, 0u);
    assert(nuwa_wifi_rx_csum_classify(false, f, 54u, 54u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_NONE);
    assert(nuwa_wifi_rx_csum_classify(true, f, 54u, 54u, 0u) == NUWA_RX_CSUM_NONE);
    assert(nuwa_wifi_rx_csum_classify(true, f, 33u, 54u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_NONE);
    assert(nuwa_wifi_rx_csum_classify(true, f, 54u, 54u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_IPV4_L4_GOOD);

    /* IPv4 options or fragment must be rejected */
    build_ipv4_frame(f, 6u, 0u, 6u, 44u, 0u);
    assert(nuwa_wifi_rx_csum_classify(true, f, 58u, 58u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_NONE);
    build_ipv4_frame(f, 5u, 0x2000u, 6u, 40u, 0u);
    assert(nuwa_wifi_rx_csum_classify(true, f, 54u, 54u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_NONE);

    /* IPv4 UDP nonzero vs zero checksum */
    build_ipv4_frame(f, 5u, 0u, 17u, 28u, 0x1234u);
    assert(nuwa_wifi_rx_csum_classify(true, f, 42u, 42u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_IPV4_L4_GOOD);
    build_ipv4_frame(f, 5u, 0u, 17u, 28u, 0x0000u);
    assert(nuwa_wifi_rx_csum_classify(true, f, 42u, 42u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_IPV4_ONLY);

    /* IPv4 ICMP -> IP only */
    build_ipv4_frame(f, 5u, 0u, 1u, 28u, 0u);
    assert(nuwa_wifi_rx_csum_classify(true, f, 42u, 42u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_IPV4_ONLY);

    /* IPv6 TCP/UDP */
    build_ipv6_frame(f, 6u, 20u, 0u);
    assert(nuwa_wifi_rx_csum_classify(true, f, 74u, 74u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_IPV6_L4_GOOD);
    assert(nuwa_wifi_rx_csum_classify(true, f, 62u, 70u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_NONE);
    build_ipv6_frame(f, 17u, 8u, 0xabcdu);
    assert(nuwa_wifi_rx_csum_classify(true, f, 62u, 62u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_IPV6_L4_GOOD);
    build_ipv6_frame(f, 17u, 8u, 0x0000u);
    assert(nuwa_wifi_rx_csum_classify(true, f, 62u, 62u, NUWA_WIFI_CSUM_RX_VALID) == NUWA_RX_CSUM_NONE);

    puts("test_nuwa_wifi_offload_host: PASS");
    return 0;
}
