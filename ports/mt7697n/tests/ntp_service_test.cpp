// Exercise the production main-loop service without sockets or a wall clock.
#include <platform/ntp.h>
#include <assert.h>
#include <stdio.h>
#include <vector>

#define TASMOTA_PLATFORM_MT7697N
#define MAX_NTP_SERVERS 3
#define SET_NTPSERVER1 0
using IPAddress = uint32_t;
static uint32_t now = 100;
uint32_t millis() { return now; }
long random(long low, long) { return low; }
static bool dns_ok = true;
static unsigned dns_calls;
const char* SettingsText(unsigned i) {
  static const char* servers[] = {"first", "", "third"};
  return servers[i];
}
bool WifiHostByName(const char*, IPAddress& address) {
  ++dns_calls; address = 42; return dns_ok;
}
struct {
  struct { bool network_down = false; } global_state;
  bool ntp_force_sync = false;
} TasmotaGlobal;
struct { bool user_time_entry = false; uint32_t utc_time = 0, nanos = 0; } Rtc;
static unsigned syncs;
void RtcSync(const char*) { ++syncs; }
class WiFiUDP {
 public:
  bool begin_ok = true, packet_ok = true, send_ok = true, write_ok = true;
  bool open = false;
  unsigned closes = 0, sends = 0;
  IPAddress source = 42;
  unsigned port = 123;
  std::vector<uint8_t> rx, tx;
  int begin(unsigned) { open = begin_ok; return begin_ok; }
  int beginPacket(IPAddress, unsigned) { tx.clear(); return packet_ok; }
  size_t write(const uint8_t* data, size_t size) {
    tx.assign(data, data + size); return write_ok ? size : 0;
  }
  int endPacket() { ++sends; return send_ok; }
  void stop() { ++closes; open = false; rx.clear(); }
  int parsePacket() { return rx.size(); }
  IPAddress remoteIP() { return source; }
  // Like the BSP: sin_port without ntohs (network byte order).
  unsigned remotePort() { return uint16_t(port >> 8 | port << 8); }
  size_t read(uint8_t* data, size_t size) {
    assert(size <= rx.size()); memcpy(data, rx.data(), size); rx.clear(); return size;
  }
};
#include "../../../tasmota/tasmota_support/support_time_mt7697.ino"

static void reset() {
  NativeNtp = {};
  TasmotaGlobal = {};
  Rtc = {};
  syncs = dns_calls = 0;
  dns_ok = true;
  now = 100;
}
static void reply() {
  auto& packet = NativeNtp.udp.rx;
  packet.assign(48, 0);
  packet[0] = 0x24; packet[1] = 1;
  memcpy(packet.data() + 24, NativeNtp.token, 8);
  uint32_t value = 1700000000UL + 2208988800UL;
  for (int i = 43; i >= 40; --i) { packet[i] = value; value >>= 8; }
}
int main() {
  mt7697::BootLatency d{};
  uint8_t packet[40]={}; packet[1]=123;packet[8]=0x24;packet[39]=7;
  d.arm(packet+32);d.begin(100);d.observe(packet,39,101);
  packet[1]=53;d.observe(packet,40,102);packet[1]=123;
  packet[39]=8;d.observe(packet,40,103);assert(!d.arrival());
  packet[39]=7;d.observe(packet,40,104);d.observe(packet,40,106);
  d.poll(105);d.poll(1105);d.scheduler(106,1104);
  assert(d.arrival()==104 && d.maxGap==1000 && d.gapStart==105 && d.schedMax==998);
  d.cancel();d.observe(packet,40,2000);assert(d.load()==0);
  d.begin(UINT32_MAX-2);d.poll(4);assert(d.maxGap==7 && d.polls==1);
  reset();
  TasmotaGlobal.global_state.network_down = true;
  WifiPollNtp(); assert(!dns_calls);
  TasmotaGlobal.global_state.network_down = false;
  Rtc.user_time_entry = true;
  WifiPollNtp(); assert(!dns_calls);
  Rtc.user_time_entry = false;
  WifiPollNtp();
  assert(NativeNtp.pending && NativeNtp.udp.open && NativeNtp.udp.sends == 1);
  assert(NativeNtp.udp.tx.size() == 48 && NativeNtp.udp.tx[0] == 0x23);
  assert(NativeBootNtpPending() && mt7697::bootTimes().sent==100);
  now+=5;
  reply(); NativeNtp.udp.source = 99;
  WifiPollNtp(); assert(!syncs && NativeNtp.pending);
  NativeNtp.udp.source = 42; NativeNtp.udp.port = 80;
  WifiPollNtp(); assert(!syncs);
  NativeNtp.udp.port = 123; NativeNtp.udp.rx[24] ^= 1;
  WifiPollNtp(); assert(!syncs);
  reply(); WifiPollNtp();
  assert(syncs == 1 && Rtc.utc_time == 1700000000UL);
  assert(!NativeNtp.pending && !NativeNtp.udp.open);
  assert(mt7697::bootTimes().reply==105 && mt7697::bootTimes().sync==105);
  assert(!NativeBootNtpPending() && mt7697::bootTimes().sends==1);
  now += 3599999;
  WifiPollNtp(); assert(NativeNtp.udp.sends == 1);
  now++;
  WifiPollNtp(); assert(NativeNtp.udp.sends == 2 && NativeNtp.server == 0);
  TasmotaGlobal.global_state.network_down = true;
  WifiPollNtp(); assert(!NativeNtp.pending && !NativeNtp.udp.open);

  // Every socket failure closes resources and applies retry throttling.
  for (unsigned failure = 0; failure < 4; ++failure) {
    reset();
    if (failure == 0) NativeNtp.udp.begin_ok = false;
    if (failure == 1) NativeNtp.udp.packet_ok = false;
    if (failure == 2) NativeNtp.udp.write_ok = false;
    if (failure == 3) NativeNtp.udp.send_ok = false;
    WifiPollNtp();
    assert(!NativeNtp.pending && !NativeNtp.udp.open && NativeNtp.udp.closes == 1);
    WifiPollNtp(); assert(dns_calls == 1);
  }
  // Initial unsynced failures use short escalating backoff: 2s -> 5s -> 15s -> 60s,
  // even after RtcSecond() has already incremented Rtc.utc_time past 0.
  reset(); dns_ok = false; Rtc.utc_time = 15;
  WifiPollNtp(); WifiPollNtp(); assert(dns_calls == 1);
  now += 1999; WifiPollNtp(); assert(dns_calls == 1);
  now += 1; WifiPollNtp(); assert(dns_calls == 2);
  now += 4999; WifiPollNtp(); assert(dns_calls == 2);
  now += 1; WifiPollNtp(); assert(dns_calls == 3);
  now += 14999; WifiPollNtp(); assert(dns_calls == 3);
  now += 1; WifiPollNtp(); assert(dns_calls == 4);
  now += 59999; WifiPollNtp(); assert(dns_calls == 4);
  now += 1; dns_ok = true;
  WifiPollNtp(); assert(NativeNtp.pending);
  Rtc.user_time_entry = true;
  WifiPollNtp(); assert(!NativeNtp.pending && !NativeNtp.udp.open);

  // Unsynced timeout retries quickly (2s) even with non-zero uptime seconds in Rtc.utc_time;
  // already-synced timeout waits 60s across wrap.
  reset(); now = 0xfffffff0; Rtc.utc_time = 42;
  TasmotaGlobal.ntp_force_sync = true;
  WifiPollNtp(); assert(NativeNtp.pending);
  now += 5000;
  reply(); WifiPollNtp(); // Expired replies cannot set time.
  assert(!syncs && !NativeNtp.pending && !NativeNtp.udp.open);
  now += 1999; WifiPollNtp(); assert(NativeNtp.udp.sends == 1);
  now++; WifiPollNtp(); assert(NativeNtp.udp.sends == 2);
  reply(); WifiPollNtp(); assert(syncs == 1 && Rtc.utc_time == 1700000000UL);
  TasmotaGlobal.ntp_force_sync = true;
  WifiPollNtp(); assert(NativeNtp.pending && NativeNtp.udp.sends == 3);
  now += 5000;
  reply(); WifiPollNtp(); // Expired reply after prior sync waits 60s.
  assert(syncs == 1 && !NativeNtp.pending && !NativeNtp.udp.open);
  now += 59999; WifiPollNtp(); assert(NativeNtp.udp.sends == 3);
  now++; WifiPollNtp(); assert(NativeNtp.udp.sends == 4);

  // Network loss before first sync clears any pending backoff timer so reconnect syncs immediately.
  reset(); Rtc.utc_time = 8; dns_ok = false;
  for (unsigned delay : {2000u, 5000u, 15000u, 60000u}) {
    WifiPollNtp(); assert(NativeNtp.next - now == delay); now = NativeNtp.next;
  }
  now -= 59000; TasmotaGlobal.global_state.network_down = true; WifiPollNtp();
  now += 1000; dns_ok = true; TasmotaGlobal.global_state.network_down = false; WifiPollNtp();
  assert(NativeNtp.pending && NativeNtp.udp.sends == 1);
  // Once synced, a brief network drop preserves the regular 1-hour refresh schedule.
  reply(); WifiPollNtp(); assert(syncs == 1 && Rtc.utc_time == 1700000000UL);
  const uint32_t scheduled_next = NativeNtp.next;
  now += 1000; TasmotaGlobal.global_state.network_down = true; WifiPollNtp();
  now += 1000; TasmotaGlobal.global_state.network_down = false; WifiPollNtp();
  assert(!NativeNtp.pending && NativeNtp.udp.sends == 1 && NativeNtp.next == scheduled_next);
  puts("Native NTP service tests passed");
}
