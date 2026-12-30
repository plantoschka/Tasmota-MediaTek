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
  void arm() { __atomic_store_n(&pending,saved,__ATOMIC_RELEASE); }
  void cancel() { __atomic_store_n(&pending,0u,__ATOMIC_RELEASE); }
  void apply(uint8_t* p,int32_t* length) {
    __atomic_fetch_add(&requests,1u,__ATOMIC_RELAXED);
    const auto ch=__atomic_exchange_n(&pending,0u,__ATOMIC_ACQ_REL);
    if (ch && length && p && narrow_scan(p,*length,ch))
      __atomic_store_n(&used,ch,__ATOMIC_RELEASE);
  }
  unsigned count() const { return __atomic_load_n(&requests,__ATOMIC_ACQUIRE); }
  unsigned channel() const { return __atomic_load_n(&used,__ATOMIC_ACQUIRE); }
};
inline ScanHint& scanHint() { static ScanHint h{};return h; }
}
