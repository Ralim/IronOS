#include "ui_drawing.hpp"
#ifdef OLED_128x64
#include "power.hpp"
#ifdef MODEL_PTS200
#endif

extern uint8_t buttonAF[sizeof(buttonA)];
extern uint8_t buttonBF[sizeof(buttonB)];
extern uint8_t disconnectedTipF[sizeof(disconnectedTip)];

namespace {
constexpr auto statusFont = FontStyle::SMALL;
constexpr int  rowHeight  = 16;
constexpr int  secondRow  = rowHeight;
constexpr int  thirdRow   = 2 * rowHeight;
constexpr int  fourthRow  = 3 * rowHeight;

void drawTipRow(uint8_t heat, bool hasTip, bool blink) {
  OLED::setCursor(0, 0);
  OLED::drawHeatSymbol(heat);
  OLED::setCursor(24, 0);
  if (!hasTip) {
    OLED::print(SmallSymbolMinus, statusFont);
    OLED::print(SmallSymbolMinus, statusFont);
    OLED::printSymbolDeg(statusFont);
  } else if (!blink || xTaskGetTickCount() % TICKS_SECOND >= TICKS_SECOND * 3 / 10) {
    ui_draw_tip_temperature(true, statusFont);
  }
}

void drawTargetRow(int y, bool boost) {
  // Arrow into the setpoint, located at the same x position as the tip icon.
  OLED::drawFilledRect(2, y + 7, 11, y + 8, false);
  for (int step = 0; step < 4; ++step) {
    OLED::drawFilledRect(11 + step, y + 4 + step, 11 + step, y + 11 - step, false);
  }
  OLED::setCursor(24, y);
  OLED::printNumber(getSettingValue(boost ? SettingsOptions::BoostTemp : SettingsOptions::SolderingTemp), 3, statusFont);
  OLED::printSymbolDeg(statusFont);
  if (boost) {
    OLED::print(SmallSymbolPlus, statusFont);
  }
}

void drawVoltageRow() {
  OLED::setCursor(0, thirdRow);
  OLED::print(SmallSymbolVBus, statusFont);
  OLED::setCursor(64, thirdRow);
  printVoltage();
  OLED::print(SmallSymbolVolts, statusFont);
}

void printHandleTemperature() {
  const int temperatureX10 = getHandleTemperature(0);
  if (temperatureX10 < 0) {
    OLED::print(SmallSymbolMinus, statusFont);
  }
  const unsigned magnitude = temperatureX10 < 0 ? -temperatureX10 : temperatureX10;
  OLED::printNumber(magnitude / 10, 2, statusFont);
  OLED::print(SmallSymbolDot, statusFont);
  OLED::printNumber(magnitude % 10, 1, statusFont);
  OLED::print(SmallSymbolDegC, statusFont);
}

void drawSolderingStatus(bool boost, bool detailed) {
  const uint32_t wattsX10 = x10WattHistory.average();
  const int32_t  limitX10 = getX10WattageLimits();
  const uint8_t  heat     = limitX10 > 0 && wattsX10 < uint32_t(limitX10) ? wattsX10 * 255 / limitX10 : (wattsX10 ? 255 : 0);
  drawTipRow(heat, !isTipDisconnected(), false);
  drawTargetRow(secondRow, boost);
  drawVoltageRow();
  OLED::setCursor(0, fourthRow);
  if (!detailed) {
    OLED::print(DebugMenu[3], statusFont);
  }
  OLED::printNumber(wattsX10 / 10, 2, statusFont);
  OLED::print(SmallSymbolDot, statusFont);
  OLED::printNumber(wattsX10 % 10, 1, statusFont);
  OLED::print(SmallSymbolWatts, statusFont);
  if (detailed) {
    OLED::setCursor(72, fourthRow);
    printHandleTemperature();
  }
}
} // namespace

void ui_draw_homescreen_detailed(TemperatureType_t tipTemp) {
  const bool hasTip = !isTipDisconnected();
  const bool blink  = getSettingValue(SettingsOptions::CoolingTempBlink) && tipTemp > 55;
  drawTipRow(0, hasTip, blink);
  drawTargetRow(secondRow, false);
  if (!hasTip) {
    OLED::drawArea(72, 0, 56, 32, disconnectedTip);
  }
  drawVoltageRow();
  OLED::setCursor(0, fourthRow);
  OLED::print(DebugMenu[6], statusFont, 3);
  OLED::setCursor(64, fourthRow);
  printHandleTemperature();
}

void ui_draw_homescreen_simplified(TemperatureType_t tipTemp) {
  const bool hasTip  = !isTipDisconnected();
  const bool rotated = OLED::getRotation();
  const int  tipX    = rotated ? 72 : 0;
  OLED::drawArea(tipX, 0, 56, 32, hasTip ? (rotated ? buttonAF : buttonA) : (rotated ? disconnectedTipF : disconnectedTip));
  OLED::drawArea(rotated ? 0 : 72, 0, 56, 32, rotated ? buttonBF : buttonB);
  drawVoltageRow();
  if (hasTip && tipTemp > 55) {
    OLED::setCursor(24, fourthRow);
    if (!getSettingValue(SettingsOptions::CoolingTempBlink) || xTaskGetTickCount() % TICKS_SECOND >= TICKS_SECOND * 3 / 10) {
      ui_draw_tip_temperature(true, statusFont);
    }
  } else {
    drawTargetRow(fourthRow, false);
  }
}

void ui_draw_soldering_basic_status(bool boost) { drawSolderingStatus(boost, false); }

void ui_draw_soldering_power_status(bool boost) { drawSolderingStatus(boost, true); }
#endif
