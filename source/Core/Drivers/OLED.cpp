/*
 * OLED.cpp
 *
 *  Created on: 29Aug.,2017
 *      Author: Ben V. Brown
 */

#include "Buttons.hpp"
#include "Settings.h"
#include "Translation.h"
#include "cmsis_os.h"
#include "configuration.h"
#ifdef OLED_BSP_DRIVER
#include "OLED_BSP.hpp"
#endif
#include <OLED.hpp>
#include <algorithm>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// rendering to the buffer
uint8_t *OLED::stripPointers[OLED_HEIGHT / 8];

bool OLED::inLeftHandedMode; // Whether the screen is in left or not (used for
// offsets in GRAM)
OLED::DisplayState OLED::displayState;
int16_t            OLED::cursor_x, OLED::cursor_y;
bool               OLED::initDone = false;
uint8_t            OLED::displayOffset;
alignas(uint32_t) uint8_t OLED::screenBuffer[16 + (OLED_WIDTH * (OLED_HEIGHT / 8)) + 10]; // The data buffer
alignas(uint32_t) uint8_t OLED::secondFrameBuffer[16 + (OLED_WIDTH * (OLED_HEIGHT / 8)) + 10];
uint32_t OLED::displayChecksum;
/*
 * Setup params for the OLED screen
 * http://www.displayfuture.com/Display/datasheet/controller/SSD1307.pdf
 * All commands are prefixed with 0x80
 * Data packets are prefixed with 0x40
 */
#ifndef OLED_BSP_DRIVER
// Panel timings, overridable per board
#ifndef OLED_CHARGE_PUMP
#define OLED_CHARGE_PUMP 0x14
#endif
#ifndef OLED_PRECHARGE
#define OLED_PRECHARGE 0xF1
#endif
#ifndef OLED_VCOMH
#define OLED_VCOMH 0x30
#endif
I2C_CLASS::I2C_REG OLED_Setup_Array[] = {
    /**/
    {0x80,         OLED_OFF, 0}, /* Display off */
    {0x80,     OLED_DIVIDER, 0}, /* Set display clock divide ratio / osc freq */
    {0x80,             0x52, 0}, /* Divide ratios */
    {0x80,             0xA8, 0}, /* Set Multiplex Ratio */
    {0x80,  OLED_HEIGHT - 1, 0}, /* Multiplex ratio adjusts how far down the matrix it scans */
    {0x80,             0xC0, 0}, /* Set COM Scan direction */
    {0x80,             0xD3, 0}, /* Set vertical Display offset */
    {0x80,             0x00, 0}, /* 0 Offset */
    {0x80,             0x40, 0}, /* Set Display start line to 0 */
#if defined(OLED_SEGMENT_MAP_REVERSED) && !defined(OLED_DISPLAY_OFFSET_QUIRK)
    {0x80,             0xA1, 0}, /* Set Segment remap (reversed) */
#else
    {0x80, 0xA0, 0}, /* Set Segment remap to normal */
#endif
    {0x80,             0x8D, 0}, /* Charge Pump */
    {0x80, OLED_CHARGE_PUMP, 0}, /* Charge Pump settings */
    {0x80,             0xDA, 0}, /* Set VCOM Pins hardware config */
    {0x80, OLED_VCOM_LAYOUT, 0}, /* Combination 0x2 or 0x12 depending on OLED model */
    {0x80,             0x81, 0}, /* Brightness */
    {0x80,             0x00, 0}, /* ^0 */
    {0x80,             0xD9, 0}, /* Set pre-charge period */
    {0x80,   OLED_PRECHARGE, 0}, /* Pre charge period */
    {0x80,             0xDB, 0}, /* Adjust VCOMH regulator ouput */
    {0x80,       OLED_VCOMH, 0}, /* VCOM level */
    {0x80,             0xA4, 0}, /* Enable the display GDDR */
    {0x80,             0xA6, 0}, /* Normal display */
#ifdef OLED_INTERNAL_IREF
    {0x80,             0xAD, 0}, /* Internal IREF setting */
    {0x80,             0x10, 0}, /* Enable internal IREF */
#endif
    {0x80,             0x20, 0}, /* Memory Mode */
    {0x80,             0x00, 0}, /* Wrap memory */
    {0x80,          OLED_ON, 0}, /* Display on */
};
// Setup based on the SSD1307 and modified for the SSD1306

const uint8_t REFRESH_COMMANDS[17] = {
    // Set display ON:
    0x80,
    0xAF, // cmd

    // Set column address:
    //  A[6:0] - Column start address = 0x20
    //  B[6:0] - Column end address = 0x7F
    0x80,
    0x21, // cmd
    0x80,
    OLED_GRAM_START, // A
    0x80,
    OLED_GRAM_END, // B

    // Set COM output scan direction (normal mode, COM0 to COM[N-1])
    0x80,
    0xC0,

    // Set page address:
    //  A[2:0] - Page start address = 0
    //  B[2:0] - Page end address = 1
    0x80,
    0x22, // cmd
    0x80,
    0x00, // A
    0x80,
    (OLED_HEIGHT / 8) - 1, // B

    // Start of data
    0x40,
};
#endif /* OLED_BSP_DRIVER */

/*
 * Animation timing function that follows a bezier curve.
 * @param t A given percentage value [0..<100]
 * Returns a new percentage value with ease in and ease out.
 * Original floating point formula: t * t * (3.0f - 2.0f * t);
 */
[[maybe_unused]] static uint16_t easeInOutTiming(uint16_t t) { return t * t * (300 - 2 * t) / 10000; }

/*
 * Returns the value between a and b, using a percentage value t.
 * @param a The value associated with 0%
 * @param b The value associated with 100%
 * @param t The percentage [0..<100]
 */
[[maybe_unused]] static uint16_t lerp(uint16_t a, uint16_t b, uint16_t t) { return a + t * (b - a) / 100; }

#ifdef OLED_DISPLAY_OFFSET_QUIRK
static uint8_t oledDetectedSegmentRemap  = 0xA0;
static uint8_t oledDetectedDisplayOffset = 0x00;
static bool    rotationInitialized       = false;
#endif /* OLED_DISPLAY_OFFSET_QUIRK */

#if defined(OLED_BSP_DRIVER)
void OLED::refresh() {
  if (checkDisplayBufferChecksum()) {
    OLEDBSP::write(screenBuffer + FRAMEBUFFER_START, inLeftHandedMode);
  }
}

void OLED::setDisplayState(DisplayState state) {
  if (state != displayState) {
    displayState = state;
    OLEDBSP::setEnabled(state == ON);
  }
}
#elif defined(OLED_I2C_PER_BYTE_TRANSFERS)
// This panel does not tolerate the bulk 0x80-continuation transmission used by
// everything else on this bus (REFRESH_COMMANDS / I2C_CLASS::Transmit): it only
// ever refreshes the top-left portion of the panel and the display offset never takes.
// This alternate path sends each command as its own single-byte I2C transaction, matching
// the addressing sequence used by the official Miniware TS101 firmware (reverse engineered
// from TS101AppV220.hex, official firmware routine around 0x0800db54).
static void i2c_send_command_byte(uint8_t cmd) { I2C_CLASS::I2C_RegisterWrite(DEVICEADDR_OLED, 0x00, cmd); }

static void i2c_send_bulk(const uint8_t *buf, int len) { I2C_CLASS::Mem_Write(DEVICEADDR_OLED, 0x40, buf, len); }

static void oled_bulk_write(uint32_t posx, uint32_t posy, int sizex, int sizey, const uint8_t *buf) {
  uint32_t page    = (posy & 7) == 0 ? (posy >> 3) : (posy >> 3) + 1;
  uint32_t pageEnd = (posy + sizey) & 0xff;
  pageEnd          = ((posy + sizey) & 7) == 0 ? (pageEnd >> 3) : (pageEnd >> 3) + 1;
  for (; page < pageEnd; page = (page + 1) & 0xff) {
    i2c_send_command_byte(page + 0xb0);
    i2c_send_command_byte((posx >> 4) | 0x10);
    i2c_send_command_byte(posx & 0xf);
    i2c_send_bulk(buf, sizex);
    buf += sizex;
  }
}

void OLED::refresh() {
  if (checkDisplayBufferChecksum()) {
    oled_bulk_write(0, 0, OLED_WIDTH, OLED_HEIGHT, screenBuffer + FRAMEBUFFER_START);
    // I2C is soft i2c, do not have to wait here
  }
}

void OLED::setDisplayState(DisplayState state) {
  if (state != displayState) {
    displayState = state;
    i2c_send_command_byte(state == ON ? OLED_ON : OLED_OFF);
    osDelay(TICKS_10MS);
  }
}
#else
void OLED::refresh() {
  if (checkDisplayBufferChecksum()) {
    const int len = FRAMEBUFFER_START + (OLED_WIDTH * (OLED_HEIGHT / 8));
    I2C_CLASS::Transmit(DEVICEADDR_OLED, screenBuffer, len);
    // DMA tx time is ~ 20mS Ensure after calling this you delay for at least 25ms
    // or we need to goto double buffering
  }
}

void OLED::setDisplayState(DisplayState state) {
  if (state != displayState) {
    displayState    = state;
    screenBuffer[1] = (state == ON) ? OLED_ON : OLED_OFF;
    // Dump the screen state change out _now_
    I2C_CLASS::Transmit(DEVICEADDR_OLED, screenBuffer, FRAMEBUFFER_START - 1);
    osDelay(TICKS_10MS);
  }
}
#endif /* OLED_I2C_PER_BYTE_TRANSFERS */

void OLED::initialize() {
  cursor_x = cursor_y = 0;
  inLeftHandedMode    = false;

#ifdef OLED_DISPLAY_OFFSET_QUIRK
  rotationInitialized = false;
  detectManufacturerOLEDRemap(&oledDetectedSegmentRemap, &oledDetectedDisplayOffset);
  OLED_Setup_Array[5].val = 0xC8; // COM Scan Direction
  OLED_Setup_Array[7].val = oledDetectedDisplayOffset;
  OLED_Setup_Array[9].val = oledDetectedSegmentRemap;
#endif

  setFramebuffer(screenBuffer);
  displayOffset = 0;
#if !defined(OLED_I2C_PER_BYTE_TRANSFERS) && !defined(OLED_BSP_DRIVER)
  memcpy(&screenBuffer[0], &REFRESH_COMMANDS[0], sizeof(REFRESH_COMMANDS));
  memcpy(&secondFrameBuffer[0], &REFRESH_COMMANDS[0], sizeof(REFRESH_COMMANDS));
#endif /* OLED_I2C_PER_BYTE_TRANSFERS */

  // Set the display to be ON once the settings block is sent and send the
  // initialisation data to the OLED.

#if defined(OLED_BSP_DRIVER)
  if (!OLEDBSP::initialize()) {
    return;
  }
#elif defined(OLED_I2C_PER_BYTE_TRANSFERS)
  // Sent as individual command-byte writes; see i2c_send_command_byte above.
  for (uint8_t i = 0; i < sizeof(OLED_Setup_Array) / sizeof(OLED_Setup_Array[0]); i++) {
    i2c_send_command_byte(OLED_Setup_Array[i].val);
  }
#else
  for (int tries = 0; tries < 10; tries++) {
    if (I2C_CLASS::writeRegistersBulk(DEVICEADDR_OLED, OLED_Setup_Array, sizeof(OLED_Setup_Array) / sizeof(OLED_Setup_Array[0]))) {
      tries = 11;
    }
  }
#endif /* OLED_I2C_PER_BYTE_TRANSFERS */
  setDisplayState(DisplayState::ON);
  initDone = true;
}

void OLED::setFramebuffer(uint8_t *buffer) {
  for (int page = 0; page < OLED_HEIGHT / 8; ++page) {
    stripPointers[page] = &buffer[FRAMEBUFFER_START + page * OLED_WIDTH];
  }
}

/*
 * Prints a char to the screen.
 * UTF font handling is done using the two input chars.
 * Precursor is the command char that is used to select the table.
 */
void OLED::drawChar(const uint16_t charCode, const FontStyle fontStyle, const uint8_t soft_x_limit) {
  const uint8_t *currentFont;
  static uint8_t fontWidth, fontHeight;
  uint16_t       index;
  switch (fontStyle) {
  case FontStyle::EXTRAS:
    currentFont = ExtraFontChars;
    index       = charCode;
    fontHeight  = 16;
    fontWidth   = 12;
    break;
  case FontStyle::SMALL:
  case FontStyle::LARGE:
  case FontStyle::TINY:
  default:
    currentFont = nullptr;
    index       = 0;
    switch (fontStyle) {
    case FontStyle::TINY:
#if defined(OLED_128x32_DENSE_UI) || defined(OLED_128x64)
      fontHeight = 8;
      fontWidth  = 6;
      break;
#endif
      // Otherwise TINY is just the small font
      /* fallthrough */
    case FontStyle::SMALL:
      // 128x32 panels use the larger Terminus 8x16 small font.
#ifdef OLED_128x32
      fontHeight = 16;
      fontWidth  = 8;
#else
      fontHeight = 8;
      fontWidth  = 6;
#endif
      break;
    case FontStyle::LARGE:
    default:
      // 128x32 panels use the larger Terminus 12x24 large font.
#ifdef OLED_128x32
      fontHeight = 24;
      fontWidth  = 12;
#else
      fontHeight = 16;
      fontWidth  = 12;
#endif
      break;
    }
    if (charCode == '\x01') {
#ifdef OLED_128x64
      setCursor(soft_x_limit, cursor_y + fontHeight);
#else
      if (cursor_y == 0) {
        setCursor(soft_x_limit, fontHeight);
      }
#endif
      return;
    } else if (charCode == 0) {
      return;
    }

    if (fontStyle == FontStyle::LARGE) {
      currentFont = FontSectionInfo.font12_start_ptr;
    } else if (fontStyle == FontStyle::TINY) {
      currentFont = FontSectionInfo.font06_compact_start_ptr;
    } else {
      currentFont = FontSectionInfo.font06_start_ptr;
    }
    index = charCode - 2;
    break;
  }
  const uint8_t *charPointer = currentFont + ((fontWidth * (fontHeight / 8)) * index);
  const uint8_t  shift       = cursor_y & 7;
  if (shift == 0) {
    drawArea(cursor_x, cursor_y, fontWidth, fontHeight, charPointer);
  } else {
    // y is not strip-aligned: shift each column across strips so a glyph can be
    // vertically centred (e.g. a 24px large readout at y=4 on a 32px panel).
    const uint8_t srcStrips = fontHeight / 8;
    const int16_t baseStrip = cursor_y / 8;
    for (uint8_t col = 0; col < fontWidth; col++) {
      const int16_t x = cursor_x + col;
      if (x < 0 || x >= OLED_WIDTH) {
        continue;
      }
      uint32_t bits = 0;
      for (uint8_t s = 0; s < srcStrips; s++) {
        bits |= (uint32_t)charPointer[(s * fontWidth) + col] << (8 * s);
      }
      bits <<= shift;
      for (uint8_t s = 0; s <= srcStrips; s++) {
        const int16_t destStrip = baseStrip + s;
        if (destStrip < 0 || destStrip >= (OLED_HEIGHT / 8)) {
          continue;
        }
        stripPointers[destStrip][x] = (bits >> (8 * s)) & 0xFF;
      }
    }
  }
  cursor_x += fontWidth;
}

/*
 * Draws a one pixel wide scrolling indicator. y is the upper vertical position
 * of the indicator in pixels (0..<16).
 */
void OLED::drawScrollIndicator(uint8_t y, uint8_t height) {
  for (int page = 0; page < OLED_HEIGHT / 8; ++page) {
    const int pageY                     = page * 8;
    const int first                     = std::clamp(int(y) - pageY, 0, 8);
    const int end                       = std::clamp(int(y) + height - pageY, 0, 8);
    stripPointers[page][OLED_WIDTH - 1] = (0xFFu << first) & (0xFFu >> (8 - end));
  }
}

/**
 * Masks (removes) the scrolling indicator, i.e. clears the rightmost column
 * on the screen. This operates directly on the OLED graphics RAM, as this
 * is intended to be used before calling `OLED::transitionScrollDown()`.
 */
void OLED::maskScrollIndicatorOnOLED() {
#ifdef OLED_BSP_DRIVER
  for (int page = 0; page < OLED_HEIGHT / 8; page++) {
    screenBuffer[FRAMEBUFFER_START + page * OLED_WIDTH + OLED_WIDTH - 1] = 0;
  }
  refresh();
#else
  // The right-most column depends on the screen rotation, so just take
  // it from the screen buffer which is updated by `OLED::setRotation`.
  uint8_t rightmostColumn = screenBuffer[7];
#ifdef OLED_I2C_PER_BYTE_TRANSFERS
  static const uint8_t zeroColumn[OLED_HEIGHT / 8] = {0}; // Clears the full column height (all pages)
  oled_bulk_write(rightmostColumn, 0, 1, OLED_HEIGHT, zeroColumn);
#else
  uint8_t maskCommands[] = {
      // Set column address:
      //  A[6:0] - Column start address = rightmost column
      //  B[6:0] - Column end address = rightmost column
      0x80,
      0x21, // cmd
      0x80,
      rightmostColumn, // A
      0x80,
      rightmostColumn, // B

      // Start of data
      0x40,
#ifdef OLED_128x32
      0x00,
      0x00,
#endif /* OLED_128x32 */
      // Clears two 8px strips
      0x00,
      0x00,
  };
  I2C_CLASS::Transmit(DEVICEADDR_OLED, maskCommands, sizeof(maskCommands));
#endif /* OLED_I2C_PER_BYTE_TRANSFERS */
#endif /* OLED_BSP_DRIVER */
}

#ifdef OLED_TRANSITIONS_INSTANT
void OLED::showSecondaryFramebuffer() {
  memcpy(screenBuffer + FRAMEBUFFER_START, secondFrameBuffer + FRAMEBUFFER_START, sizeof(screenBuffer) - FRAMEBUFFER_START);
  refresh();
}
#endif

/**
 * Plays a transition animation between two framebuffers.
 * @param forwardNavigation Direction of the navigation animation.
 *
 * If forward is true, this displays a forward navigation to the second framebuffer contents.
 * Otherwise a rewinding navigation animation is shown to the second framebuffer contents.
 */
void OLED::transitionSecondaryFramebuffer(const bool forwardNavigation, const TickType_t viewEnterTime) {
#ifdef OLED_TRANSITIONS_INSTANT
  (void)forwardNavigation;
  (void)viewEnterTime;
  showSecondaryFramebuffer();
#else
  bool     buttonsReleased = getButtonState() == BUTTON_NONE;
  uint8_t *stripBackPointers[4];
  stripBackPointers[0] = &secondFrameBuffer[FRAMEBUFFER_START + 0];
  stripBackPointers[1] = &secondFrameBuffer[FRAMEBUFFER_START + OLED_WIDTH];

#ifdef OLED_128x32
  stripBackPointers[2] = &secondFrameBuffer[FRAMEBUFFER_START + (OLED_WIDTH * 2)];
  stripBackPointers[3] = &secondFrameBuffer[FRAMEBUFFER_START + (OLED_WIDTH * 3)];
#endif /* OLED_128x32 */

  TickType_t totalDuration = TICKS_100MS * 5; // 500ms
  TickType_t duration      = 0;
  TickType_t start         = xTaskGetTickCount();
  uint8_t    offset        = 0;
  uint32_t   loopCounter   = 0;
  TickType_t startDraw     = xTaskGetTickCount();
  while (duration <= totalDuration) {
    loopCounter++;
    duration          = xTaskGetTickCount() - start;
    uint16_t progress = ((duration * 100) / totalDuration); // Percentage of the period we are through for animation
    progress          = easeInOutTiming(progress);
    progress          = lerp(0, OLED_WIDTH, progress);
    // Constrain
    if (progress > OLED_WIDTH) {
      progress = OLED_WIDTH;
    }

    // When forward, current contents move to the left out.
    // Otherwise the contents move to the right out.
    uint8_t oldStart    = forwardNavigation ? 0 : progress;
    uint8_t oldPrevious = forwardNavigation ? progress - offset : offset;

    // Content from the second framebuffer moves in from the right (forward)
    // or from the left (not forward).
    uint8_t newStart = forwardNavigation ? OLED_WIDTH - progress : 0;
    uint8_t newEnd   = forwardNavigation ? 0 : OLED_WIDTH - progress;

    offset = progress;

    memmove(&stripPointers[0][oldStart], &stripPointers[0][oldPrevious], OLED_WIDTH - progress);
    memmove(&stripPointers[1][oldStart], &stripPointers[1][oldPrevious], OLED_WIDTH - progress);

#ifdef OLED_128x32
    memmove(&stripPointers[2][oldStart], &stripPointers[2][oldPrevious], OLED_WIDTH - progress);
    memmove(&stripPointers[3][oldStart], &stripPointers[3][oldPrevious], OLED_WIDTH - progress);
#endif /* OLED_128x32 */

    memmove(&stripPointers[0][newStart], &stripBackPointers[0][newEnd], progress);
    memmove(&stripPointers[1][newStart], &stripBackPointers[1][newEnd], progress);

#ifdef OLED_128x32
    memmove(&stripPointers[2][newStart], &stripBackPointers[2][newEnd], progress);
    memmove(&stripPointers[3][newStart], &stripBackPointers[3][newEnd], progress);
#endif /* OLED_128x32 */

#ifdef OLED_128x32
    if (loopCounter % 2 == 0) {
      refresh();
    }
#else
    refresh(); // Now refresh to write out the contents to the new page
#endif /* OLED_128x32 */

    vTaskDelayUntil(&startDraw, TICKS_100MS / 7);
    buttonsReleased |= getButtonState() == BUTTON_NONE;
    if (getButtonState() != BUTTON_NONE && buttonsReleased) {
      memcpy(screenBuffer + FRAMEBUFFER_START, secondFrameBuffer + FRAMEBUFFER_START, sizeof(screenBuffer) - FRAMEBUFFER_START);
      refresh(); // Now refresh to write out the contents to the new page
      return;
    }
  }
  refresh(); // redraw at the end if required
#endif
}

void OLED::useSecondaryFramebuffer(bool useSecondary) {
  if (useSecondary) {
    setFramebuffer(secondFrameBuffer);
  } else {
    setFramebuffer(screenBuffer);
  }
}

/**
 * This assumes that the current display output buffer has the current on screen contents
 * Then the secondary buffer has the "new" contents to be slid up onto the screen
 * Sadly we cant use the hardware scroll as some devices with the 128x32 screens dont have the GRAM for holding both screens at once
 *
 * **This function blocks until the transition has completed or user presses button**
 */
void OLED::transitionScrollDown(const TickType_t viewEnterTime) {
#ifdef OLED_TRANSITIONS_INSTANT
  (void)viewEnterTime;
  showSecondaryFramebuffer();
#else
  TickType_t startDraw       = xTaskGetTickCount();
  bool       buttonsReleased = getButtonState() == BUTTON_NONE;

  for (uint8_t heightPos = 0; heightPos < OLED_HEIGHT; heightPos++) {
    // For each line, we shuffle all bits up a row
    for (uint8_t xPos = 0; xPos < OLED_WIDTH; xPos++) {
      const uint16_t firstStripPos  = FRAMEBUFFER_START + xPos;
      const uint16_t secondStripPos = firstStripPos + OLED_WIDTH;
#ifdef OLED_128x32
      // For 32 pixel high OLED's we have four strips to tailchain
      const uint16_t thirdStripPos  = secondStripPos + OLED_WIDTH;
      const uint16_t fourthStripPos = thirdStripPos + OLED_WIDTH;
      // Move the MSB off the first strip, and pop MSB from second strip onto the first strip
      screenBuffer[firstStripPos] = (screenBuffer[firstStripPos] >> 1) | ((screenBuffer[secondStripPos] & 0x01) << 7);
      // Now shuffle off the second strip
      screenBuffer[secondStripPos] = (screenBuffer[secondStripPos] >> 1) | ((screenBuffer[thirdStripPos] & 0x01) << 7);
      // Now shuffle off the third strip
      screenBuffer[thirdStripPos] = (screenBuffer[thirdStripPos] >> 1) | ((screenBuffer[fourthStripPos] & 0x01) << 7);
      // Now forth strip gets the start of the new buffer
      screenBuffer[fourthStripPos] = (screenBuffer[fourthStripPos] >> 1) | ((secondFrameBuffer[firstStripPos] & 0x01) << 7);
      // Now cycle all the secondary buffers

      secondFrameBuffer[firstStripPos]  = (secondFrameBuffer[firstStripPos] >> 1) | ((secondFrameBuffer[secondStripPos] & 0x01) << 7);
      secondFrameBuffer[secondStripPos] = (secondFrameBuffer[secondStripPos] >> 1) | ((secondFrameBuffer[thirdStripPos] & 0x01) << 7);
      secondFrameBuffer[thirdStripPos]  = (secondFrameBuffer[thirdStripPos] >> 1) | ((secondFrameBuffer[fourthStripPos] & 0x01) << 7);
      // Finally on the bottom row; we shuffle it up ready
      secondFrameBuffer[fourthStripPos] >>= 1;
#else
      // Move the LSB off the first strip, and pop MSB from second strip onto the first strip
      screenBuffer[firstStripPos] = (screenBuffer[firstStripPos] >> 1) | ((screenBuffer[secondStripPos] & 0x01) << 7);
      // Now shuffle off the second strip MSB, and replace it with the LSB of the secondary buffer
      screenBuffer[secondStripPos] = (screenBuffer[secondStripPos] >> 1) | ((secondFrameBuffer[firstStripPos] & 0x01) << 7);
      // Finally, do the shuffle on the second frame buffer
      secondFrameBuffer[firstStripPos] = (secondFrameBuffer[firstStripPos] >> 1) | ((secondFrameBuffer[secondStripPos] & 0x01) << 7);
      // Finally on the bottom row; we shuffle it up ready
      secondFrameBuffer[secondStripPos] >>= 1;
#endif /* OLED_128x32 */
    }
    buttonsReleased |= getButtonState() == BUTTON_NONE;
    if (getButtonState() != BUTTON_NONE && buttonsReleased) {
      // Exit early, but have to transition whole buffer
      memcpy(screenBuffer + FRAMEBUFFER_START, secondFrameBuffer + FRAMEBUFFER_START, sizeof(screenBuffer) - FRAMEBUFFER_START);
      refresh(); // Now refresh to write out the contents to the new page
      return;
    }
#ifdef OLED_128x32
    // To keep things faster, only redraw every second line
    if (heightPos % 2 == 0) {
      refresh(); // Now refresh to write out the contents to the new page
    }
#else
    refresh(); // Now refresh to write out the contents to the new page
#endif
    vTaskDelayUntil(&startDraw, TICKS_100MS / 7);
  }
#endif
}
/**
 * This assumes that the current display output buffer has the current on screen contents
 * Then the secondary buffer has the "new" contents to be slid down onto the screen
 * Sadly we cant use the hardware scroll as some devices with the 128x32 screens dont have the GRAM for holding both screens at once
 *
 * **This function blocks until the transition has completed or user presses button**
 */
void OLED::transitionScrollUp(const TickType_t viewEnterTime) {
#ifdef OLED_TRANSITIONS_INSTANT
  (void)viewEnterTime;
  showSecondaryFramebuffer();
#else
  TickType_t startDraw       = xTaskGetTickCount();
  bool       buttonsReleased = getButtonState() == BUTTON_NONE;

  for (uint8_t heightPos = 0; heightPos < OLED_HEIGHT; heightPos++) {
    // For each line, we shuffle all bits down a row
    for (uint8_t xPos = 0; xPos < OLED_WIDTH; xPos++) {
      const uint16_t firstStripPos  = FRAMEBUFFER_START + xPos;
      const uint16_t secondStripPos = firstStripPos + OLED_WIDTH;
#ifdef OLED_128x32
      // For 32 pixel high OLED's we have four strips to tailchain
      const uint16_t thirdStripPos  = secondStripPos + OLED_WIDTH;
      const uint16_t fourthStripPos = thirdStripPos + OLED_WIDTH;
      // We are shffling LSB's off the end and pushing bits down
      screenBuffer[fourthStripPos] = (screenBuffer[fourthStripPos] << 1) | ((screenBuffer[thirdStripPos] & 0x80) >> 7);
      screenBuffer[thirdStripPos]  = (screenBuffer[thirdStripPos] << 1) | ((screenBuffer[secondStripPos] & 0x80) >> 7);
      screenBuffer[secondStripPos] = (screenBuffer[secondStripPos] << 1) | ((screenBuffer[firstStripPos] & 0x80) >> 7);
      screenBuffer[firstStripPos]  = (screenBuffer[firstStripPos] << 1) | ((secondFrameBuffer[fourthStripPos] & 0x80) >> 7);

      secondFrameBuffer[fourthStripPos] = (secondFrameBuffer[fourthStripPos] << 1) | ((secondFrameBuffer[thirdStripPos] & 0x80) >> 7);
      secondFrameBuffer[thirdStripPos]  = (secondFrameBuffer[thirdStripPos] << 1) | ((secondFrameBuffer[secondStripPos] & 0x80) >> 7);
      secondFrameBuffer[secondStripPos] = (secondFrameBuffer[secondStripPos] << 1) | ((secondFrameBuffer[firstStripPos] & 0x80) >> 7);
      // Finally on the bottom row; we shuffle it up ready
      secondFrameBuffer[firstStripPos] <<= 1;
#else
      // We pop the LSB off the bottom row, and replace the MSB in that byte with the LSB of the row above
      screenBuffer[secondStripPos] = (screenBuffer[secondStripPos] << 1) | ((screenBuffer[firstStripPos] & 0x80) >> 7);
      // Move the LSB off the first strip, and pop MSB from second strip onto the first strip
      screenBuffer[firstStripPos] = (screenBuffer[firstStripPos] << 1) | ((secondFrameBuffer[secondStripPos] & 0x80) >> 7);

      // Finally, do the shuffle on the second frame buffer
      secondFrameBuffer[secondStripPos] = (secondFrameBuffer[secondStripPos] << 1) | ((secondFrameBuffer[firstStripPos] & 0x80) >> 7);
      // Finally on the bottom row; we shuffle it up ready
      secondFrameBuffer[firstStripPos] <<= 1;
#endif /* OLED_128x32 */
    }
    buttonsReleased |= getButtonState() == BUTTON_NONE;
    if (getButtonState() != BUTTON_NONE && buttonsReleased) {
      // Exit early, but have to transition whole buffer
      memcpy(screenBuffer + FRAMEBUFFER_START, secondFrameBuffer + FRAMEBUFFER_START, sizeof(screenBuffer) - FRAMEBUFFER_START);
      refresh(); // Now refresh to write out the contents to the new page
      return;
    }

#ifdef OLED_128x32
    // To keep things faster, only redraw every second line
    if (heightPos % 2 == 0) {
      refresh(); // Now refresh to write out the contents to the new page
    }
#else
    refresh(); // Now refresh to write out the contents to the new page
#endif
    vTaskDelayUntil(&startDraw, TICKS_100MS / 7);
  }
#endif
}

void OLED::setRotation(bool leftHanded) {
#ifdef OLED_FLIP
  leftHanded = !leftHanded;
#endif /* OLED_FLIP */
#if defined(OLED_BSP_DRIVER)
  if (inLeftHandedMode != leftHanded) {
    inLeftHandedMode = leftHanded;
    OLEDBSP::write(screenBuffer + FRAMEBUFFER_START, inLeftHandedMode);
  }
#else
#ifdef OLED_DISPLAY_OFFSET_QUIRK
  if (rotationInitialized && inLeftHandedMode == leftHanded) {
    return;
  }
  rotationInitialized = true;
#else
  if (inLeftHandedMode == leftHanded) {
    return;
  }
#endif /* OLED_DISPLAY_OFFSET_QUIRK */
#ifdef OLED_DISPLAY_OFFSET_QUIRK
  // Segment-remap, COM-scan-direction and vertical Display-Offset (0xD3) as a matched
  // triplet. On hardware with the new OLED panel, the panel requires remap 0xA1, COM 0xC8,
  // and offset 0x10 in normal orientation, and remap 0xA0, COM 0xC0, offset 0x30 in flipped
  // orientation. On older hardware, the panel requires remap 0xA0, COM 0xC8, offset 0x00
  // in normal orientation, and remap 0xA1, COM 0xC0, offset 0x00 in flipped orientation.
  // Both match the official Miniware TS101 firmware disassembly (routine at 0x080095ec).
  uint8_t remap;
  uint8_t offset;
  if (leftHanded) {
    // Normal orientation (OLED_FLIP inverted caller's false into true)
    remap                   = oledDetectedSegmentRemap;
    offset                  = oledDetectedDisplayOffset;
    OLED_Setup_Array[5].val = 0xC8;
  } else {
    // Flipped orientation (OLED_FLIP inverted caller's true into false)
    remap                   = oledDetectedSegmentRemap ^ 0x01;
    offset                  = (oledDetectedDisplayOffset == 0x00) ? 0x00 : (oledDetectedDisplayOffset ^ 0x20);
    OLED_Setup_Array[5].val = 0xC0;
  }
  OLED_Setup_Array[9].val = remap;
  OLED_Setup_Array[7].val = offset;
#else
#ifdef OLED_SEGMENT_MAP_REVERSED
  if (!leftHanded) {
    OLED_Setup_Array[9].val = 0xA1;
  } else {
    OLED_Setup_Array[9].val = 0xA0;
  }
#else
  if (leftHanded) {
    OLED_Setup_Array[9].val = 0xA1;
  } else {
    OLED_Setup_Array[9].val = 0xA0;
  }
#endif /* OLED_SEGMENT_MAP_REVERSED */
  // send command struct again with changes
  if (leftHanded) {
    OLED_Setup_Array[5].val = 0xC8; // c1?
  } else {
    OLED_Setup_Array[5].val = 0xC0;
  }
#endif /* OLED_DISPLAY_OFFSET_QUIRK */
#ifdef OLED_I2C_PER_BYTE_TRANSFERS
  // Sent as individual command-byte writes, in the same order they appear in
  // OLED_Setup_Array; the bulk 0x80-continuation path below is what leaves
  // this panel stuck on a partial refresh.
  i2c_send_command_byte(OLED_Setup_Array[5].val);
  i2c_send_command_byte(OLED_Setup_Array[6].val); // 0xD3, Set Display Offset
  i2c_send_command_byte(OLED_Setup_Array[7].val);
  i2c_send_command_byte(OLED_Setup_Array[9].val);
#else
  I2C_CLASS::writeRegistersBulk(DEVICEADDR_OLED, OLED_Setup_Array, sizeof(OLED_Setup_Array) / sizeof(OLED_Setup_Array[0]));
#endif /* OLED_I2C_PER_BYTE_TRANSFERS */
  osDelay(TICKS_10MS);
  inLeftHandedMode = leftHanded;

  screenBuffer[5] = inLeftHandedMode ? OLED_GRAM_START_FLIP : OLED_GRAM_START; // display is shifted by 32 in left handed
                                                                               // mode as driver ram is 128 wide
  screenBuffer[7] = inLeftHandedMode ? OLED_GRAM_END_FLIP : OLED_GRAM_END;     // End address of the ram segment we are writing to (96 wide)
  screenBuffer[9] = inLeftHandedMode ? 0xC8 : 0xC0;
  // Force a screen refresh
#ifdef OLED_I2C_PER_BYTE_TRANSFERS
  oled_bulk_write(0, 0, OLED_WIDTH, OLED_HEIGHT, screenBuffer + FRAMEBUFFER_START);
#else
  const int len = FRAMEBUFFER_START + (OLED_WIDTH * (OLED_HEIGHT / 8));
  I2C_CLASS::Transmit(DEVICEADDR_OLED, screenBuffer, len);
#endif /* OLED_I2C_PER_BYTE_TRANSFERS */
  osDelay(TICKS_10MS);
  checkDisplayBufferChecksum();
#endif /* OLED_BSP_DRIVER */
}

void OLED::setBrightness(uint8_t contrast) {
#ifdef OLED_BSP_DRIVER
  OLEDBSP::setBrightness(contrast);
#else
  if (OLED_Setup_Array[15].val != contrast) {
    OLED_Setup_Array[15].val = contrast;
#ifdef OLED_I2C_PER_BYTE_TRANSFERS
    i2c_send_command_byte(OLED_Setup_Array[14].val); // 0x81, contrast-control command
    i2c_send_command_byte(contrast);
#else
    I2C_CLASS::writeRegistersBulk(DEVICEADDR_OLED, &OLED_Setup_Array[14], 2);
#endif /* OLED_I2C_PER_BYTE_TRANSFERS */
  }
#endif /* OLED_BSP_DRIVER */
}

void OLED::setInverseDisplay(bool inverse) {
#ifdef OLED_BSP_DRIVER
  if (OLEDBSP::setInverse(inverse)) {
    OLEDBSP::write(screenBuffer + FRAMEBUFFER_START, inLeftHandedMode);
  }
#else
  uint8_t normalInverseCmd = inverse ? 0xA7 : 0xA6;
  if (OLED_Setup_Array[21].val != normalInverseCmd) {
    OLED_Setup_Array[21].val = normalInverseCmd;
#ifdef OLED_I2C_PER_BYTE_TRANSFERS
    i2c_send_command_byte(normalInverseCmd);
#else
    I2C_CLASS::I2C_RegisterWrite(DEVICEADDR_OLED, 0x80, normalInverseCmd);
#endif /* OLED_I2C_PER_BYTE_TRANSFERS */
  }
#endif /* OLED_BSP_DRIVER */
}

// A translated glyph is encoded as either one byte or a two-byte index.
static uint16_t nextGlyph(const uint8_t *&text) {
  if (*text <= 0xF0) {
    return *text++;
  }
  if (!text[1]) {
    return 0;
  }
  const uint16_t index = (text[0] - 0xF0) * 0xFF - 15 + text[1];
  text += 2;
  return index;
}

// print a string to the current cursor location, len chars MAX
void OLED::print(const char *const str, FontStyle fontStyle, uint8_t len, const uint8_t soft_x_limit) {
  const uint8_t *next = reinterpret_cast<const uint8_t *>(str);
  if (next[0] == 0x01) {
    fontStyle = FontStyle::LARGE;
    next++;
  }
  while (*next && len--) {
    const auto index = nextGlyph(next);
    if (!index) {
      return;
    }
    drawChar(index, fontStyle, soft_x_limit);
  }
}

#ifdef OLED_128x64
void OLED::printCompactMenuLabel(const char *string, int16_t x, uint8_t y, bool wrap) {
  constexpr int previewHeight  = 16;
  const auto   *text           = reinterpret_cast<const uint8_t *>(string);
  const bool    useLargeGlyphs = *text == 1;
  text += useLargeGlyphs;
  const int width  = useLargeGlyphs ? 10 : 6;
  const int height = useLargeGlyphs ? 16 : 8;
  setCursor(x, y);
  while (*text) {
    const auto index = nextGlyph(text);
    if (!index) {
      return;
    }
    if (index == 1 || cursor_x + width > OLED_WIDTH - 2) {
      if (!wrap || cursor_y + 2 * height > y + previewHeight) {
        return;
      }
      setCursor(x, cursor_y + height);
      if (index == 1) {
        continue;
      }
    }
    if (!useLargeGlyphs) {
      drawChar(index, FontStyle::TINY, x);
      continue;
    }

    // Large-only labels (notably CJK) need more pixels to stay legible.
    const auto *source = FontSectionInfo.font12_start_ptr + (index - 2) * 36;
    uint8_t     pixels[20]{};
    for (int col = 0; col < width; ++col) {
      const int      sourceCol = (2 * col + 1) * 12 / (2 * width);
      const uint32_t column    = source[sourceCol] | uint32_t(source[sourceCol + 12]) << 8 | uint32_t(source[sourceCol + 24]) << 16;
      // The native CJK glyph is 16 px tall and padded by four rows on either side.
      uint16_t compact = column >> 4;
      if (column & 0xF0000F) {
        compact = 0;
        for (int row = 0; row < height; ++row) {
          compact |= ((column >> ((2 * row + 1) * 24 / (2 * height))) & 1) << row;
        }
      }
      pixels[col]         = compact & 0xFF;
      pixels[col + width] = compact >> 8;
    }
    drawArea(cursor_x, cursor_y, width, height, pixels);
    cursor_x += width;
  }
}
#endif

/**
 * Prints a static string message designed to use the whole screen, starting
 * from the left edge at the given y offset.
 *
 * If the message starts with a newline (`\\x01`), the string starting from
 * after the newline is printed in the large font. Otherwise, the message
 * is printed in the small font.
 *
 * @param string The string message to be printed
 */
void OLED::printWholeScreen(const char *string, uint8_t y) {
  setCursor(0, y);
  if (string[0] == '\x01') {
    // Empty first line means that this uses large font (for CJK).
    OLED::print(string + 1, FontStyle::LARGE);
  } else {
    OLED::print(string, FontStyle::SMALL);
  }
}

// Print *F or *C - in font style of Small, Large (by default) or Extra based on input arg
void OLED::printSymbolDeg(const FontStyle fontStyle) {
  switch (fontStyle) {
  case FontStyle::EXTRAS:
    // Picks *F or *C in ExtraFontChars[] from Font.h
    OLED::drawSymbol(getSettingValue(SettingsOptions::TemperatureInF) ? 0 : 1);
    break;
  case FontStyle::LARGE:
    OLED::print(getSettingValue(SettingsOptions::TemperatureInF) ? LargeSymbolDegF : LargeSymbolDegC, fontStyle);
    break;
  case FontStyle::SMALL:
  default:
    OLED::print(getSettingValue(SettingsOptions::TemperatureInF) ? SmallSymbolDegF : SmallSymbolDegC, fontStyle);
    break;
  }
}

inline void stripLeaderZeros(char *buffer, uint8_t places) {
  // Removing the leading zero's by swapping them to SymbolSpace
  // Stop 1 short so that we dont blank entire number if its zero
  for (int i = 0; i < (places - 1); i++) {
    if (buffer[i] == 2) {
      buffer[i] = LargeSymbolSpace[0];
    } else {
      return;
    }
  }
}

void OLED::drawHex(uint32_t x, FontStyle fontStyle, uint8_t digits) {
  // print number to hex
  for (uint_fast8_t i = 0; i < digits; i++) {
    uint16_t value = (x >> (4 * (7 - i))) & 0b1111;
    drawChar(value + 2, fontStyle, 0);
  }
}

// maximum places is 5
void OLED::printNumber(uint16_t number, uint8_t places, FontStyle fontStyle, bool noLeaderZeros) {
  char buffer[7] = {0};

  if (places >= 5) {
    buffer[5] = 2 + number % 10;
    number /= 10;
  }
  if (places > 4) {
    buffer[4] = 2 + number % 10;
    number /= 10;
  }

  if (places > 3) {
    buffer[3] = 2 + number % 10;
    number /= 10;
  }

  if (places > 2) {
    buffer[2] = 2 + number % 10;
    number /= 10;
  }

  if (places > 1) {
    buffer[1] = 2 + number % 10;
    number /= 10;
  }

  buffer[0] = 2 + number % 10;
  if (noLeaderZeros) {
    stripLeaderZeros(buffer, places);
  }
  print(buffer, fontStyle);
}

void OLED::debugNumber(int32_t val, FontStyle fontStyle) {
  if (abs(val) > 99999) {
    OLED::print(LargeSymbolSpace, fontStyle); // out of bounds
    return;
  }
  if (val >= 0) {
    OLED::print(LargeSymbolSpace, fontStyle);
    OLED::printNumber(val, 5, fontStyle);
  } else {
    OLED::print(LargeSymbolMinus, fontStyle);
    OLED::printNumber(-val, 5, fontStyle);
  }
}

void OLED::drawSymbol(uint8_t symbolID) {
  // draw a symbol to the current cursor location
  drawChar(symbolID, FontStyle::EXTRAS, 0);
}

// Draw an area, but y must be aligned on 0/8 offset
void OLED::drawArea(int16_t x, int8_t y, uint8_t width, uint8_t height, const uint8_t *ptr) {
  // Splat this from x->x+width in two strides
  if (x <= -width) {
    return; // cutoffleft
  }
  if (x >= OLED_WIDTH) {
    return; // cutoff right
  }

  uint8_t visibleStart = 0;
  uint8_t visibleEnd   = width;

  // trimming to draw partials
  if (x < 0) {
    visibleStart -= x; // subtract negative value == add absolute value
  }
  if (x + width > OLED_WIDTH) {
    visibleEnd = OLED_WIDTH - x;
  }
  for (int row = 0; row < height / 8 && y / 8 + row < OLED_HEIGHT / 8; ++row) {
    const int page = y / 8 + row;
    if (page < 0) {
      continue;
    }
    memcpy(stripPointers[page] + (x + visibleStart), ptr + row * width + visibleStart, visibleEnd - visibleStart);
  }
}

// Draw an area, but y must be aligned on 0/8 offset
// For data which has octets swapped in a 16-bit word.
void OLED::drawAreaSwapped(int16_t x, int8_t y, uint8_t width, uint8_t height, const uint8_t *ptr) {
  // Splat this from x->x+width in two strides
  if (x <= -width) {
    return; // cutoffleft
  }
  if (x >= OLED_WIDTH) {
    return; // cutoff right
  }

  uint8_t visibleStart = 0;
  uint8_t visibleEnd   = width;

  // trimming to draw partials
  if (x < 0) {
    visibleStart -= x; // subtract negative value == add absolute value
  }
  if (x + width > OLED_WIDTH) {
    visibleEnd = OLED_WIDTH - x;
  }

  for (int row = 0; row < height / 8 && y / 8 + row < OLED_HEIGHT / 8; ++row) {
    const int page = y / 8 + row;
    if (page < 0) {
      continue;
    }
    for (uint8_t xx = visibleStart; xx < visibleEnd; xx++) {
      const int swapped           = xx ^ 1;
      stripPointers[page][x + xx] = ptr[(swapped < width ? swapped : xx) + row * width];
    }
  }
}

void OLED::fillArea(int16_t x, int8_t y, uint8_t wide, uint8_t height, const uint8_t value) {
  // Splat this from x->x+wide in two strides
  if (x <= -wide) {
    return; // cutoffleft
  }
  if (x >= OLED_WIDTH) {
    return; // cutoff right
  }

  uint8_t visibleStart = 0;
  uint8_t visibleEnd   = wide;

  // trimming to draw partials
  if (x < 0) {
    visibleStart -= x; // subtract negative value == add absolute value
  }
  if (x + wide > OLED_WIDTH) {
    visibleEnd = OLED_WIDTH - x;
  }

  for (int row = 0; row < height / 8 && y / 8 + row < OLED_HEIGHT / 8; ++row) {
    const int page = y / 8 + row;
    if (page < 0) {
      continue;
    }
    memset(stripPointers[page] + (x + visibleStart), value, visibleEnd - visibleStart);
  }
}

void OLED::drawFilledRect(uint8_t x0, uint8_t y0, uint8_t x1, uint8_t y1, bool clear) {
  // Ensure coordinates are within bounds
  if (x0 >= OLED_WIDTH || y0 >= OLED_HEIGHT || x1 >= OLED_WIDTH || y1 >= OLED_HEIGHT) {
    return;
  }

  // Calculate the height in rows
  uint8_t startRow  = y0 / 8;
  uint8_t endRow    = y1 / 8;
  uint8_t startMask = 0xFF << (y0 % 8);
  uint8_t endMask   = 0xFF >> (7 - (y1 % 8));

  for (uint8_t row = startRow; row <= endRow; row++) {
    uint8_t mask = 0xFF;
    if (row == startRow) {
      mask &= startMask;
    }
    if (row == endRow) {
      mask &= endMask;
    }

    for (uint8_t x = x0; x <= x1; x++) {
      if (clear) {
        stripPointers[row][x] &= ~mask;
      } else {
        stripPointers[row][x] |= mask;
      }
    }
  }
}

void OLED::drawHeatSymbol(uint8_t state) {
  // Draw symbol 14
  // Then draw over it, the bottom 5 pixels always stay. 8 pixels above that are
  // the levels masks the symbol nicely
  state /= 31; // 0-> 8 range
  // Then we want to draw down (16-(5+state)
  uint16_t cursor_x_temp = cursor_x;
  drawSymbol(14);
  /*
       / / / / /
      / / / / /
      +---------+
      |         |
      +---------+


      <- 14 px ->
      What we are doing is aiming to clear a section of the screen, down to the base depending on how much PWM we are using.
      Larger numbers mean more heat, so we clear less of the screen.
  */
  drawFilledRect(cursor_x_temp, 0, cursor_x_temp + 12, 2 + (8 - state), true);
}

bool OLED::isInitDone() { return initDone; }
