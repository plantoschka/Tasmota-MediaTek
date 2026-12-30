#pragma once

#include <esp_sntp.h>

namespace yeelight_sntp {

inline void stop() {
  if (esp_sntp_enabled()) {
    esp_sntp_stop();
  }
}

inline void kick() {
  if (esp_sntp_enabled()) {
    esp_sntp_restart();
  } else {
    esp_sntp_init();
  }
}

}  // namespace yeelight_sntp
