// SPDX-License-Identifier: GPL-3.0-or-later
#include "scan_hint.h"
#include "join_timing.h"
#include <stddef.h>
extern "C" {
#include <wifi_scan.h>
uint32_t variant_millis();
struct wpa_supplicant;
struct wpa_bss;
struct wpa_ssid;
struct wpa_scan_results;
struct scan_info;
wpa_scan_results* __real_wpa_supplicant_get_scan_results(wpa_supplicant*,scan_info*,int);
wpa_scan_results* __wrap_wpa_supplicant_get_scan_results(wpa_supplicant* w,scan_info* info,int mode) {
  auto* results=__real_wpa_supplicant_get_scan_results(w,info,mode);
  // Pinned LinkIt ARM ABI: { result pointer array, uint32_t count }.
  // Read only the count, never touch individual network records.
  static_assert(sizeof(void*)==4,"LinkIt ARM ABI");
  uint32_t n=0;
  if (results) __builtin_memcpy(&n,reinterpret_cast<const uint8_t*>(results)+4,4);
  mt7697::scanHint().markFound(results!=nullptr,n);
  return results;
}
void __real_wpa_supplicant_req_scan(wpa_supplicant*,int,int);
void __wrap_wpa_supplicant_req_scan(wpa_supplicant* w,int sec,int us) {
  if (w && sec==0 && us==100000 && !mt7697::scanHint().count())
    us=mt7697::scanHint().scanDelay(sec,us,variant_millis());
  else if (w && (mt7697::scanHint().count()==1 || mt7697::scanHint().count()==2))
    mt7697::scanHint().retryDelay(sec,us,variant_millis());
  __real_wpa_supplicant_req_scan(w,sec,us);
}
void __real_wpa_supplicant_associate(wpa_supplicant*,wpa_bss*,wpa_ssid*);
void __wrap_wpa_supplicant_associate(wpa_supplicant* w,wpa_bss* ap,wpa_ssid* net) {
  auto& t=mt7697::joinTiming();
  const auto now=variant_millis();
  mt7697::scanHint().markAssociation(now);
  t.mark(t.begin,now);
  __real_wpa_supplicant_associate(w,ap,net);
  if (t.get(t.begin)) t.mark(t.done,variant_millis());
}
int32_t __real_wifi_inband_bssid(uint8_t,uint8_t*,uint8_t,uint8_t,uint8_t,uint8_t*);
int32_t __wrap_wifi_inband_bssid(uint8_t set,uint8_t* addr,uint8_t ch,uint8_t wps,uint8_t n,uint8_t* ssid) {
  auto& t=mt7697::joinTiming();
  const bool sample=set==1 && t.beginCommand(1,ch,variant_millis());
  const auto r=__real_wifi_inband_bssid(set,addr,ch,wps,n,ssid);
  if (sample) t.mark(t.returned,variant_millis());
  return r;
}
int32_t __real_wifi_inband_ssid_channel(uint8_t,uint8_t,uint8_t*,uint8_t*,uint8_t);
int32_t __wrap_wifi_inband_ssid_channel(uint8_t set,uint8_t port,uint8_t* ssid,uint8_t* len,uint8_t ch) {
  auto& t=mt7697::joinTiming();
  const bool sample=set==1 && port==0 && t.beginCommand(2,ch,variant_millis());
  const auto r=__real_wifi_inband_ssid_channel(set,port,ssid,len,ch);
  if (sample) t.mark(t.returned,variant_millis());
  return r;
}
union wpa_event_data;
void __real_wpa_supplicant_event(void*,int,wpa_event_data*);
void __wrap_wpa_supplicant_event(void* ctx,int code,wpa_event_data* data) {
  auto& t=mt7697::joinTiming();
  if (code==0 && t.get(t.begin)) t.mark(t.event,variant_millis());
  __real_wpa_supplicant_event(ctx,code,data);
}
SCAN_ARRAY_ITEM* __real_wifi_scan_table_array(void);
SCAN_ARRAY_ITEM* __wrap_wifi_scan_table_array(void) {
  mt7697::scanHint().markResults(variant_millis());
  return __real_wifi_scan_table_array();
}
static_assert(offsetof(CMD_IOT_START_SCAN_T,channel_list)==44 &&
              offsetof(ch_list_t,triplet)==2 && sizeof(ch_desc_t)==4 &&
              offsetof(ch_desc_t,first_channel)==0 && offsetof(ch_desc_t,num_of_ch)==1 &&
              offsetof(ch_desc_t,channel_prop)==2 && offsetof(ch_desc_t,tx_power)==3,
              "Review MediaTek scan message layout");
P_CMD_IOT_START_SCAN_T __real_wifi_get_scan_param_and_channel_list(int32_t*);
P_CMD_IOT_START_SCAN_T __wrap_wifi_get_scan_param_and_channel_list(int32_t* length) {
  auto* p=__real_wifi_get_scan_param_and_channel_list(length);
  const auto now=variant_millis();
  mt7697::scanHint().apply(reinterpret_cast<uint8_t*>(p),length,now);
  mt7697::scanHint().markRequest(now);
  return p;
}
}
