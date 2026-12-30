// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
namespace mt7697 {
// An SDK scan request owns its own channel list. Never modify the country
// profile. Only narrow a validated 2.4 GHz list, preserving passive flags.
inline bool narrow_scan(uint8_t* p, int32_t& size, unsigned channel) {
  constexpr int header=46, stride=4;
  if (!p || size<header || channel<1 || channel>13 || !p[44] || p[45] ||
      size!=header+stride*p[44]) return false;
  const uint8_t* selected=nullptr;
  for (int i=0;i<p[44];++i) {
    const auto* row=p+header+i*stride;
    const unsigned limit=unsigned(row[0])+row[1];
    if (!row[0] || !row[1] || limit>15 || row[2]>1) return false;
    if (channel>=row[0] && channel<limit) {
      if (selected) return false;
      selected=row;
    }
  }
  if (!selected) return false;
  p[44]=1;
  p[46]=channel; p[47]=1; p[48]=selected[2]; p[49]=selected[3];
  size=header+stride;
  return true;
}
// Arduino task arms once, SDK task consumes once. No blocking or allocation.
struct ScanHint {
  uint32_t pending=0,used=0,requests=0;
  uint8_t saved=0,connected=0;
  // Only measure the first scan. Later attempts must not complete a stale sample.
  uint32_t firstRequest=0,firstResults=0;
  static unsigned read(const uint32_t& v) { return __atomic_load_n(&v,__ATOMIC_ACQUIRE); }
  static void once(uint32_t& slot,uint32_t now) {
    uint32_t empty=0;
    __atomic_compare_exchange_n(&slot,&empty,now,false,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
  }
  // Only shorten the first delayed scan with a valid saved channel.
  // Never touch zero-delay requests, retries, setup or a cancelled preload.
  uint32_t timerMs=0,associateMs=0;
  static constexpr unsigned fastUs=0;
  int scanDelay(int sec,int us,uint32_t now) {
    if (sec || us!=100000 || !now || count()) return us;
    const unsigned ch=read(pending);
    if (!ch || ch>13) return us;
    uint32_t empty=0;
    return __atomic_compare_exchange_n(&timerMs,&empty,now,false,
        __ATOMIC_RELEASE,__ATOMIC_RELAXED) ? int(fastUs) : us;
  }
  // Boot diagnostics only. A successful empty result is distinct from SDK failure.
  uint32_t firstFound=0,secondFound=0,firstChannels=0,secondChannels=0;
  uint32_t retryAt=0,requestedMs=0,forwardedMs=0;
  uint32_t secondRequest=0,secondResults=0,secondAssociate=0,active=0;
  // One bounded retry only for the initial station boot. No saved state beyond this boot.
  uint32_t repeatAt=0, fullAt=0, thirdChannels=0, thirdRequest=0, thirdResults=0;
  static unsigned channels(const uint8_t* p,int32_t size) {
    if (!p || size<46 || size!=46+4*p[44] || p[45]) return 0;
    unsigned total=0;
    for (unsigned i=0;i<p[44];++i) total+=p[47+4*i];
    return total;
  }
  void markFound(bool ok,uint32_t n) {
    const auto i=count();
    if (i==1 || i==2)
      once(i==1 ? firstFound : secondFound,ok && n<65536 ? n+1 : 0xffffffffu);
  }
  static int found(const uint32_t& slot) {
    const unsigned v=read(slot);
    return v==0xffffffffu ? -2 : int(v)-1;
  }
  void retryDelay(int& sec,int& us,uint32_t now) {
    if (count()==2) {
      // The next SDK list stays intact even if the second short search also misses.
      const auto end=read(secondResults);
      if (!now || !end || !read(active) || !read(repeatAt) || read(secondChannels)!=1 ||
          read(secondAssociate) || found(secondFound)<0 || now-end>50 ||
          now-read(timerMs)>=2000 || sec!=1 || us!=0) return;
      uint32_t empty=0;
      if (__atomic_compare_exchange_n(&fullAt,&empty,now,false,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) {
        sec=0;
        us=100000;
      }
      return;
    }
    const auto end=read(firstResults);
    if (!now || count()!=1 || !read(active) || !end || read(associateMs) ||
        sec<0 || sec>3600 || us<0 || us>=1000000) return;
    uint32_t empty=0;
    if (!__atomic_compare_exchange_n(&retryAt,&empty,now,false,
          __ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) return;
    const unsigned ms=sec*1000+us/1000;
    __atomic_store_n(&requestedMs,ms,__ATOMIC_RELEASE);
    // Accept only the two observed no-candidate timers, never unrelated scheduling.
    if (((sec==1 && us==0) || (sec==0 && us==100000)) && channel() &&
        read(firstChannels)==1 && read(timerMs) && found(firstFound)>=0 &&
        now-end<=50 && now-read(timerMs)<2000) {
      sec=0;
      us=100000;
      once(repeatAt,now);
    }
    __atomic_store_n(&forwardedMs,unsigned(sec*1000+us/1000),__ATOMIC_RELEASE);
  }
  void markAssociation(uint32_t now) {
    if (read(firstResults) && count()==1) once(associateMs,now);
    if (read(secondResults) && count()==2) once(secondAssociate,now);
  }
  void markRequest(uint32_t now) {
    if (count()==1) once(firstRequest,now);
    if (count()==2) once(secondRequest,now);
    if (count()==3) once(thirdRequest,now);
  }
  void markResults(uint32_t now) {
    if (read(firstRequest) && count()==1) once(firstResults,now);
    if (read(secondRequest) && count()==2) once(secondResults,now);
    if (read(thirdRequest) && count()==3) once(thirdResults,now);
  }
  void arm() { __atomic_store_n(&active,1u,__ATOMIC_RELEASE); __atomic_store_n(&pending,saved,__ATOMIC_RELEASE); }
  void cancel() { __atomic_store_n(&active,0u,__ATOMIC_RELEASE); __atomic_store_n(&pending,0u,__ATOMIC_RELEASE); }
  void apply(uint8_t* p,int32_t* length,uint32_t now=0) {
    const unsigned i=__atomic_add_fetch(&requests,1u,__ATOMIC_RELAXED);
    const auto initial=__atomic_exchange_n(&pending,0u,__ATOMIC_ACQ_REL);
    const auto scheduled=read(repeatAt);
    const bool repeat=i==2 && scheduled && now && read(active) && !read(associateMs) &&
        now-scheduled>=80 && now-scheduled<=250 && now-read(timerMs)<2000;
    const unsigned ch=i==1 ? initial : (repeat ? channel() : 0);
    if (ch && length && p && narrow_scan(p,*length,ch))
      __atomic_store_n(&used,ch,__ATOMIC_RELEASE);
    if (p && length && i>=1 && i<=3)
      once(i==1 ? firstChannels : i==2 ? secondChannels : thirdChannels,channels(p,*length));
  }
  unsigned count() const { return __atomic_load_n(&requests,__ATOMIC_ACQUIRE); }
  unsigned channel() const { return __atomic_load_n(&used,__ATOMIC_ACQUIRE); }
};
inline ScanHint& scanHint() { static ScanHint h{};return h; }
}
