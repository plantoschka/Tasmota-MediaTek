// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
extern "C" {
#include <hal_rtc.h>
}
namespace ylxd01yl {
inline int parseMinute(const char* s, int len) {
  if (!s || len!=5 || s[2]!=':') return -1;
  for (int i=0;i<5;i++) if (i!=2 && (s[i]<'0' || s[i]>'9')) return -1;
  int h=(s[0]-'0')*10+s[1]-'0', m=(s[3]-'0')*10+s[4]-'0';
  return h<24 && m<60 ? h*60+m : -1;
}
inline bool isNight(unsigned minute, unsigned from, unsigned until) {
  return from<until ? minute>=from && minute<until : minute>=from || minute<until;
}
// SDK calendar uses years since 2000. Store UTC so DST does not affect retention tests.
inline unsigned monthDays(unsigned year, unsigned month) {
  static const uint8_t days[]={31,28,31,30,31,30,31,31,30,31,30,31};
  return days[month-1]+(month==2 && !(year%4));
}
inline uint32_t epoch(const hal_rtc_time_t& t) {
  if (t.rtc_year<24 || t.rtc_year>99 || !t.rtc_mon || t.rtc_mon>12 ||
      !t.rtc_day || t.rtc_day>monthDays(t.rtc_year,t.rtc_mon) ||
      t.rtc_hour>23 || t.rtc_min>59 || t.rtc_sec>59) return 0;
  unsigned days=t.rtc_year*365u+(t.rtc_year+3u)/4u+t.rtc_day-1;
  for (unsigned m=1;m<t.rtc_mon;++m) days+=monthDays(t.rtc_year,m);
  return 946684800u+days*86400u+t.rtc_hour*3600u+t.rtc_min*60u+t.rtc_sec;
}
inline uint32_t readCalendar() {
  hal_rtc_time_t a{},b{};
  for (int i=0;i<3;i++) {
    if (hal_rtc_get_time(&a)==HAL_RTC_STATUS_OK && hal_rtc_get_time(&b)==HAL_RTC_STATUS_OK &&
        epoch(a)==epoch(b)) return epoch(a);
  }
  return 0;
}
inline bool setCalendar(uint32_t utc) {
  if (utc<1704067200u || utc>=4102444800u) return false;
  hal_rtc_time_t t{};
  t.rtc_sec=utc%60; t.rtc_min=utc/60%60; t.rtc_hour=utc/3600%24;
  t.rtc_week=(utc/86400+4)%7;
  unsigned days=(utc-946684800u)/86400;
  while (days>=365u+!(t.rtc_year%4)) {
    days-=365u+!(t.rtc_year%4); ++t.rtc_year;
  }
  t.rtc_mon=1;
  while (days>=monthDays(t.rtc_year,t.rtc_mon)) {
    days-=monthDays(t.rtc_year,t.rtc_mon); ++t.rtc_mon;
  }
  t.rtc_day=days+1;
  if (hal_rtc_set_time(&t)!=HAL_RTC_STATUS_OK) return false;
  return uint32_t(readCalendar()-utc)<=1;
}
inline uint32_t rtcDomainStatus() {
#if defined(__arm__) && !defined(__APPLE__) && defined(TASMOTA_PLATFORM_MT7697N)
  // low_hal_rtc.o's halRTCUnlock() spins 16,777,217 iterations polling bit 1
  // (RTC_COREPDN_G_ENABLE) of IOT_RTC_COREPDN_ADDR (0x830C0100). On boards
  // without a powered VRTC/32k domain this stalls cold boot for seconds before
  // light-on. Probe the hardware bit non-blockingly first.
  return *reinterpret_cast<const volatile uint32_t*>(0x830C0100u);
#else
  return hal_rtc_corepdn_ready() ? 2u : 0u;
#endif
}
struct Clock {
  bool ready=false, compared=false, written=false;
  uint32_t boot=0, at=0, firstSync=0;
  int32_t error=0;
  uint32_t initial=0, last=0, started=0, lastMs=0, firstReadyMs=0;
  uint8_t probes=0, attempts=0;
  int result=0;
  void sample(uint32_t now, bool allowInit) {
    last=rtcDomainStatus();
    lastMs=now;
    if (!probes++) initial=last;
    if (!(last & 2u) || !allowInit || attempts>=3) return;
    ++attempts;
    result=hal_rtc_init();
    if (result!=HAL_RTC_STATUS_OK) return;
    ready=true;
    firstReadyMs=millis();
    boot=readCalendar();
    at=millis();
  }
  __attribute__((noinline)) void begin(bool trust) {
    started=millis();
    // Only the explicit pre-sync clock override needs the calendar before light.
    sample(started,trust);
  }
  void poll() {
    static constexpr uint32_t due[]={100,500,2000,5000,15000,30000,60000};
    if (ready || !probes || probes>sizeof(due)/sizeof(due[0])) return;
    const uint32_t now=millis();
    if (uint32_t(now-started)<due[probes-1] || uint32_t(now-lastMs)<100) return;
    sample(now,true);
  }
  void compare(uint32_t utc) {
    if (firstSync || !ready || !utc || !(rtcDomainStatus() & 2u)) return;
    firstSync=utc;
    if (boot) {
      error=int32_t(int64_t(boot)+uint32_t(millis()-at)/1000-utc);
      compared=true;
    }
    written=setCalendar(utc);
  }
};
}
