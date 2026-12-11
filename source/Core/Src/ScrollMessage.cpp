#include "ScrollMessage.hpp"
#include "OLED.hpp"
#include "Settings.h"
#include "configuration.h"
#include <algorithm>

/**
 * Counts the number of chars in the string excluding the null terminator.
 * This is a custom version of `strlen` which takes into account our custom
 * double-byte char encoding.
 * @param str The input string.
 * @return The length of the string.
 */
static uint16_t str_display_len(const char *const str) {
  const uint8_t *next  = reinterpret_cast<const uint8_t *>(str);
  uint16_t       count = 0;
  while (next[0]) {
    if (next[0] <= 0xF0) {
      count++;
      next++;
    } else {
      if (!next[1]) {
        break;
      }
      count++;
      next += 2;
    }
  }
  return count;
}

/**
 * Calculate the width in pixels of the message string, in the large
 * font and taking into account multi-byte chars.
 *
 * @param message The null-terminated message string.
 */
static uint16_t messageWidth(const char *message) {
  const uint8_t *msgBytes = reinterpret_cast<const uint8_t *>(message);
  if (msgBytes[0] == 0x01) {
    // Leading 0x01 selects large font (see OLED::print)
    return FONT_12_WIDTH * str_display_len(message + 1);
  }
#ifdef OLED_128x32
  return 8 * str_display_len(message); // descriptions use the 8x16 small font on 128x32
#else
  return FONT_12_WIDTH * str_display_len(message);
#endif
}

void drawScrollingText(const char *message, TickType_t currentTickOffset) {
  OLED::clearScreen();
  int16_t  messageOffset;
  uint16_t msgWidth = messageWidth(message);
  if (msgWidth > OLED_WIDTH) {
    messageOffset = (currentTickOffset / (getSettingValue(SettingsOptions::DescriptionScrollSpeed) == 1 ? TICKS_100MS / 10 : (TICKS_100MS / 5)));
    messageOffset %= msgWidth + OLED_WIDTH; // Roll around at the end
    if (messageOffset < OLED_WIDTH) {
      // Snap the message to the left edge.
      messageOffset = OLED_WIDTH;
    } else if (messageOffset > msgWidth) {
      // Snap the message to the right edge.
      messageOffset = msgWidth;
    }
  } else {
    // Centre the message without scrolling.
    messageOffset = (OLED_WIDTH - msgWidth) / 2 + msgWidth;
  }

  //^ Rolling offset based on time
#ifdef OLED_128x32
  // make_translation.py encodes descriptions against the small font on 128x32,
  // so draw them with the small font, vertically centred on the panel.
  // Messages it could not fit in the small font (CJK) carry the 0x01 large font marker.
  if (message[0] == '\x01') {
    OLED::setCursor((OLED_WIDTH - messageOffset), (OLED_HEIGHT - 24) / 2);
    OLED::print(message + 1, FontStyle::LARGE);
  } else {
    OLED::setCursor((OLED_WIDTH - messageOffset), (OLED_HEIGHT - 16) / 2);
    OLED::print(message, FontStyle::SMALL);
  }
#else
  OLED::setCursor((OLED_WIDTH - messageOffset), 0);
  OLED::print(message, FontStyle::LARGE);
#endif
}

#ifdef OLED_128x64
void drawScrollingMenuLine(const char *message, TickType_t elapsed, uint8_t y) {
  const bool    large    = message[0] == '\x01';
  const int     width    = (large ? 10 : 8) * str_display_len(message + large);
  constexpr int viewport = OLED_WIDTH - 8;
  const auto    step     = getSettingValue(SettingsOptions::DescriptionScrollSpeed) == 1 ? TICKS_100MS / 10 : TICKS_100MS / 5;
  const auto    offset   = width > viewport ? std::clamp<int>(int((elapsed / step) % (width + viewport)) - viewport / 2, 0, width - viewport) : 0;
  if (large) {
    // A native 24 px CJK glyph would overlap the next 16 px row.
    OLED::printCompactMenuLabel(message, -offset, y, false);
    return;
  }
  OLED::setCursor(-offset, y);
  // A translated line break leaves one character cell between name segments.
  const char *part = message;
  while (*part) {
    uint8_t     length = 0;
    const char *end    = part;
    while (*end && *end != '\x01' && length < 254) {
      end += static_cast<uint8_t>(*end) > 0xF0 && end[1] ? 2 : 1;
      ++length;
    }
    OLED::print(part, FontStyle::SMALL, length);
    if (!*end) {
      break;
    }
    if (*end == '\x01') {
      OLED::setCursor(OLED::getCursorX() + 8, y);
      ++end;
    }
    part = end;
  }
}
#endif
