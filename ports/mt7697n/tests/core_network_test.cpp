// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdint>
#include <cassert>
#include <cstdio>
#define PROGMEM
#define PSTR(x) x
#define TASMOTA_PLATFORM_MT7697N
#define USE_WEBSERVER
#include "include/tasmota.h"
#include "language/en_GB.h"
#include "include/tasmota_template.h"
#include "include/tasmota_types.h"
#include "../platform/network.h"

TSettings settings{};
TSettings* Settings = &settings;
struct {
  unsigned save_data_counter=0;
  struct { bool wifi_down = true, network_down = true; } global_state;
  struct { bool wifi_connected = false, wifi_disconnected = false; } rules_flag;
} TasmotaGlobal;
struct { uint16_t link_count = 0; uint32_t downtime = 0, last_event = 0; uint8_t status = 0; } Wifi;
uint32_t now = 0;
int errors = 0;
bool configured = true, bssid_set = false;
void AddLog(int level, const char*, ...) { if (level == LOG_LEVEL_ERROR) { ++errors; } }
uint32_t millis() { return now; }
uint32_t UpTime() { return now / 1000; }
const char* SettingsText(uint32_t index) {
  if (index == SET_STASSID1) { return configured ? "lamp-network" : ""; }
  if (index == SET_STAPWD1) { return "password"; }
  if (index == SET_APBSSID1) { return bssid_set ? "00:11:22:33:44:55" : ""; }
  return "";
}
struct Driver : mt7697::NetworkDriver {
  bool connected = false, stops_ok = true;
  int starts = 0;
  bool start(const char*, const char*) override { ++starts; return true; }
  bool stop() override { connected = false; return stops_ok; }
  bool online() override { return connected; }
} driver;
namespace mt7697 {
Network native_network(driver);
Network& station() { return native_network; }
}

bool manager_active=false;
unsigned manager_starts=0;
void NativeWifiManagerStop() {manager_active=false;}
bool NativeWifiManagerActive() {return manager_active;}
void NativeWifiManagerPoll() {}
bool NativeWifiRegisterFailureHandler() {return true;}
void WifiManagerBegin(bool) {manager_active=true;++manager_starts;}
bool WifiHasIP() {return driver.connected;}
struct {
  uint32_t gateway = 0x01B2A8C0, mask = 0x00FFFFFF;
  uint32_t gatewayIP() { return gateway; }
  uint32_t subnetMask() { return mask; }
} WiFi;
uint32_t dns_servers[2] = {0x01B2A8C0, 0};
#include "tasmota_support/support_wifi_mt7697.ino"
namespace mt7697 {
StaticIpConfig configured_static_ip{};
uint32_t station_dns_server(uint8_t index) { return dns_servers[index]; }
void station_set_static_ip(const StaticIpConfig& config) { configured_static_ip = config; }
}

int main() {
  WifiConnect();
  assert(driver.starts == 0);  // Disabled setting is respected.
  Settings->flag4.network_wifi = true;
  configured = false;
  WifiConnect();
  assert(driver.starts == 0);
  assert(manager_active && manager_starts==1 && WifiState()==WIFI_MANAGER);
  configured = true;
  // Invalid static IPv4 configurations log an error and fall back to DHCP so the lamp stays reachable.
  const mt7697::StaticIpConfig invalid_configs[] = {
      {0x9814A8C0u, 0x0114A8C0u, 0x00000000u, 0, 0},          // empty mask
      {0x9814A8C0u, 0x0114A8C0u, 0x00FF00FFu, 0, 0},          // non-contiguous mask 255.0.255.0
      {0x9814A8C0u, 0x0114A8C0u, 0xFEFFFFFFu, 0, 0},          // /31 mask
      {0x9814A8C0u, 0x0114A8C0u, 0xFFFFFFFFu, 0, 0},          // /32 mask
      {0x0014A8C0u, 0x0114A8C0u, 0x00FFFFFFu, 0, 0},          // subnet network address .0
      {0xFF14A8C0u, 0x0114A8C0u, 0x00FFFFFFu, 0, 0},          // subnet broadcast .255
      {0x0100007Fu, 0x00000000u, 0x000000FFu, 0, 0},          // loopback 127.0.0.1
      {0x010000E0u, 0x00000000u, 0x00FFFFFFu, 0, 0},          // multicast 224.0.0.1
      {0x9814A8C0u, 0x0101A8C0u, 0x00FFFFFFu, 0, 0},          // gateway in wrong subnet (192.168.1.1)
      {0x9814A8C0u, 0x9814A8C0u, 0x00FFFFFFu, 0, 0},          // gateway equals host IP
      {0x9814A8C0u, 0x0114A8C0u, 0x00FFFFFFu, 0x010000E0u, 0}, // multicast DNS1
      {0x9814A8C0u, 0x0114A8C0u, 0x00FFFFFFu, 0, 0x0100007Fu}, // loopback DNS2
  };
  for (const auto& cfg : invalid_configs) {
    const int before_errors = errors;
    const int before_starts = driver.starts;
    Settings->ipv4_address[0] = cfg.ip;
    Settings->ipv4_address[1] = cfg.gateway;
    Settings->ipv4_address[2] = cfg.mask;
    Settings->ipv4_address[3] = cfg.dns1;
    Settings->ipv4_address[4] = cfg.dns2;
    WifiConnect();
    assert(errors == before_errors + 1);
    assert(driver.starts == before_starts + 1);
    assert(mt7697::configured_static_ip.ip == 0);
    assert(NativeWifiConnecting());
  }
  // Valid static IPv4 (including gateway==0 and off-subnet DNS like 192.168.1.199) connects statically.
  Settings->ipv4_address[0] = 0x9814A8C0u;
  Settings->ipv4_address[1] = 0x00000000u;
  Settings->ipv4_address[2] = 0x00FFFFFFu;
  Settings->ipv4_address[3] = 0xC701A8C0u;
  Settings->ipv4_address[4] = 0x00000000u;
  const int errors_before_valid = errors;
  WifiConnect();
  assert(errors == errors_before_valid && mt7697::configured_static_ip.ip == 0x9814A8C0u);
  // Valid static IPv4 with gateway + DNS1/DNS2 passes exact settings and preserves Settings.
  Settings->ipv4_address[1] = 0x0114A8C0u;
  Settings->ipv4_address[2] = 0x00FFFFFFu;
  Settings->ipv4_address[3] = 0xC701A8C0u;
  Settings->ipv4_address[4] = 0x08080808u;
  WifiConnect();
  assert(errors == errors_before_valid);
  assert(mt7697::configured_static_ip.ip == 0x9814A8C0u);
  assert(mt7697::configured_static_ip.gateway == 0x0114A8C0u);
  assert(mt7697::configured_static_ip.mask == 0x00FFFFFFu);
  assert(mt7697::configured_static_ip.dns1 == 0xC701A8C0u);
  assert(mt7697::configured_static_ip.dns2 == 0x08080808u);
  assert(NativeWifiConnecting());
  // Fast poll brings station online immediately without waiting for 1 Hz WifiCheck.
  mt7697::scanHint().connected=11; Settings->save_data=1;
  now = 1000;
  driver.connected = true;
  NativeWifiFastPoll();
  assert(!NativeWifiConnecting() && Wifi.status == WL_CONNECTED && !TasmotaGlobal.global_state.network_down);
  assert(Settings->wifi_channel==11 && TasmotaGlobal.save_data_counter==2);
  // Static IP settings must not be overwritten by WiFi.gatewayIP()/DHCP mirror.
  assert(Settings->ipv4_address[1] == 0x0114A8C0u && Settings->ipv4_address[4] == 0x08080808u);
  WifiShutdown(false);
  assert(mt7697::configured_static_ip.ip == 0 && !NativeWifiConnecting());
  // Reset back to DHCP for the rest of the lifecycle checks.
  for (uint32_t& addr : Settings->ipv4_address) { addr = 0; }
  Wifi.link_count = 0;
  Wifi.downtime = 0;
  Wifi.last_event = 0;
  now = 0;
  driver.starts = 0;
  errors = 0;
  bssid_set = true;
  WifiConnect();
  assert(driver.starts == 0 && errors == 1);
  bssid_set = false;
  WifiConnect();
  assert(driver.starts == 1 && WifiState() == -1 && NativeWifiConnecting());
  now = 5000;
  driver.connected = true;
  WifiCheck(WIFI_RESTART);
  assert(WifiState() == WIFI_RESTART && Wifi.status == WL_CONNECTED && !NativeWifiConnecting());
  assert(!TasmotaGlobal.global_state.network_down && Wifi.link_count == 1 && Wifi.downtime == 5);
  assert(TasmotaGlobal.rules_flag.wifi_connected);
  // The DHCP lease is mirrored into the settings shown by Status 5.
  assert(Settings->ipv4_address[0] == 0);
  assert(Settings->ipv4_address[1] == 0x01B2A8C0 && Settings->ipv4_address[2] == 0x00FFFFFF);
  assert(Settings->ipv4_address[3] == 0x01B2A8C0 && Settings->ipv4_address[4] == 0);
  WiFi.gateway = 0xFEB2A8C0;
  WifiCheck(WIFI_RESTART);
  assert(Settings->ipv4_address[1] == 0x01B2A8C0);  // Only refreshed on (re)connect.
  assert(Wifi.link_count == 1);  // No repeated connection event.
  now = 6000;
  driver.connected = false;
  WifiCheck(WIFI_RESTART);
  assert(TasmotaGlobal.global_state.network_down && TasmotaGlobal.rules_flag.wifi_disconnected);
  now = 7000;
  WifiCheck(WIFI_RESTART);
  assert(driver.starts == 2);
  now = 12000;
  driver.connected = true;
  WifiCheck(WIFI_RESTART);
  assert(WifiLinkCount() == 2 && Wifi.downtime == 11);
  assert(Settings->ipv4_address[1] == 0xFEB2A8C0);  // New lease after reconnect.
  const int prior_errors=errors;
  WifiCheck(WIFI_MANAGER);
  assert(manager_active && manager_starts==2 && errors==prior_errors);
  WifiCheck(WIFI_MANAGER);
  assert(manager_starts==2);
  Settings->flag4.network_wifi = false;
  WifiCheck(WIFI_RESTART);
  assert(mt7697::station().state() == mt7697::NetworkState::Disabled);
  assert(TasmotaGlobal.global_state.network_down);
  Settings->flag4.network_wifi = true;
  WifiEnable();
  const unsigned previous_managers=manager_starts;
  now+=30000;
  WifiCheck(WIFI_RETRY);
  assert(manager_active && manager_starts==previous_managers+1);
  assert(mt7697::station().state()==mt7697::NetworkState::Disabled);
  WifiEnable();
  driver.stops_ok = false;
  WifiDisable();
  assert(mt7697::station().state() == mt7697::NetworkState::Fault);
  assert(WifiState() == -1);
  assert(WifiGetRssiAsQuality(-101) == 0 && WifiGetRssiAsQuality(-75) == 50);
  puts("Core network tests passed: native lifecycle, fast poll, static IPv4, Tasmota flags/events, downtime, DHCP lease mirror, unsupported settings and stop failure.");
}
