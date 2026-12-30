// SPDX-License-Identifier: GPL-3.0-or-later
#include "join_timing.h"
#include <stddef.h>
#include <string.h>
extern "C" {
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <netif/etharp.h>
uint32_t variant_millis();
struct wpa_supplicant;
struct wpa_sm;
void __real_wpa_supplicant_set_state(wpa_supplicant*,int);
void __wrap_wpa_supplicant_set_state(wpa_supplicant* w,int state) {
  auto& t=mt7697::joinTiming();
  // LinkIt SDK state transitions, observed at function entry.
  if (state==6) t.mark(t.associated,variant_millis());
  if (state==9) t.mark(t.completed,variant_millis());
  __real_wpa_supplicant_set_state(w,state);
}
int __real_wpa_sm_rx_eapol(wpa_sm*,const uint8_t*,const uint8_t*,size_t);
int __wrap_wpa_sm_rx_eapol(wpa_sm* w,const uint8_t* src,const uint8_t* data,size_t n) {
  auto& t=mt7697::joinTiming();
  t.mark(t.eapol,variant_millis());
  return __real_wpa_sm_rx_eapol(w,src,data,n);
}
void __real_wifi_os_task_sleep(uint32_t);
void __wrap_wifi_os_task_sleep(uint32_t ms) {
  auto& t=mt7697::joinTiming();
  const bool measure=ms==30 && t.get(t.completed) && !t.get(t.sleepStart) && variant_millis()<6000;
  if (measure) t.mark(t.sleepStart,variant_millis());
  __real_wifi_os_task_sleep(ms);
  if (measure) t.mark(t.sleepEnd,variant_millis());
}
}
namespace {
// These callbacks and installation run on the lwIP thread only.
static_assert(ETH_PAD_SIZE==0 && offsetof(netif,linkoutput)==24,"Check LinkIt Ethernet ABI");
netif* station=nullptr;
netif_linkoutput_fn original=nullptr;
bool gatewayArp(netif* iface,pbuf* packet,bool tx) {
  uint8_t a[42];
  if (!packet || packet->tot_len<sizeof a || !iface->gw.addr || !iface->ip_addr.addr ||
      iface->gw.addr==iface->ip_addr.addr) return false;
  if (pbuf_copy_partial(packet,a,sizeof a,0)!=sizeof a) return false;
  static const uint8_t prefix[]={8,6,0,1,8,0,6,4,0};
  return !memcmp(a+12,prefix,sizeof prefix) && a[21]==(tx?1:2) &&
         !memcmp(a+(tx?28:38),&iface->ip_addr.addr,4) &&
         !memcmp(a+(tx?38:28),&iface->gw.addr,4);
}
err_t observeOutput(netif* iface,pbuf* p) {
  auto& t=mt7697::joinTiming();
  const uint32_t now=variant_millis();
  const bool match=now<=6000 && gatewayArp(iface,p,true);
  const auto result=original(iface,p);
  if (match && result==ERR_OK) t.mark(t.arpTx,now);
  if ((t.get(t.arpTx) || now>6000) && iface->linkoutput==observeOutput)
    iface->linkoutput=original;
  return result;
}
}
void mt7697::watchGateway(netif* iface) {
  if (station || !iface || !iface->gw.addr || !iface->linkoutput || variant_millis()>6000) return;
  station=iface;
  original=iface->linkoutput;
  iface->linkoutput=observeOutput;
}
extern "C" {
err_t __real_ethernet_input(pbuf*,netif*);
err_t __wrap_ethernet_input(pbuf* p,netif* iface) {
  auto& t=mt7697::joinTiming();
  if (iface && iface==station && t.get(t.arpTx) && !t.get(t.arpRx)) {
    const auto now=variant_millis();
    if (now<=6000 && gatewayArp(iface,p,false)) t.mark(t.arpRx,now);
  }
  return __real_ethernet_input(p,iface);
}
}
