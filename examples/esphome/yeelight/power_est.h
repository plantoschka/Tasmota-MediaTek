#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "esphome/components/light/light_state.h"

namespace yeelight_power {

struct MixPoint {
  float kelvin;
  float warm;
  float cold;
};

// Matches ceiling15.yaml (Yeelight YLXD42YL stock 2.0.6_0023 mixing table)
static constexpr MixPoint kCeiling15Table[] = {
    {2700.0f, 1.0000f, 0.0000f},
    {3000.0f, 0.8574f, 0.0808f},
    {3200.0f, 0.8108f, 0.1645f},
    {3400.0f, 0.7487f, 0.2344f},
    {4000.0f, 0.5614f, 0.4358f},
    {4500.0f, 0.4261f, 0.5741f},
    {5000.0f, 0.3032f, 0.6923f},
    {5500.0f, 0.2042f, 0.7793f},
    {5800.0f, 0.1750f, 0.8040f},
    {6000.0f, 0.1130f, 0.8594f},
    {6500.0f, 0.0000f, 1.0000f},
};

inline float lagrange(float x, float x0, float y0, float x1, float y1, float x2, float y2) {
  return y0 * (x - x1) * (x - x2) / ((x0 - x1) * (x0 - x2)) +
         y1 * (x - x0) * (x - x2) / ((x1 - x0) * (x1 - x2)) +
         y2 * (x - x0) * (x - x1) / ((x2 - x0) * (x2 - x1));
}

inline float apply_min_power(float level, float min_power) {
  if (level <= 0.0f) return 0.0f;
  return min_power + level * (1.0f - min_power);
}

inline float estimate_watts(esphome::light::LightState *ceiling,
                            esphome::light::LightState *night,
                            float standby_w,
                            float warm_w,
                            float cold_w,
                            float night_w) {
  float warm_duty = 0.0f;
  float cold_duty = 0.0f;
  float night_duty = 0.0f;

  if (ceiling != nullptr) {
    float b = 0.0f;
    ceiling->current_values_as_brightness(&b);
    if (b > 0.0f) {
      constexpr size_t last = (sizeof(kCeiling15Table) / sizeof(kCeiling15Table[0])) - 1;
      const float mired = ceiling->current_values.get_color_temperature();
      float kelvin = (mired > 0.0f) ? std::round(1e6f / mired) : kCeiling15Table[0].kelvin;
      kelvin = std::min(std::max(kelvin, kCeiling15Table[0].kelvin), kCeiling15Table[last].kelvin);
      if (kelvin + 100.0f > kCeiling15Table[last].kelvin - 1.0f) kelvin = kCeiling15Table[last].kelvin;

      size_t seg = 0;
      while (seg < last && kelvin >= kCeiling15Table[seg + 1].kelvin) seg++;
      float warm = kCeiling15Table[seg].warm;
      float cold = kCeiling15Table[seg].cold;

      if (seg >= 1 && seg + 1 < last) {
        const size_t first = (seg + 2 == last) ? seg - 1 : seg;
        const auto &p0 = kCeiling15Table[first];
        const auto &p1 = kCeiling15Table[first + 1];
        const auto &p2 = kCeiling15Table[first + 2];
        const float cw = std::min(lagrange(kelvin, p0.kelvin, p0.warm, p1.kelvin, p1.warm, p2.kelvin, p2.warm), 1.0f);
        const float cc = std::min(lagrange(kelvin, p0.kelvin, p0.cold, p1.kelvin, p1.cold, p2.kelvin, p2.cold), 1.0f);
        if (cw >= 0.08f && cc >= 0.08f) {
          warm = cw;
          cold = cc;
        }
      }

      const float bc = std::min(std::max(b, 0.01f), 1.0f);
      const float bf = 0.15f + (bc - 0.01f) * 0.85f / 0.99f;
      warm_duty = apply_min_power(warm * bf, 0.08f);
      cold_duty = apply_min_power(cold * bf, 0.08f);
    }
  }

  if (night != nullptr) {
    float nb = 0.0f;
    night->current_values_as_brightness(&nb);
    if (nb > 0.0f) night_duty = std::min(nb, 1.0f);
  }

  return standby_w + warm_duty * warm_w + cold_duty * cold_w + night_duty * night_w;
}

}  // namespace yeelight_power
