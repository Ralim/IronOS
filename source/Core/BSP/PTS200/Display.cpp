#include "DisplayMapping.hpp"
#include "I2C_Wrapper.hpp"
#include "OLED.hpp"
#include "OLED_BSP.hpp"
#include "Pins.h"
#include "esp_log.h"
#include <atomic>
#include <cstring>

using namespace PTS200;

namespace {
constexpr uint8_t address = 0x3C << 1;
std::atomic<bool> displayReady{false};
uint8_t           inversionMask   = 0;
uint8_t           currentContrast = 0x2F;
static_assert(uiWidth == OLED_WIDTH && uiHeight == OLED_HEIGHT);

Panel                   panel        = Panel::SH1107;
portMUX_TYPE            snapshotLock = portMUX_INITIALIZER_UNLOCKED;
OLEDBSP::ScreenSnapshot snapshot{};
bool                    snapshotValid  = false;
uint8_t                 ssd1306Setup[] = {0, 0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0, 0x40, 0x8D, 0x14, 0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12, 0x81, 0x2F, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6};
// Commands for the QG-6428TSWKG01 panel used by the stock U8g2 setup.
uint8_t sh1107Setup[] = {0, 0xAE, 0xDC, 0, 0x81, 0x2F, 0x20, 0xA0, 0xC0, 0xA8, 0x7F, 0xD3, 0x60, 0xD5, 0x51, 0xD9, 0x22, 0xDB, 0x35, 0xB0, 0xDA, 0x12, 0xA4, 0xA6};

bool writePage(uint8_t page, uint8_t column, uint8_t *data, uint16_t size) {
  uint8_t commands[] = {0, static_cast<uint8_t>(0xB0 | page), static_cast<uint8_t>(0x10 | (column >> 4)), static_cast<uint8_t>(column & 0xF)};
  return FRToSI2C::Transmit(address, commands, sizeof(commands)) && FRToSI2C::Mem_Write(address, 0x40, data, size);
}

void sendCommand(uint8_t command) {
  if (!FRToSI2C::I2C_RegisterWrite(address, 0, command)) {
    displayReady = false;
  }
}
} // namespace

bool OLEDBSP::initialize() {
  displayReady = false;
  // Capture the manual override before the panel's reset delay.
  const bool forceSSD1306 = gpio_get_level(plusPin) == 0;
  const bool forceSH1107  = gpio_get_level(minusPin) == 0;
  ESP_ERROR_CHECK(gpio_set_level(displayReset, 0));
  ESP_ERROR_CHECK(gpio_set_direction(displayReset, GPIO_MODE_OUTPUT));
  vTaskDelay(pdMS_TO_TICKS(100));
  ESP_ERROR_CHECK(gpio_set_level(displayReset, 1));
  vTaskDelay(pdMS_TO_TICKS(100));
  if (!FRToSI2C::probe(address)) {
    ESP_LOGW("PTS200 OLED", "Display does not acknowledge address 0x3C");
    return false;
  }

  uint8_t         status       = 0xFF;
  const esp_err_t probe        = readDisplayStatus(status);
  const bool      readRejected = probe == ESP_ERR_INVALID_STATE || probe == ESP_ERR_INVALID_RESPONSE || probe == ESP_ERR_NOT_FOUND;
  panel                        = choosePanel(forceSH1107, forceSSD1306, readRejected, status);
  const bool ssd1306           = panel == Panel::SSD1306;
  ESP_LOGI("PTS200 OLED", "%s, %dx%d, status 0x%02X (%s)%s", ssd1306 ? "SSD1306" : "SH1107", uiWidth, uiHeight, status, esp_err_to_name(probe), forceSSD1306 != forceSH1107 ? ", manual override" : "");
  if (!FRToSI2C::Transmit(address, ssd1306 ? ssd1306Setup : sh1107Setup, ssd1306 ? sizeof(ssd1306Setup) : sizeof(sh1107Setup))) {
    return false;
  }
  uint8_t blank[128]{};
  for (int page = 0; page < pageCount(panel); ++page) {
    if (!writePage(page, 0, blank, pageWidth(panel))) {
      return false;
    }
  }
  displayReady = true;
  return true;
}

bool OLEDBSP::write(const uint8_t *frame, bool flipped) {
  const bool ssd1306 = panel == Panel::SSD1306;
  const int  width   = pageWidth(panel);
  const int  pages   = pageCount(panel);
  for (int page = 0; page < pages; page++) {
    uint8_t pixels[uiWidth];
    for (int column = 0; column < width; column++) {
      const uint8_t byte = ssd1306 ? ssd1306Byte(frame, page, column, flipped) : sh1107Byte(frame, page, column, flipped);
      pixels[column]     = byte ^ inversionMask;
    }
    if (!writePage(page, 0, pixels, width)) {
      displayReady = false;
      return false;
    }
  }
  taskENTER_CRITICAL(&snapshotLock);
  std::memcpy(snapshot.pixels.data(), frame, snapshot.pixels.size());
  snapshot.flipped  = flipped;
  snapshot.inverted = inversionMask != 0;
  snapshotValid     = true;
  taskEXIT_CRITICAL(&snapshotLock);
  return true;
}

void OLEDBSP::setEnabled(bool enabled) {
  sendCommand(enabled ? 0xAF : 0xAE);
  taskENTER_CRITICAL(&snapshotLock);
  snapshot.enabled = enabled;
  taskEXIT_CRITICAL(&snapshotLock);
}
bool OLEDBSP::setInverse(bool inverse) {
  // Apply inversion to the pixels transmitted for either panel.
  const uint8_t mask    = inverse ? 0xFF : 0;
  const bool    changed = inversionMask != mask;
  inversionMask         = mask;
  return changed;
}

void OLEDBSP::setBrightness(uint8_t contrast) {
  if (currentContrast == contrast) {
    return;
  }
  currentContrast    = contrast;
  uint8_t commands[] = {0, 0x81, contrast};
  if (!FRToSI2C::Transmit(address, commands, sizeof(commands))) {
    displayReady = false;
  }
}

bool OLEDBSP::ready() { return displayReady.load(); }

bool OLEDBSP::readScreen(ScreenSnapshot &result) {
  taskENTER_CRITICAL(&snapshotLock);
  const bool valid = snapshotValid && displayReady.load();
  if (valid) {
    result = snapshot;
  }
  taskEXIT_CRITICAL(&snapshotLock);
  return valid;
}
