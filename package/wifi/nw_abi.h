/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The boundary between the board code and the Ath12kWifiLegacy module. Plain C types only. */
#ifndef NW_ABI_H
#define NW_ABI_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
struct lx_platform {
  uint64_t (*now_ms)(void);
  void (*sleep_ms)(unsigned int ms);
  void (*poll)(void);
  void (*log)(int level, const char *line);
  void (*halt)(void);
  void *(*alloc)(size_t n);
  void (*free)(void *p);
  void *(*dma_alloc)(size_t n, uint64_t *bus);
  void (*dma_free)(size_t n, void *p, uint64_t bus);
  uint64_t (*dma_map)(void *p, size_t n, int dir);
  void (*dma_sync)(uint64_t bus, size_t n, int dir);
  int (*fw_get)(const char *name, const uint8_t **data, size_t *size);
};
struct nw_board {
  void *bar; size_t bar_len;
  uint16_t device_id, msi_cap; int irq_base;
  int (*cfg_read)(int off, int size, uint32_t *v);
  int (*cfg_write)(int off, int size, uint32_t v);
  int (*msi_target)(uint32_t *lo, uint32_t *hi, uint32_t *data);
  void *(*map_phys)(uint64_t pa, size_t n);
};
struct nw_wifi_stats { uint32_t stage, scans, frames, beacons, bss_seen; int last_err; };
struct nw_bss_info {
  uint8_t bssid[6]; uint8_t ssid_len; uint8_t ssid[32];
  uint32_t freq_mhz; int8_t signal_dbm; uint16_t caps, beacon_int; uint32_t age_ms;
  uint16_t ie_len; uint8_t ie[384];
};
enum { NW_STA_OFF, NW_STA_IDLE, NW_STA_SCANNING, NW_STA_AUTH, NW_STA_ASSOC, NW_STA_KEYS, NW_STA_UP };
enum { NW_RES_OK = 0, NW_RES_NOT_FOUND = 1, NW_RES_TIMEOUT = 2, NW_RES_REJECTED = 3, NW_RES_BAD_KEY = 4, NW_RES_UNSUPPORTED = 5, NW_RES_FAILED = 6 };
struct nw_wifi_status { uint32_t state; int32_t result; uint8_t bssid[6]; uint8_t ssid_len; uint8_t ssid[32]; uint32_t freq_mhz; int8_t signal_dbm; uint8_t mac[6]; uint32_t channels; };
struct nw_wifi_events {
  void (*scan_done)(void);
  void (*connect_done)(int result);
  void (*link_lost)(int reason);
  void (*rx)(const uint8_t *eth, size_t len);
};
void nw_wifi_set_events(const struct nw_wifi_events *ev);
int nw_wifi_scan(const uint8_t *ssid, size_t len);
int nw_wifi_bss_count(void);
int nw_wifi_bss_get(int i, struct nw_bss_info *out);
int nw_wifi_connect(const uint8_t *ssid, size_t len, const uint8_t *bssid, const char *pass, size_t plen);
void nw_wifi_disconnect(void);
int nw_wifi_tx(const uint8_t *eth, size_t len);
void nw_wifi_status_get(struct nw_wifi_status *st);
void nw_wifi_tx_reasons(char *text, int size);
int nw_wifi_start(const struct lx_platform *p, const struct nw_board *b);
int nw_wifi_step(void);
void nw_wifi_stop(void);
extern struct nw_wifi_stats nw_wifi_stats;
extern volatile uint64_t nw_wifi_where[4];
#ifdef __cplusplus
}
#endif
#endif
