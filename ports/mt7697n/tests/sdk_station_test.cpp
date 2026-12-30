// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "../platform/sdk_network.h"
#include "../platform/boot_times.h"
#include "../platform/scan_hint.h"
static uint32_t tick=10;
extern "C" uint32_t variant_millis(){ return tick++; }
#include <LWiFi.h>
static netif iface{};
static bool initialized=false, tcpip=false, missing=false;
static int fail_call=0, calls=0, dhcp_calls=0, dhcp_error=0, mailbox_error=0, sem_allocs=0;
static uint8_t link_status=0;
static uint8_t radio_mode=WIFI_MODE_STA_ONLY;
static bool mode_query_error=false;
static int driver_ip_mode=0,ready_calls=0,ready_result=0;
static std::string sequence;
static ip_addr_t dns_servers[2] = {{0x01B2A8C0u}, {0u}};
static int operation(char code) { sequence+=code; return ++calls==fail_call ? -1 : 0; }
namespace mt7697 {
static bool recovery=false;
bool recovery_mode(){return recovery;}
static bool staged=false;
void stage_station(const char*,const char*) {staged=true;}
bool finish_station_stage() {bool value=staged;staged=false;return value;}
bool apply_setup_ap() {
  assert(radio_mode==WIFI_MODE_REPEATER);return operation('P')>=0;
}
void report_network_rx() {}
void network_trace_printf(const char*, ...) {}
}
extern "C" {
const ip_addr_t zero_ip{};
ip_addr_t dns_getserver(uint8_t numdns) { return numdns < 2 ? dns_servers[numdns] : zero_ip; }
void dns_setserver(uint8_t numdns, const ip_addr_t* dnsserver) {
  assert(tcpip);
  if (numdns < 2) dns_servers[numdns] = dnsserver ? *dnsserver : zero_ip;
}
int32_t __wrap_connsys_util_firmware_download();
int32_t __real_connsys_util_firmware_download() {return -3;}
void __wrap_lwip_tcpip_init(lwip_tcpip_config_t*,uint8_t);
static lwip_tcpip_config_t tcp_settings;
void __real_lwip_tcpip_init(lwip_tcpip_config_t* c,uint8_t m) {assert(c==&tcp_settings && m==1);}
void init_global_connsys() {
  if (!initialized) {
    assert(__wrap_connsys_util_firmware_download()==-3);
    __wrap_lwip_tcpip_init(&tcp_settings,1);
  }
  initialized=true;
}
bool wifi_ready() { return initialized; }
int wifi_config_set_ip_mode(uint8_t mode) {
  assert(mode==STA_IP_MODE_DHCP);
  int result=operation('I');if(result==0)driver_ip_mode=mode;return result;
}
int wifi_config_get_bssid(uint8_t* mac) {memset(mac,0,6);return 0;}
int wifi_config_get_channel(uint8_t,uint8_t* channel) {*channel=1;return 0;}
int wifi_config_get_rx_filter(uint32_t* filter) {*filter=0;return 0;}
int wifi_connection_inform_ip_ready() {
  assert(!tcpip && driver_ip_mode==STA_IP_MODE_DHCP);
  assert(iface.ip_addr.addr && iface.link && iface.up);
  ++ready_calls;return ready_result;
}
int wifi_config_get_opmode(uint8_t* mode) {*mode=radio_mode;return mode_query_error?-1:0;}
int wifi_config_set_opmode(uint8_t mode) {
  int result=operation('M');if(result==0)radio_mode=mode;return result;
}
int wifi_config_set_radio(uint8_t on) {
  (void)on;assert(false && "Station lifecycle must not toggle shared radio");return -1;
}
int wifi_connection_disconnect_ap() {int result=operation('D');if (result==0)link_status=0;return result;}
int wifi_config_set_ssid(uint8_t port,uint8_t*,uint8_t) { assert(port==0);return operation('S'); }
int wifi_config_set_security_mode(uint8_t port,int auth,int encryption) {
  assert(port==0);assert((auth==WIFI_AUTH_MODE_WPA2_PSK && encryption==WIFI_ENCRYPT_TYPE_AES_ENABLED)||
      (auth==WIFI_AUTH_MODE_OPEN && encryption==WIFI_ENCRYPT_TYPE_WEP_DISABLED));return operation('A');
}
int wifi_config_set_wpa_psk_key(uint8_t,uint8_t*,uint8_t) {return operation('K');}
int wifi_config_reload_setting() {assert(driver_ip_mode==STA_IP_MODE_DHCP);return operation('R');}
int wifi_connection_get_link_status(uint8_t* value) {*value=link_status;return 0;}
netif* netif_find_by_type(int) {assert(tcpip);return missing?nullptr:&iface;}
void netif_set_link_down(netif* n) {assert(tcpip);n->link=false;}
void netif_set_link_up(netif* n) {assert(tcpip);n->link=true;}
void netif_set_up(netif* n) {assert(tcpip);n->up=true;}
void netif_set_default(netif*) {assert(tcpip);}
void netif_set_addr(netif* n,const ip_addr_t* ip,const ip_addr_t* mask,const ip_addr_t* gw) {
  assert(tcpip);n->ip_addr=*ip;n->netmask=*mask;n->gw=*gw;
}
int netif_is_link_up(netif* n) {assert(tcpip);return n->link;}
int dhcp_start(netif*) {assert(tcpip);++dhcp_calls;return dhcp_error;}
void dhcp_stop(netif* n) {assert(tcpip);n->lease=false;}
int dhcp_supplied_address(netif* n) {assert(tcpip);return n->lease;}
int sys_sem_new(sys_sem_t* s,int) {++sem_allocs;*s=0;return 0;}
void sys_sem_free(sys_sem_t*) {}
void sys_sem_signal(sys_sem_t* s) {*s=1;}
void sys_arch_sem_wait(sys_sem_t* s,int) {assert(*s==1);*s=0;}
int tcpip_callback(void(*f)(void*),void* p) {
  if(mailbox_error)return -1;
  tcpip=true;f(p);tcpip=false;return 0;
}
}
int main(int argc,char** argv) {
  using namespace mt7697;
  {
    ScanHint early{};
    assert(early.scanDelay(0,100000,330)==100000);
    early.saved=14; early.arm(); assert(early.scanDelay(0,100000,331)==100000);
    early.saved=6; early.arm(); early.cancel(); assert(early.scanDelay(0,100000,332)==100000);
    early.arm();
    assert(early.scanDelay(1,100000,333)==100000 && early.scanDelay(0,0,334)==0);
    assert(early.scanDelay(0,99999,335)==99999 && early.scanDelay(0,100000,336)==0);
    assert(early.scanDelay(0,100000,337)==100000 && early.read(early.timerMs)==336);
    ScanHint late{};late.saved=6;late.arm();late.apply(nullptr,nullptr);late.arm();
    assert(late.scanDelay(0,100000,450)==100000);
    ScanHint timing{};
    timing.markAssociation(120);assert(!timing.read(timing.associateMs));
    timing.markResults(100);
    assert(!timing.read(timing.firstResults));
    timing.apply(nullptr,nullptr); timing.markRequest(341);
    timing.markResults(420); timing.markResults(421);
    timing.markAssociation(430);timing.markAssociation(440);
    assert(timing.read(timing.associateMs)==430);
    timing.apply(nullptr,nullptr); timing.markRequest(800); timing.markResults(900);
    assert(timing.read(timing.firstRequest)==341 && timing.read(timing.firstResults)==420);
    ScanHint retry{};
    retry.apply(nullptr,nullptr); retry.markRequest(300);
    retry.apply(nullptr,nullptr); retry.markResults(600);
    assert(!retry.read(retry.firstResults));
    uint8_t list[54]={}; list[44]=2;list[46]=1;list[47]=11;list[50]=12;list[51]=2;list[52]=1;list[53]=7;
    for(unsigned scenario=0;scenario<10;scenario++) {
      ScanHint x{}; x.saved=scenario==7 ? 0 : 6; x.arm();
      if (scenario!=8) x.scanDelay(0,100000,335);
      uint8_t copy[54];memcpy(copy,list,54);int32_t len=54;
      x.apply(copy,&len);x.markRequest(369);x.markResults(447);
      assert(x.firstChannels==(scenario==7 ? 13u : 1u));
      if (scenario!=3) x.markFound(scenario!=2,scenario==9 ? 4 : 0);
      if (scenario==1) x.cancel();
      if (scenario==4) x.markAssociation(448);
      int sec=1,us=scenario==5 ? 1 : 0;
      x.retryDelay(sec,us,scenario==6 ? 498 : 450);
      bool fast=scenario==0 || scenario==9;
      assert(sec==(fast ? 0 : 1) && us==(fast ? 100000 : scenario==5 ? 1 : 0));
      sec=1;us=0;x.retryDelay(sec,us,451);assert(sec==1 && us==0);
      assert(x.found(x.firstFound)==(scenario==2 ? -2 : scenario==3 ? -1 : scenario==9 ? 4 : 0));
      memcpy(copy,list,54);len=54;x.apply(copy,&len);
      assert(x.secondChannels==13 && len==54 && !memcmp(copy,list,54));
      x.markRequest(560);x.markResults(1300);x.markFound(true,3);x.markAssociation(1303);
      assert(x.secondRequest==560 && x.secondResults==1300 && x.secondAssociate==1303);
      assert(x.found(x.secondFound)==3);
      x.apply(copy,&len);x.markResults(1600);x.markFound(true,2);
      assert(x.secondResults==1300 && x.found(x.secondFound)==3);
    }
    for (unsigned scenario=0;scenario<10;scenario++) {
      ScanHint x{};x.saved=1;x.arm();x.scanDelay(0,100000,333);
      uint8_t copy[54];int32_t len;
      auto request=[&](unsigned tick) {
        memcpy(copy,list,54);len=54;x.apply(copy,&len,tick);x.markRequest(tick);
      };
      request(348);x.markResults(424);x.markFound(true,scenario%2);
      int sec=scenario%2,us=sec ? 0 : 100000;
      x.retryDelay(sec,us,425);
      if (scenario==2) x.cancel();
      if (scenario==3) x.markAssociation(430);
      request(scenario==4 ? 700 : scenario==5 ? 480 : 538);
      const bool short_scan=scenario<2 || scenario>5;
      if (short_scan) assert(len==50 && copy[46]==1 && copy[47]==1);
      else assert(len==54 && !memcmp(copy,list,54));
      x.markResults(615);x.markFound(scenario!=6,0);
      if (scenario==7) x.markAssociation(616);
      if (scenario==8) x.cancel();
      sec=1;us=0;x.retryDelay(sec,us,scenario==9 ? 680 : 617);
      assert(sec==(scenario<2 ? 0 : 1) && us==(scenario<2 ? 100000 : 0));
      request(735);assert(len==54 && x.thirdChannels==13 && !memcmp(copy,list,54));
      sec=1;us=0;x.retryDelay(sec,us,800);assert(sec==1 && !us);
      request(1800);assert(len==54 && !memcmp(copy,list,54));
    }
    puts("V22: one repeat, cancellation, stale events, association, full fallback and backoff passed");
    for(unsigned ch=0;ch<=14;ch++) {
      uint8_t copy[54];memcpy(copy,list,54);int32_t len=54;
      ScanHint h{};h.saved=ch;h.arm();h.apply(copy,&len);
      if (ch>=1 && ch<=13) {
        assert(len==50 && copy[44]==1 && copy[46]==ch && copy[47]==1);
        assert(copy[48]==(ch>=12) && copy[49]==(ch>=12 ? 7 : 0));
      } else assert(len==54 && !memcmp(copy,list,54));
      memcpy(copy,list,54);len=54;h.apply(copy,&len);
      assert(len==54 && !memcmp(copy,list,54) && h.count()==2);
    }
    for(int32_t len=0;len<54;len++) assert(!narrow_scan(list,len,11));
    int32_t len=54;list[45]=1;assert(!narrow_scan(list,len,11));list[45]=0;
    list[47]=10;assert(!narrow_scan(list,len,11));
    list[47]=12;assert(!narrow_scan(list,len,12));
  }
  if (argc>1) {
    scanHint().saved=11;
    recovery=std::string(argv[1])=="recovery";
    const bool fail=std::string(argv[1])=="reject";
    const bool timeout=std::string(argv[1])=="timeout";
    station_set_static_ip({0x9814A8C0u,0x0114A8C0u,0x00FFFFFFu,0,0});
    if (fail) fail_call=3;
    assert(station().begin("router","password",tick));
    const auto& b=bootTimes();
    if (recovery) {
      assert(!b.preload && !scanHint().pending && sequence=="ISAKR");
      link_status=1;station().poll(tick);
      assert(station().state()==NetworkState::Online && ready_calls==1 && !dhcp_calls);
      puts("Recovery: ordinary station path, static IP and no scan hint passed");return 0;
    }
    assert(scanHint().pending==(fail ? 0u : 11u));
    assert(b.preload==1 && sequence==(fail ? "IARSAKR" : "IAR"));
    if (timeout) {
      station().poll(b.scan+4999);assert(!b.fallback);
      station().poll(b.scan+5000);assert(b.fallback && b.retryJoin && sequence=="IARIDSAKR");
    }
    link_status=1;station().poll(tick);
    assert(station().state()==NetworkState::Online && ready_calls==1 && !dhcp_calls);
    assert(bool(b.fallback)==(fail || timeout));
    assert(!scanHint().pending && scanHint().connected==1);
    assert(station().stop());sequence.clear();
    assert(station().begin("router","password",tick) && sequence=="IDSAKR");
    return 0;
  }
  assert(station_stop()); // no radio call before initialization
  assert(sequence.empty());
  assert(station_start("router","password"));assert(sequence=="ISAKR");
  assert(!station_online() && dhcp_calls==0);
  assert(ready_calls==0);
  link_status=1;assert(!station_online() && dhcp_calls==1);
  assert(!station_online() && dhcp_calls==1); // no DHCP restart per poll
  assert(ready_calls==0); // association/discovery is not IP-ready
  iface.ip_addr.addr=123;iface.lease=true;assert(station_online());
  assert(ready_calls==1);assert(station_online() && ready_calls==1);
  const auto& b=bootTimes();
  assert(b.wifi==10 && b.firmwareStart==11 && b.firmwareEnd==12);
  assert(b.tcpStart==13 && b.tcpEnd==14 && b.ready==15 && b.mode==16);
  assert(b.iface==17 && b.security==18 && b.credentials==19);
  assert(b.scan==20 && b.link==21 && b.ip==22);
  // New credentials never inherit a previous lease, even for the same SSID.
  assert(station_start("router","wrong-pass"));assert(!station_online());
  assert(b.wifi==10 && b.ready==15 && b.credentials==19 && b.scan==20);
  assert(iface.ip_addr.addr==0 && !iface.lease);
  link_status=1;assert(!station_online());iface.ip_addr.addr=456;iface.lease=true;
  assert(station_online());link_status=0;assert(!station_online());
  assert(iface.ip_addr.addr==0 && !iface.link);
  sequence.clear();assert(station_start("open",""));assert(sequence=="IDSAR");
  assert(station_stop());assert(!station_online());
  // Valid static IPv4 binds immediately on link-up without running DHCP and configures DNS.
  StaticIpConfig static_cfg{0x9814A8C0u, 0x0114A8C0u, 0x00FFFFFFu, 0xC701A8C0u, 0x08080808u};
  station_set_static_ip(static_cfg);
  const int dhcp_before_static = dhcp_calls;
  const int ready_before_static = ready_calls;
  assert(station_start("router","password"));
  assert(!station_online() && dhcp_calls==dhcp_before_static && iface.ip_addr.addr==0);
  link_status=1;
  assert(station_online());
  assert(dhcp_calls==dhcp_before_static && !iface.lease);
  assert(ready_calls==ready_before_static+1);
  assert(iface.ip_addr.addr==static_cfg.ip && iface.netmask.addr==static_cfg.mask && iface.gw.addr==static_cfg.gateway);
  assert(station_dns_server(0)==static_cfg.dns1 && station_dns_server(1)==static_cfg.dns2);
  link_status=0;assert(!station_online() && iface.ip_addr.addr==0 && !iface.link);
  link_status=1;assert(station_online() && iface.ip_addr.addr==static_cfg.ip && dhcp_calls==dhcp_before_static);
  // Invalid static IPv4 (e.g. non-contiguous mask 255.0.255.0) is sanitized back to DHCP.
  station_set_static_ip({0x9814A8C0u, 0x0114A8C0u, 0x00FF00FFu, 0, 0});
  assert(station_start("router","password"));
  link_status=1;
  assert(!station_online() && dhcp_calls==dhcp_before_static+1);
  // Clearing static IP restores DHCP behavior.
  station_set_static_ip({});
  dns_servers[0]={0x01B2A8C0u}; dns_servers[1]={0u};
  // Every configuration error blocks success and can be cleaned up.
  for (int i=1;i<=6;++i) {
    calls=0;fail_call=i;assert(!station_start("router","password"));
    assert(!station_online());fail_call=0;assert(station_stop());
  }
  missing=true;assert(!station_start("router","password"));missing=false;
  mailbox_error=1;assert(!station_start("router","password"));mailbox_error=0;
  assert(station_start("router","password"));link_status=1;dhcp_error=-1;
  assert(!station_online() && !iface.link);dhcp_error=0;assert(!station_online() && iface.link);
  radio_mode=WIFI_MODE_AP_ONLY;sequence.clear();
  assert(station_stop() && sequence.empty()); // no unsupported disconnect in AP-only
  assert(station_start("trial","password"));
  assert(radio_mode==WIFI_MODE_REPEATER && sequence=="IMPDSAKR");
  radio_mode=WIFI_MODE_AP_ONLY;calls=0;fail_call=2;
  assert(!station_start("trial","password") && radio_mode==WIFI_MODE_AP_ONLY);
  fail_call=0;mode_query_error=true;
  assert(!station_start("trial","password") && !station_stop());
  mode_query_error=false;
  // SDK link-up is not proof that this owner has started a DHCP client.
  assert(station_start("router","password"));
  iface.link=true;link_status=1;
  const int before=dhcp_calls;
  assert(!station_online() && dhcp_calls==before+1);
  assert(!station_online() && dhcp_calls==before+1);
  link_status=0;assert(!station_online());
  iface.link=true;link_status=1;
  assert(!station_online() && dhcp_calls==before+2);
  // Failed AP restoration must never reload a default-named hotspot.
  radio_mode=WIFI_MODE_AP_ONLY;calls=0;fail_call=3;sequence.clear();
  assert(!station_start("trial","password") && sequence=="IMP");
  fail_call=0;
  assert(station_start("router","password"));link_status=1;
  assert(!station_online());iface.ip_addr.addr=789;iface.lease=true;
  const int notified=ready_calls;ready_result=-1;
  assert(!station_online() && ready_calls==notified+1);
  ready_result=0;assert(station_online() && ready_calls==notified+2);
  assert(station_online() && ready_calls==notified+2);
  assert(station_dns_server(0)==0x01B2A8C0u && station_dns_server(1)==0 && station_dns_server(2)==0);
  assert(sem_allocs==1);
  puts("SDK station: thread ownership, fresh leases, static IPv4 validation/DHCP fallback, DNS servers, WPA2/AES, failure paths passed");
}
