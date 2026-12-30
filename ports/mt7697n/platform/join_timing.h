// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
struct netif;
namespace mt7697 {
struct JoinTiming {
  uint32_t associated=0,eapol=0,completed=0,sleepStart=0,sleepEnd=0,arpTx=0,arpRx=0;
  uint32_t begin=0,command=0,returned=0,done=0,event=0,path=0,channel=0;
  bool beginCommand(uint32_t kind,uint8_t ch,uint32_t now) {
    if (!get(begin) || get(done) || !now || now>6000) return false;
    uint32_t empty=0;
    if (!__atomic_compare_exchange_n(&command,&empty,now,false,
          __ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) return false;
    mark(path,kind);
    mark(channel,ch);
    return true;
  }
  static uint32_t get(const uint32_t& v) { return __atomic_load_n(&v,__ATOMIC_ACQUIRE); }
  static void mark(uint32_t& dst,uint32_t now) {
    if (!now || now>6000) return;
    uint32_t empty=0;
    __atomic_compare_exchange_n(&dst,&empty,now,false,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
  }
};
inline JoinTiming& joinTiming() {static JoinTiming data{}; return data;}
void watchGateway(netif*);
}
