// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot_latency.h"
extern "C" {
#include <lwip/udp.h>
#include <lwip/pbuf.h>
uint32_t variant_millis();
void __real_udp_input(struct pbuf*,struct netif*);
void __wrap_udp_input(struct pbuf* packet,struct netif* iface) {
  auto& b=mt7697::latency();
  if (b.load()==1 && packet && packet->tot_len>=56) {
    uint8_t header[40];
    const unsigned n=pbuf_copy_partial(packet,header,sizeof header,0);
    b.observe(header,n,variant_millis());
  }
  __real_udp_input(packet,iface);
}
}
