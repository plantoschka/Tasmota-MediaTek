// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
namespace mt7697 {
// One-shot window between the preloaded station init and SDK readiness.
// The supplicant runs on another RTOS task. No secrets in telemetry.
struct WifiBootKey {
  uint32_t armed=0, start=0, finish=0;
  void arm() {__atomic_store_n(&armed,1u,__ATOMIC_RELEASE);}
  void cancel() {__atomic_store_n(&armed,0u,__ATOMIC_RELEASE);}
  bool claim() {return __atomic_exchange_n(&armed,0u,__ATOMIC_ACQ_REL)!=0;}
  uint32_t start_ms() const {return __atomic_load_n(&start,__ATOMIC_ACQUIRE);}
  uint32_t end_ms() const {return __atomic_load_n(&finish,__ATOMIC_ACQUIRE);}
};
inline WifiBootKey& wifiBootKey() {static WifiBootKey key{};return key;}
}
