#pragma once

#include <optional>
#include <stdint.h>

namespace PTS200 {
class OrientationFilter {
public:
  std::optional<bool> update(int16_t rawY) {
    // At ±2 g, the left-justified LIS2DH12 output is about 16000 counts per g.
    // The PCB reports negative Y with the unrotated display upright.
    constexpr int16_t threshold = 9600;
    if (rawY > -threshold && rawY < threshold) {
      count = 0;
      return std::nullopt;
    }
    const bool flipped = rawY > 0;
    if (flipped != candidate) {
      candidate = flipped;
      count     = 0;
    }
    if (count < 3) {
      ++count;
    }
    return count == 3 ? std::optional<bool>{candidate} : std::nullopt;
  }

private:
  bool    candidate = false;
  uint8_t count     = 0;
};
} // namespace PTS200
