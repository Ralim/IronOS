#pragma once

#include <stdint.h>

namespace PTS200 {
enum class Panel { SH1107, SSD1306 };
constexpr bool sh1107Status(uint8_t status) { return (status & 0x3F) == 0x07; }

// A successful write probe followed by a rejected read is the SSD1306 case.
// Unknown status bytes or a timeout fall back to the stock PTS200 panel.
constexpr Panel choosePanel(bool forceSH1107, bool forceSSD1306, bool readRejected, uint8_t status) {
  if (forceSH1107 != forceSSD1306) {
    return forceSH1107 ? Panel::SH1107 : Panel::SSD1306;
  }
  return readRejected && !sh1107Status(status) ? Panel::SSD1306 : Panel::SH1107;
}

constexpr int uiWidth  = 128;
constexpr int uiHeight = 64;
constexpr int pageWidth(Panel panel) { return panel == Panel::SSD1306 ? uiWidth : uiHeight; }
constexpr int pageCount(Panel panel) { return (panel == Panel::SSD1306 ? uiHeight : uiWidth) / 8; }

// Convert a row of eight UI pixels into one native SH1107 page byte.
// The panel is mounted in portrait and the reference firmware uses U8G2_R1.
constexpr uint8_t sh1107Byte(const uint8_t *frame, int page, int column, bool flipped) {
  const int baseX  = flipped ? uiWidth - 1 - page * 8 : page * 8;
  const int y      = flipped ? column : uiHeight - 1 - column;
  uint8_t   result = 0;
  for (int bit = 0; bit < 8; bit++) {
    const int     x     = flipped ? baseX - bit : baseX + bit;
    const uint8_t pixel = (frame[(y / 8) * uiWidth + x] >> (y % 8)) & 1;
    result |= pixel << bit;
  }
  return result;
}

constexpr uint8_t ssd1306Byte(const uint8_t *frame, int page, int column, bool flipped) {
  if (!flipped) {
    return frame[page * uiWidth + column];
  }
  const uint8_t source = frame[(uiHeight / 8 - 1 - page) * uiWidth + (uiWidth - 1 - column)];
  uint8_t       result = 0;
  for (int bit = 0; bit < 8; bit++) {
    result |= ((source >> bit) & 1) << (7 - bit);
  }
  return result;
}
} // namespace PTS200
