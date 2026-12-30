// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
namespace mt7697 {
// Single owner: the Arduino task. One record per boot, never persisted.
// Zero means no observation yet. Retain the first event across reconnects.
struct BootTimes {
  uint32_t wifi, scan, link, ip, sent, reply, sync, firstDay, firstNight, decision, settled;
  uint32_t sends;
  uint32_t sdkStart, firmwareStart, firmwareEnd, sdkEnd, tcpStart, tcpEnd;
  uint32_t ready, mode, iface, security, credentials;
  uint32_t preload, fallback, retryJoin;
  static void mark(uint32_t& slot, uint32_t tick) { if (!slot) slot=tick; }
};
inline BootTimes& bootTimes() {
  static BootTimes record{};
  return record;
}
}
