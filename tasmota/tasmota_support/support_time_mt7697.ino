// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef TASMOTA_PLATFORM_MT7697N
#include <platform/ntp.h>
#include <platform/boot_latency.h>
#include <platform/boot_times.h>

// All socket and RTC operations run on the Arduino task. DNS uses the SDK's
// bounded blocking lookup; waiting for a UDP reply never blocks the scheduler.
static struct {
  WiFiUDP udp;
  IPAddress address;
  uint8_t token[8];
  uint8_t server = 0;
  uint8_t failures = 0;
  uint32_t started = 0;
  uint32_t next = 0;
  bool pending = false;
} NativeNtp;

// The BSP's WiFiUDP::remotePort() returns sockaddr_in.sin_port unconverted, i.e.
// in network byte order (123 reads as 0x7b00 on this little-endian core).
uint16_t NativeUdpPortFromWire(uint16_t wire) {
  return uint16_t(wire >> 8 | wire << 8);
}

uint32_t NativeNtpRetryDelay(void) {
  // RtcSecond() increments Rtc.utc_time from 0 even before any NTP sync, so
  // check against the valid-epoch threshold (2016-01-01), not != 0.
  if (Rtc.utc_time > mt7697::kNtpMinValidEpoch) { return 60000; }
  static const uint32_t backoff[] = {2000, 5000, 15000, 60000};
  const uint32_t delay_ms = backoff[NativeNtp.failures < 4 ? NativeNtp.failures : 3];
  if (NativeNtp.failures < 3) { ++NativeNtp.failures; }
  return delay_ms;
}

void NativeNtpClose(uint32_t delay_ms) {
  if (!mt7697::latency().parsed || !mt7697::latency().arrival()) mt7697::latency().cancel();
  NativeNtp.udp.stop();
  NativeNtp.pending = false;
  NativeNtp.next = millis() + delay_ms;
}

bool NativeBootNtpPending(void) {
  return NativeNtp.pending && !mt7697::bootTimes().sync &&
         uint32_t(millis()-NativeNtp.started)<500;
}

void WifiPollNtp(void) {
  if (TasmotaGlobal.global_state.network_down || Rtc.user_time_entry) {
    if (NativeNtp.pending) { NativeNtpClose(0); }
    if (Rtc.utc_time <= mt7697::kNtpMinValidEpoch) { NativeNtp.next = millis(); }
    NativeNtp.failures = 0;
    return;
  }
  if (NativeNtp.pending) {
    if (!mt7697::bootTimes().sync) mt7697::latency().poll(millis());
    if (uint32_t(millis() - NativeNtp.started) >= 5000) {
      NativeNtpClose(NativeNtpRetryDelay());
      return;
    }
    // One datagram per loop bounds work even when unsolicited traffic arrives.
    int size = NativeNtp.udp.parsePacket();
    if (size >= 48 && NativeNtp.udp.remoteIP() == NativeNtp.address &&
        NativeUdpPortFromWire(NativeNtp.udp.remotePort()) == 123) {
      uint8_t packet[48];
      uint32_t seconds, nanos;
      if (NativeNtp.udp.read(packet, sizeof(packet)) == sizeof(packet) &&
          mt7697::ntp_decode(packet, sizeof(packet), NativeNtp.token, seconds, nanos)) {
        NativeNtp.failures = 0;
        auto& detail=mt7697::latency();
        if (!detail.parsed) detail.parsed=millis();
        NativeNtpClose(3600000);
        if (!detail.closed) detail.closed=millis();
        Rtc.utc_time = seconds;
        Rtc.nanos = nanos;
        auto& timing=mt7697::bootTimes();
        timing.mark(timing.reply,millis());
        RtcSync("NTP");
        timing.mark(timing.sync,millis());
      }
    }
    return;
  }
  if (!TasmotaGlobal.ntp_force_sync && int32_t(millis() - NativeNtp.next) < 0) {
    return;
  }
  TasmotaGlobal.ntp_force_sync = false;
  const char* server = nullptr;
  for (unsigned i = 0; i < MAX_NTP_SERVERS; ++i) {
    server = SettingsText(SET_NTPSERVER1 + NativeNtp.server);
    NativeNtp.server = (NativeNtp.server + 1) % MAX_NTP_SERVERS;
    if (server[0]) { break; }
  }
  if (!server || !server[0] || !WifiHostByName(server, NativeNtp.address)) {
    NativeNtp.next = millis() + NativeNtpRetryDelay();
    return;
  }
  uint8_t packet[48] = {};
  packet[0] = 0x23;  // Version 4, client mode, clock not yet synchronized.
  packet[2] = 6;
  // Correlate replies, including before a wall clock exists. This is not
  // authentication; the native target currently uses ordinary unicast SNTP.
  for (unsigned i = 0; i < sizeof(NativeNtp.token); ++i) {
    NativeNtp.token[i] = random(1, 256);
  }
  memcpy(packet + 40, NativeNtp.token, sizeof(NativeNtp.token));
  if (!mt7697::bootTimes().sync) mt7697::latency().arm(NativeNtp.token);
  if (!NativeNtp.udp.begin(0) ||
      !NativeNtp.udp.beginPacket(NativeNtp.address, 123) ||
      NativeNtp.udp.write(packet, sizeof(packet)) != sizeof(packet) ||
      !NativeNtp.udp.endPacket()) {
    NativeNtpClose(NativeNtpRetryDelay());
    return;
  }
  NativeNtp.started = millis();
  auto& timing=mt7697::bootTimes();
  if (!timing.sync) {++timing.sends;mt7697::latency().begin(NativeNtp.started);}
  timing.mark(timing.sent,NativeNtp.started);
  NativeNtp.pending = true;
}
#endif
