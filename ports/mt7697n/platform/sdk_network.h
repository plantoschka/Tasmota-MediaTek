// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "network.h"

namespace mt7697 {
struct StaticIpConfig {
  uint32_t ip = 0;
  uint32_t gateway = 0;
  uint32_t mask = 0;
  uint32_t dns1 = 0;
  uint32_t dns2 = 0;
};
inline uint32_t ipv4_to_host(uint32_t network_order) {
  return ((network_order & 0x000000FFu) << 24) |
         ((network_order & 0x0000FF00u) << 8) |
         ((network_order & 0x00FF0000u) >> 8) |
         ((network_order & 0xFF000000u) >> 24);
}
inline bool ipv4_unicast_host(uint32_t host_order) {
  const uint8_t first = static_cast<uint8_t>(host_order >> 24);
  return first != 0 && first != 127 && first < 224;
}
inline bool static_ip_valid(const StaticIpConfig& config) {
  if (config.ip == 0) { return false; }
  const uint32_t mask = ipv4_to_host(config.mask);
  // Require a contiguous /1../30 netmask so network, broadcast and host bits exist.
  if (mask == 0 || mask > 0xFFFFFFFCu) { return false; }
  const uint32_t host_mask = ~mask;
  if ((host_mask & (host_mask + 1u)) != 0) { return false; }
  const uint32_t ip = ipv4_to_host(config.ip);
  if (!ipv4_unicast_host(ip)) { return false; }
  const uint32_t host = ip & host_mask;
  if (host == 0 || host == host_mask) { return false; }
  if (config.gateway != 0) {
    const uint32_t gw = ipv4_to_host(config.gateway);
    if (!ipv4_unicast_host(gw) || (gw & mask) != (ip & mask) || gw == ip) {
      return false;
    }
    const uint32_t gw_host = gw & host_mask;
    if (gw_host == 0 || gw_host == host_mask) { return false; }
  }
  if (config.dns1 != 0 && !ipv4_unicast_host(ipv4_to_host(config.dns1))) { return false; }
  if (config.dns2 != 0 && !ipv4_unicast_host(ipv4_to_host(config.dns2))) { return false; }
  return true;
}
void station_set_static_ip(const StaticIpConfig& config);
bool station_start(const char* ssid, const char* password);
bool station_stop();
bool station_online();
// DHCP/static DNS server in network byte order, 0 when unset.
uint32_t station_dns_server(uint8_t index);
class SdkNetworkDriver final : public NetworkDriver {
 public:
  bool start(const char* ssid, const char* password) override;
  bool stop() override;
  bool online() override;
  bool retry_normal(uint32_t now) override;
};
}
