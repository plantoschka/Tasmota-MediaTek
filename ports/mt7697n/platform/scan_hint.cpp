// SPDX-License-Identifier: GPL-3.0-or-later
#include "scan_hint.h"
#include <stddef.h>
extern "C" {
#include <wifi_scan.h>
static_assert(offsetof(CMD_IOT_START_SCAN_T,channel_list)==44 &&
              offsetof(ch_list_t,triplet)==2 && sizeof(ch_desc_t)==4 &&
              offsetof(ch_desc_t,first_channel)==0 && offsetof(ch_desc_t,num_of_ch)==1 &&
              offsetof(ch_desc_t,channel_prop)==2 && offsetof(ch_desc_t,tx_power)==3,
              "Review MediaTek scan message layout");
P_CMD_IOT_START_SCAN_T __real_wifi_get_scan_param_and_channel_list(int32_t*);
P_CMD_IOT_START_SCAN_T __wrap_wifi_get_scan_param_and_channel_list(int32_t* length) {
  auto* p=__real_wifi_get_scan_param_and_channel_list(length);
  mt7697::scanHint().apply(reinterpret_cast<uint8_t*>(p),length);
  return p;
}
}
