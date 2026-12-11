#pragma once

#include "DisplayMapping.hpp"
#include <array>
#include <stdint.h>

namespace OLEDBSP {
bool initialize();
bool write(const uint8_t *frame, bool flipped);
void setEnabled(bool enabled);
void setBrightness(uint8_t contrast);
bool setInverse(bool inverse);
bool ready();

struct ScreenSnapshot {
  std::array<uint8_t, PTS200::uiWidth * PTS200::uiHeight / 8> pixels;
  bool                                                        enabled  = false;
  bool                                                        flipped  = false;
  bool                                                        inverted = false;
};

bool readScreen(ScreenSnapshot &snapshot);
} // namespace OLEDBSP
