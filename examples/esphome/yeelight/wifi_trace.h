#pragma once

#include <cstdint>
#include <cstdio>

#include <esp_event.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <nvs.h>

#include "esphome/core/hal.h"

namespace yeelight_wifi_trace {

struct Trace {
  uint32_t setup_done_ms{0};
  uint32_t sta_start_ms{0};
  uint32_t scan_done_ms{0};
  uint32_t assoc_ms{0};
  uint32_t got_ip_ms{0};
  uint32_t disc_ms{0};
  uint16_t disc_cnt{0};
  uint16_t disc_reason{0};
  int8_t disc_rssi{0};
  uint8_t cfg_ch{0};
  uint8_t cfg_bssid{0};
  uint8_t cfg_scan_method{0};
  uint8_t phy_nvs{0};
  uint8_t reset_reason{0};
  bool fast_scan_used{false};
  bool registered{false};
};

inline Trace &state() {
  static Trace t;
  return t;
}

inline void on_event(void *, esp_event_base_t base, int32_t id, void *data) {
  auto &t = state();
  const uint32_t now = esphome::millis();
  if (base == WIFI_EVENT) {
    if (id == WIFI_EVENT_STA_START && t.sta_start_ms == 0) {
      t.sta_start_ms = now;
    } else if (id == WIFI_EVENT_SCAN_DONE && t.scan_done_ms == 0) {
      t.scan_done_ms = now;
    } else if (id == WIFI_EVENT_STA_CONNECTED && t.assoc_ms == 0) {
      t.assoc_ms = now;
    } else if (id == WIFI_EVENT_STA_DISCONNECTED && t.assoc_ms == 0) {
      t.disc_cnt++;
      if (t.disc_ms == 0) {
        t.disc_ms = now;
        if (data != nullptr) {
          const auto *ev = static_cast<const wifi_event_sta_disconnected_t *>(data);
          t.disc_reason = ev->reason;
          t.disc_rssi = ev->rssi;
        }
      }
    }
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP && t.got_ip_ms == 0) {
    t.got_ip_ms = now;
  }
}

inline void begin() {
  auto &t = state();
  if (t.registered) return;
  t.reset_reason = static_cast<uint8_t>(esp_reset_reason());

  nvs_handle_t h = 0;
  if (nvs_open("phy", NVS_READONLY, &h) == ESP_OK) {
    size_t len = 0;
    t.phy_nvs = (nvs_get_blob(h, "cal_data", nullptr, &len) == ESP_OK && len > 0) ? 1 : 0;
    nvs_close(h);
  }

  // Ensure default event loop exists (ESP_ERR_INVALID_STATE = already created).
  (void) esp_event_loop_create_default();
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &on_event, nullptr);
  esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &on_event, nullptr);
  t.registered = true;
}

inline void after_wifi_setup() {
  auto &t = state();
  t.setup_done_ms = esphome::millis();
  wifi_config_t cfg{};
  if (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK) {
    t.cfg_ch = cfg.sta.channel;
    t.cfg_bssid = cfg.sta.bssid_set ? 1 : 0;
    t.cfg_scan_method = static_cast<uint8_t>(cfg.sta.scan_method);
  }
}

inline bool had_fast_connect() {
  return state().cfg_ch != 0;
}

inline void format(char *buf, size_t len) {
  const auto &t = state();
  snprintf(buf, len,
           "Setup %ums | Start %ums | Assoc %ums | IP %ums | Scan %ums(FS%u) | Disc %u(%u@%ums r%d) | Ch%u B%u M%u | R%u",
           (unsigned) t.setup_done_ms,
           (unsigned) t.sta_start_ms,
           (unsigned) t.assoc_ms,
           (unsigned) t.got_ip_ms,
           (unsigned) t.scan_done_ms,
           t.fast_scan_used ? 1U : 0U,
           (unsigned) t.disc_cnt,
           (unsigned) t.disc_reason,
           (unsigned) t.disc_ms,
           (int) t.disc_rssi,
           (unsigned) t.cfg_ch,
           (unsigned) t.cfg_bssid,
           (unsigned) t.cfg_scan_method,
           (unsigned) t.reset_reason);
}

}  // namespace yeelight_wifi_trace

// One-shot single-channel recovery scan after fast_connect hits AUTH_FAIL (202) / ASSOC_FAIL (203) /
// HANDSHAKE_TIMEOUT (204) on a known saved channel: instead of a ~2.8 s 13-channel full scan, scan only
// the saved channel for max 80 ms once. On NO_AP_FOUND (201) or any subsequent scan, fall through to
// ESPHome's unmodified full scan.
extern "C" esp_err_t __real_esp_wifi_scan_start(const wifi_scan_config_t *config, bool block);

extern "C" esp_err_t __wrap_esp_wifi_scan_start(const wifi_scan_config_t *config, bool block) {
  auto &t = yeelight_wifi_trace::state();
  if (config != nullptr && config->channel == 0 && !block && !t.fast_scan_used && t.assoc_ms == 0 &&
      t.cfg_ch >= 1 && t.cfg_ch <= 13 &&
      (t.disc_reason == WIFI_REASON_AUTH_FAIL || t.disc_reason == WIFI_REASON_ASSOC_FAIL ||
       t.disc_reason == WIFI_REASON_HANDSHAKE_TIMEOUT)) {
    wifi_scan_config_t fast = *config;
    fast.channel = t.cfg_ch;
    fast.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    fast.scan_time.active.min = 0;
    fast.scan_time.active.max = 80;
    t.fast_scan_used = true;
    return __real_esp_wifi_scan_start(&fast, block);
  }
  return __real_esp_wifi_scan_start(config, block);
}
