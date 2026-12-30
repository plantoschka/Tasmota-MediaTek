// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <string.h>
namespace mt7697 {
struct BootLatency {
  // Only these three words cross from the Arduino task to the lwIP task.
  // state: 0 idle, 1 waiting, >=2 earliest matching UDP arrival.
  uint32_t state=0,token[2]={};
  uint32_t sent=0,lastPoll=0,gapStart=0,maxGap=0,polls=0;
  uint32_t parsed=0,closed=0,mqttStart=0,mqttEnd=0,connectStart=0,connectEnd=0;
  uint32_t schedStart=0,schedMax=0;
  static uint32_t word(const uint8_t* p) {
    uint32_t v; memcpy(&v,p,sizeof v); return v;
  }
  void arm(const uint8_t* nonce) {
    __atomic_store_n(&state,0u,__ATOMIC_RELEASE);
    for (unsigned i=0;i<2;++i) __atomic_store_n(token+i,word(nonce+4*i),__ATOMIC_RELAXED);
    __atomic_store_n(&state,1u,__ATOMIC_RELEASE);
  }
  void cancel() {__atomic_store_n(&state,0u,__ATOMIC_RELEASE);}
  uint32_t load() const {return __atomic_load_n(&state,__ATOMIC_ACQUIRE);}
  uint32_t arrival() const {const auto t=load();return t>1?t:0;}
  void observe(const uint8_t* udp,unsigned n,uint32_t now) {
    // UDP header followed by the first 32 NTP bytes, including origin.
    if (n<40 || udp[0]!=0 || udp[1]!=123 || (udp[8]&7)!=4) return;
    for (unsigned i=0;i<2;++i)
      if (word(udp+32+4*i)!=__atomic_load_n(token+i,__ATOMIC_RELAXED)) return;
    uint32_t waiting=1;
    __atomic_compare_exchange_n(&state,&waiting,now,false,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
  }
  void begin(uint32_t now) {sent=lastPoll=now;polls=gapStart=maxGap=schedStart=schedMax=0;}
  void poll(uint32_t now) {
    ++polls;
    if (now-lastPoll>maxGap) {gapStart=lastPoll;maxGap=now-lastPoll;}
    lastPoll=now;
  }
  void scheduler(uint32_t from,uint32_t to) {
    if (to-from>schedMax) {schedStart=from;schedMax=to-from;}
  }
};
inline BootLatency& latency() {static BootLatency data{};return data;}
}
