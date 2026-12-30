// SPDX-License-Identifier: GPL-3.0-or-later
#include "wifi_boot_key.h"
#include <stddef.h>
#include <string.h>
extern "C" uint32_t variant_millis();
extern "C" int __real_pbkdf2_sha1(const char*,const uint8_t*,size_t,int,uint8_t*,size_t);

#if defined(__arm__) && !defined(__APPLE__)
extern "C" void mt7697_sha1_compress_20(const uint32_t mid[5], const uint32_t msg[5],
                                        uint32_t out[5]);
extern "C" void mt7697_sha1_pbkdf2_rounds(const uint32_t ipad[5], const uint32_t opad[5],
                                          uint32_t u[5], uint32_t acc[5], uint32_t rounds);
#endif

namespace {
constexpr uint32_t kSha1Iv[5] = {
    0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};

inline uint32_t rol32(uint32_t value, unsigned shift) {
  return (value << shift) | (value >> (32u - shift));
}
inline uint32_t load_be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
inline void store_be32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}

// Generic single-block SHA-1 compression used only 4 times during setup
// (ipad, opad, and U1 inner blocks for PBKDF2 blocks 1 and 2).
void sha1_compress_block(uint32_t state[5], const uint8_t block[64], uint32_t w[16]) {
  for (unsigned i = 0; i < 16; ++i) { w[i] = load_be32(block + i * 4); }
  uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
  for (unsigned i = 0; i < 80; ++i) {
    uint32_t wt;
    if (i < 16) {
      wt = w[i];
    } else {
      wt = rol32(w[(i - 3) & 15] ^ w[(i - 8) & 15] ^ w[(i - 14) & 15] ^ w[i & 15], 1);
      w[i & 15] = wt;
    }
    uint32_t f, k;
    if (i < 20) {
      f = ((c ^ d) & b) ^ d;
      k = 0x5A827999u;
    } else if (i < 40) {
      f = b ^ c ^ d;
      k = 0x6ED9EBA1u;
    } else if (i < 60) {
      f = ((b | c) & d) | (b & c);
      k = 0x8F1BBCDCu;
    } else {
      f = b ^ c ^ d;
      k = 0xCA62C1D6u;
    }
    const uint32_t temp = rol32(a, 5) + f + e + k + wt;
    e = d;
    d = c;
    c = rol32(b, 30);
    b = a;
    a = temp;
  }
  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
}

#if !defined(__arm__) || defined(__APPLE__)
// Portable C++ reference implementation for host unit tests; matches wifi_boot_key_arm.S bit-for-bit.
void mt7697_sha1_compress_20(const uint32_t mid[5], const uint32_t msg[5], uint32_t out[5]) {
  uint32_t w[16] = {
      msg[0], msg[1], msg[2], msg[3], msg[4],
      0x80000000u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 672u,
  };
  uint32_t a = mid[0], b = mid[1], c = mid[2], d = mid[3], e = mid[4];
  for (unsigned i = 0; i < 80; ++i) {
    uint32_t wt;
    if (i < 16) {
      wt = w[i];
    } else {
      wt = rol32(w[(i - 3) & 15] ^ w[(i - 8) & 15] ^ w[(i - 14) & 15] ^ w[i & 15], 1);
      w[i & 15] = wt;
    }
    uint32_t f, k;
    if (i < 20) {
      f = ((c ^ d) & b) ^ d;
      k = 0x5A827999u;
    } else if (i < 40) {
      f = b ^ c ^ d;
      k = 0x6ED9EBA1u;
    } else if (i < 60) {
      f = ((b | c) & d) | (b & c);
      k = 0x8F1BBCDCu;
    } else {
      f = b ^ c ^ d;
      k = 0xCA62C1D6u;
    }
    const uint32_t temp = rol32(a, 5) + f + e + k + wt;
    e = d;
    d = c;
    c = rol32(b, 30);
    b = a;
    a = temp;
  }
  out[0] = mid[0] + a;
  out[1] = mid[1] + b;
  out[2] = mid[2] + c;
  out[3] = mid[3] + d;
  out[4] = mid[4] + e;
  volatile uint32_t* p = w;
  for (unsigned i = 0; i < 16; ++i) { p[i] = 0; }
}

void mt7697_sha1_pbkdf2_rounds(const uint32_t ipad[5], const uint32_t opad[5],
                               uint32_t u[5], uint32_t acc[5], uint32_t rounds) {
  uint32_t inner[5];
  for (uint32_t r = 0; r < rounds; ++r) {
    mt7697_sha1_compress_20(ipad, u, inner);
    mt7697_sha1_compress_20(opad, inner, u);
    acc[0] ^= u[0];
    acc[1] ^= u[1];
    acc[2] ^= u[2];
    acc[3] ^= u[3];
    acc[4] ^= u[4];
  }
  volatile uint32_t* p = inner;
  for (unsigned i = 0; i < 5; ++i) { p[i] = 0; }
}
#endif

// WPA2 Personal, fixed standard parameters (len 8..63, ssid 1..32, 4096 rounds, 32 bytes).
// All working state lives in this stack frame and is wiped before returning.
struct Work {
  uint32_t ipad[5];
  uint32_t opad[5];
  uint32_t u[5];
  uint32_t inner[5];
  uint32_t acc[5];
  uint32_t w[16];
  uint8_t block[64];
  ~Work() {
    volatile uint8_t* p = reinterpret_cast<volatile uint8_t*>(this);
    for (size_t i = 0; i < sizeof(*this); ++i) { p[i] = 0; }
  }
};

bool station_key(const char* pass, size_t len, const uint8_t* ssid, size_t size, uint8_t* out) {
  if (len < 8 || len > 63 || size == 0 || size > 32) { return false; }
  Work w{};
  // Precompute ipad (key ^ 0x36) and opad (key ^ 0x5c) SHA-1 midstates once.
  for (unsigned i = 0; i < 64; ++i) {
    w.block[i] = (i < len ? static_cast<uint8_t>(pass[i]) : uint8_t(0)) ^ 0x36u;
  }
  memcpy(w.ipad, kSha1Iv, sizeof(kSha1Iv));
  sha1_compress_block(w.ipad, w.block, w.w);

  for (unsigned i = 0; i < 64; ++i) {
    w.block[i] = (i < len ? static_cast<uint8_t>(pass[i]) : uint8_t(0)) ^ 0x5Cu;
  }
  memcpy(w.opad, kSha1Iv, sizeof(kSha1Iv));
  sha1_compress_block(w.opad, w.block, w.w);

  for (uint8_t index = 1; index <= 2; ++index) {
    // U_1 = HMAC(pass, ssid || BE32(index)). Since size <= 32, size + 4 + 9 <= 45 <= 64
    // always fits in a single SHA-1 block after ipad.
    memset(w.block, 0, sizeof(w.block));
    memcpy(w.block, ssid, size);
    w.block[size + 3] = index;
    w.block[size + 4] = 0x80u;
    const uint32_t total_bits = static_cast<uint32_t>((64u + size + 4u) * 8u);
    store_be32(w.block + 60, total_bits);

    memcpy(w.inner, w.ipad, sizeof(w.inner));
    sha1_compress_block(w.inner, w.block, w.w);
    mt7697_sha1_compress_20(w.opad, w.inner, w.u);
    memcpy(w.acc, w.u, sizeof(w.acc));

    mt7697_sha1_pbkdf2_rounds(w.ipad, w.opad, w.u, w.acc, 4095u);

    const unsigned words = (index == 1) ? 5u : 3u;
    uint8_t* dst = out + (index == 1 ? 0u : 20u);
    for (unsigned i = 0; i < words; ++i) {
      store_be32(dst + i * 4u, w.acc[i]);
    }
  }
  return true;
}
}  // namespace

extern "C" int __wrap_pbkdf2_sha1(const char* pass, const uint8_t* ssid,
                                  size_t size, int rounds, uint8_t* out, size_t bytes) {
  auto& boot = mt7697::wifiBootKey();
  if (rounds == 4096 && bytes == 32 && size && size <= 32 && pass && ssid && out && boot.claim()) {
    const size_t len = strnlen(pass, 64);
    if (len >= 8 && len <= 63) {
      __atomic_store_n(&boot.start, variant_millis(), __ATOMIC_RELEASE);
      if (station_key(pass, len, ssid, size, out)) {
        __atomic_store_n(&boot.finish, variant_millis(), __ATOMIC_RELEASE);
        return 0;
      }
    }
  }
  return __real_pbkdf2_sha1(pass, ssid, size, rounds, out, bytes);
}
