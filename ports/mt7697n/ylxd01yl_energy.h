// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ylxd01yl_pwm.h"
namespace ylxd01yl {
// Model inputs in 0.01 W. Idle is AC input with all LEDs off. The remaining
// coefficients are incremental watts per channel at 100% electrical duty.
inline bool validPower(const uint16_t* c) {
  return c[0]<=1000 && c[1] && c[1]<=12000 && c[2] && c[2]<=12000 && c[3] && c[3]<=2000;
}
inline bool parsePower(const char* data, unsigned size, uint16_t* out) {
  if (!data || size<7 || size>23) return false;
  unsigned pos=0;
  for (unsigned i=0;i<4;i++) {
    unsigned n=0, start=pos;
    while (pos<size && data[pos]>='0' && data[pos]<='9') {
      n=n*10+(data[pos++]-'0');
      if (n>12000) return false;
    }
    if (pos==start || (i<3 && (pos==size || data[pos++]!=','))) return false;
    out[i]=n;
  }
  return pos==size && validPower(out);
}
struct Energy {
  uint64_t mwms=0,dayMs=0,nightMs=0;
  uint32_t last=0,mw=0,ring=0,session=0;
  bool day=false,night=false;
  void advance(uint32_t now) {
    const uint32_t dt=now-last;
    last=now;
    mwms+=uint64_t(dt)*mw;
    if (day) dayMs+=dt;
    if (night) nightMs+=dt;
  }
  void set(uint32_t now,const uint16_t* c,uint32_t warm,uint32_t cold,uint32_t moon,uint32_t rgb) {
    advance(now);
    day=warm || cold;night=moon!=0;
    ring=rgb;
    mw=10u*c[0]+ring+((warm*c[1]+cold*c[2])*10u+kPeriodCounts/2)/kPeriodCounts+
        (moon*c[3]*10u+kNightPeriodCounts/2)/kNightPeriodCounts;
  }
};
}
