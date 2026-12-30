// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdk_network.h"
#include "boot_times.h"
#include "boot_guard.h"
#include "scan_hint.h"
#include "join_timing.h"
extern "C" uint32_t variant_millis();
#include "wifi_startup.h"
#ifdef MT7697_NETWORK_TRACE
#include "rx_trace.h"
#endif
#include <variant.h>
#include <string.h>
extern "C" {
#include <wifi_api.h>
#include <wifi_private_api.h>
#include <ethernetif.h>
#include <lwip/netif.h>
#include <lwip/dhcp.h>
#include <lwip/tcpip.h>
#include <lwip/sys.h>
#include <lwip/dns.h>
}

// Observe synchronous SDK calls from the Arduino task, preserving arguments
// and return codes. No logging, blocking or access to the radio event callback.
extern "C" {
int32_t __real_connsys_util_firmware_download(void);
int32_t __wrap_connsys_util_firmware_download(void) {
  auto& b=mt7697::bootTimes();
  b.mark(b.firmwareStart,variant_millis());
  const int32_t result=__real_connsys_util_firmware_download();
  b.mark(b.firmwareEnd,variant_millis());
  return result;
}
void __real_lwip_tcpip_init(lwip_tcpip_config_t*,uint8_t);
void __wrap_lwip_tcpip_init(lwip_tcpip_config_t* config,uint8_t mode) {
  auto& b=mt7697::bootTimes();
  b.mark(b.tcpStart,variant_millis());
  __real_lwip_tcpip_init(config,mode);
  b.mark(b.tcpEnd,variant_millis());
}
}
namespace mt7697 {
namespace {
SdkNetworkDriver station_driver;
Network station_network(station_driver);
bool started = false;
bool first_attempt=true,preload_pending=false;
uint32_t preload_since=0;
bool ip_ready_notified = false;
StaticIpConfig configured_static_ip{};
// Owned by the TCP/IP task, independently of the SDK's netif link flag.
bool dhcp_running = false;
bool static_bound = false;

// Main-task requests are serialized through the TCP/IP mailbox. No Arduino
// station callbacks are registered: their AP/STA event handling is ambiguous.
struct Request {
  bool link;
  bool reset;
  bool online;
  bool ok;
  StaticIpConfig static_ip;
  sys_sem_t* done;
#ifdef MT7697_NETWORK_TRACE
  unsigned dhcp_state; unsigned dhcp_tries;
#endif
};
void update_interface(void* argument) {
  auto& request = *static_cast<Request*>(argument);
  netif* sta = netif_find_by_type(NETIF_TYPE_STA);
  request.ok = sta != nullptr;
  if (sta) {
    if (request.reset || !request.link) {
      dhcp_stop(sta);
      dhcp_running = false;
      static_bound = false;
      netif_set_link_down(sta);
      netif_set_addr(sta, IP4_ADDR_ANY, IP4_ADDR_ANY, IP4_ADDR_ANY);
    } else if (request.static_ip.ip != 0) {
      if (!static_bound) {
        if (dhcp_running) {
          dhcp_stop(sta);
          dhcp_running = false;
        }
        ip_addr_t ip{}, mask{}, gw{}, dns1{}, dns2{};
        ip.addr = request.static_ip.ip;
        mask.addr = request.static_ip.mask;
        gw.addr = request.static_ip.gateway;
        dns1.addr = request.static_ip.dns1;
        dns2.addr = request.static_ip.dns2;
        netif_set_addr(sta, &ip, &mask, &gw);
        dns_setserver(0, &dns1);
        dns_setserver(1, &dns2);
        netif_set_up(sta);
        netif_set_link_up(sta);
#if defined(__arm__)
        watchGateway(sta);
#endif
        static_bound = true;
      }
    } else if (!dhcp_running) {
      static_bound = false;
      netif_set_up(sta);
      netif_set_link_up(sta);
      const int result = dhcp_start(sta);
#ifdef MT7697_NETWORK_TRACE
      network_trace_printf("NET: station DHCP start result=%d\n",result);
#endif
      request.ok = result == ERR_OK;
      dhcp_running = request.ok;
      if (!request.ok) netif_set_link_down(sta);
    }
#ifdef MT7697_NETWORK_TRACE
    request.dhcp_state = sta->dhcp ? sta->dhcp->state : 0;
    request.dhcp_tries = sta->dhcp ? sta->dhcp->tries : 0;
#endif
    const bool bound = request.static_ip.ip != 0 ? static_bound : dhcp_supplied_address(sta);
    request.online = request.link && !request.reset && request.ok &&
        bound && !ip4_addr_isany_val(sta->ip_addr);
    // The directly connected AP subnet retains its route; external traffic
    // uses the station only after DHCP or static IP establishes its gateway.
    if (request.online) netif_set_default(sta);
  }
  sys_sem_signal(request.done);
}
bool interface_request(bool link, bool reset, bool* online = nullptr) {
  static bool sem_ready = false;
  static sys_sem_t done_sem;
  if (!sem_ready) {
    if (sys_sem_new(&done_sem, 0) != ERR_OK) return false;
    sem_ready = true;
  }
  Request request{};
  request.link = link;
  request.reset = reset;
  request.static_ip = configured_static_ip;
  request.done = &done_sem;
  if (tcpip_callback(update_interface, &request) != ERR_OK) {
    return false;
  }
  sys_arch_sem_wait(&done_sem, 0);
#ifdef MT7697_NETWORK_TRACE
  static unsigned last_state = ~0u, last_tries = ~0u;
  if (request.dhcp_state != last_state || request.dhcp_tries != last_tries) {
    network_trace_printf("NET: station link=%u DHCP state=%u tries=%u lease=%u\n",
        unsigned(link),request.dhcp_state,request.dhcp_tries,unsigned(request.online));
    last_state=request.dhcp_state;last_tries=request.dhcp_tries;
    report_network_rx();
    if (link) {
      uint8_t bssid[6],channel;
      uint32_t filter;
      const int br=wifi_config_get_bssid(bssid);
      const int cr=wifi_config_get_channel(WIFI_PORT_STA,&channel);
      const int fr=wifi_config_get_rx_filter(&filter);
      if (br>=0 && cr>=0 && fr>=0)
        network_trace_printf("NET: BSSID=%02X:%02X:%02X:%02X:%02X:%02X channel=%u RX filter=%08lX\n",
            bssid[0],bssid[1],bssid[2],bssid[3],bssid[4],bssid[5],channel,
            static_cast<unsigned long>(filter));
      else network_trace_printf("NET: radio diagnostic errors bssid=%d channel=%d filter=%d\n",br,cr,fr);
    }
  }
#endif
  if (online) *online = request.online;
  return request.ok;
}
}
Network& station() { return station_network; }
void station_set_static_ip(const StaticIpConfig& config) {
  configured_static_ip = static_ip_valid(config) ? config : StaticIpConfig{};
}

bool station_start(const char* ssid, const char* password) {
  BootTimes::mark(bootTimes().wifi,variant_millis());
  const bool initialized = wifi_ready();
  started = false;
  ip_ready_notified = false;
  scanHint().cancel();
  const bool try_preload=!recovery_mode() && first_attempt && !initialized && configured_static_ip.ip && password[0];
  first_attempt=false;
  preload_pending=false;
  if (try_preload) stage_station(ssid,password);
  init_global_connsys();
  const bool preloaded=try_preload && finish_station_stage();
  auto& b=bootTimes();
  b.mark(b.ready,variant_millis());
  // The Arduino BSP initializes this to STATIC. That makes the supplicant
  // release radio acquisition privilege before DHCP has received its offer.
  // Keep the driver in DHCP mode and signal IP-ready only after a bound lease
  // or static IP configuration is active.
  if (wifi_config_set_ip_mode(STA_IP_MODE_DHCP) < 0) return false;
  uint8_t mode = WIFI_MODE_STA_ONLY;
  if (wifi_config_get_opmode(&mode) < 0) return false;
  b.mark(b.mode,variant_millis());
  // Preserve the setup AP while explicitly testing new station credentials.
  // Outside a trial the manager uses AP-only, with no station scan retries.
  if (mode == WIFI_MODE_AP_ONLY &&
      (wifi_config_set_opmode(WIFI_MODE_REPEATER) < 0 ||
       !apply_setup_ap())) return false;
  // Disconnect the station without cycling the shared radio. In this SDK the
  // disconnect implementation explicitly handles modes 1 and 3; set_radio
  // rejects mode 3. A fresh initialization has no association to disconnect.
  if ((initialized && wifi_connection_disconnect_ap() < 0) ||
      !interface_request(false, true)) return false;
  b.mark(b.iface,variant_millis());
  if (preloaded && mode==WIFI_MODE_STA_ONLY) {
    b.preload=1;
    if (wifi_config_set_security_mode(WIFI_PORT_STA,WIFI_AUTH_MODE_WPA2_PSK,
                                     WIFI_ENCRYPT_TYPE_AES_ENABLED)>=0) {
      b.mark(b.security,variant_millis());
      scanHint().arm();
      if (wifi_config_reload_setting()>=0) {
        preload_since=variant_millis();
        b.mark(b.scan,preload_since);
        preload_pending=true;
        started=true;
        return true;
      }
    }
    scanHint().cancel();
    b.mark(b.fallback,variant_millis());
  }
  const bool secured = password[0] != '\0';
  if (wifi_config_set_ssid(WIFI_PORT_STA,
          reinterpret_cast<uint8_t*>(const_cast<char*>(ssid)), strlen(ssid)) < 0 ||
      wifi_config_set_security_mode(WIFI_PORT_STA,
          secured ? WIFI_AUTH_MODE_WPA2_PSK : WIFI_AUTH_MODE_OPEN,
          secured ? WIFI_ENCRYPT_TYPE_AES_ENABLED : WIFI_ENCRYPT_TYPE_WEP_DISABLED) < 0) return false;
  b.mark(b.security,variant_millis());
  if (secured && wifi_config_set_wpa_psk_key(WIFI_PORT_STA,
          reinterpret_cast<uint8_t*>(const_cast<char*>(password)), strlen(password)) < 0) return false;
  b.mark(b.credentials,variant_millis());
  if (wifi_config_reload_setting() < 0) return false;
  const uint32_t issued=variant_millis();
  b.mark(b.scan,issued);
  if (b.fallback) b.mark(b.retryJoin,issued);
  started = true;
  return true;
}
bool station_stop() {
  scanHint().cancel();
  preload_pending=false;
  started = false;
  ip_ready_notified = false;
  if (!wifi_ready()) return true;
  uint8_t mode = WIFI_MODE_STA_ONLY;
  if (wifi_config_get_opmode(&mode) < 0) return false;
  const bool disconnected = mode == WIFI_MODE_AP_ONLY ||
      wifi_connection_disconnect_ap() >= 0;
  return interface_request(false, true) && disconnected;
}
bool station_online() {
  if (!started) return false;
  uint8_t link = 0;
  const bool connected = wifi_connection_get_link_status(&link) >= 0 &&
      link == WIFI_STATUS_LINK_CONNECTED;
  if (connected && !bootTimes().link) bootTimes().link=variant_millis();
  bool online = false;
  if (!interface_request(connected, false, &online) || !online) {
    ip_ready_notified = false;
    return false;
  }
  if (!ip_ready_notified) {
    const int result = wifi_connection_inform_ip_ready();
#ifdef MT7697_NETWORK_TRACE
    network_trace_printf("NET: station lease bound, radio IP-ready result=%d\n",result);
#endif
    if (result < 0) return false;
    BootTimes::mark(bootTimes().ip,variant_millis());
    preload_pending=false;
    scanHint().cancel();
    uint8_t ch=0;
    scanHint().connected=(wifi_config_get_channel(WIFI_PORT_STA,&ch)>=0 && ch>=1 && ch<=13) ? ch : 0;
    ip_ready_notified = true;
  }
  return true;
}
uint32_t station_dns_server(uint8_t index) {
  if (index >= DNS_MAX_SERVERS) return 0;
  const ip_addr_t server = dns_getserver(index);
  return ip_addr_get_ip4_u32(&server);
}
bool SdkNetworkDriver::start(const char* ssid, const char* password) {
  return station_start(ssid, password);
}
bool SdkNetworkDriver::stop() { return station_stop(); }
bool SdkNetworkDriver::retry_normal(uint32_t now) {
  if (!preload_pending || uint32_t(now-preload_since)<5000) return false;
  preload_pending=false;
  BootTimes::mark(bootTimes().fallback,now);
  return true;
}
bool SdkNetworkDriver::online() { return station_online(); }
}
