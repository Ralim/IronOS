#include "DisplayMapping.hpp"
#include "HeaterFrame.hpp"
#include "OrientationFilter.hpp"
#include "UsbProtocol.hpp"
#include <array>
#include <cassert>
#include <cstdio>

using namespace PTS200;

static void testHeater() {
  assert(tipConnected(948)); // The stock curve still measures at 450 C.
  assert(!tipConnected(1100));
  static_assert(sliceTicks == 400 && settlingMs == 2);
  assert(nominalPDLimitX10(9000) == 121);
  assert(nominalPDLimitX10(12000) == 215);
  assert(nominalPDLimitX10(15000) == 337);
  assert(nominalPDLimitX10(20000) == 899);
  HeaterFrame frame;
  frame.sample(true, 948, 20000, 20000, true, 0, 90);
  assert(frame.takePulse(maxDuty, true, 0) == powerLimitedOnTicks(20000, 300, profileOnTicks(20000)));
  assert(frame.takePulse(maxDuty, true, 0) == 0);

  for (const auto &profile : pdProfiles) {
    const auto ticks = profileOnTicks(profile.millivolts);
    uint32_t distributedTicks = 0;
    for (unsigned i = 0; i < pulseSlices; ++i) {
      const auto onTicks = sliceOnTicks(ticks, i);
      assert(onTicks < sliceTicks);
      distributedTicks += onTicks;
    }
    assert(distributedTicks == ticks);
  }

  frame.sample(true, 1100, 20000, 20000, true, frameUs, 90);
  assert(frame.fault() == HeatFault::HotTipSignal);
  assert(frame.takePulse(maxDuty, true, frameUs) == 0);
  frame.sample(true, 300, 20000, 20000, true, 2 * frameUs, 90);
  assert(frame.takePulse(maxDuty, false, 2 * frameUs) == 0);
  assert(frame.fault() == HeatFault::None);
  frame.sample(true, 300, 20000, 20000, true, 3 * frameUs, 20);
  assert(frame.takePulse(maxDuty, true, 3 * frameUs) == powerLimitedOnTicks(20000, 200, profileOnTicks(20000)));
  frame.sample(true, 300, 5634, 20000, true, 4 * frameUs, 90);
  assert(frame.fault() == HeatFault::Supply);
  assert(frame.takePulse(maxDuty, true, 4 * frameUs) == 0);
  assert(startupWattsX10(20000, false, 9000000) == 50);
  assert(startupWattsX10(20000, true, 0) == 300);
  assert(startupWattsX10(20000, true, 2000000) == 400);
  assert(startupWattsX10(20000, true, 4000000) == 800);
  assert(startupWattsX10(20000, true, 6000000) == 950);
  HeaterFrame ramp;
  ramp.sample(true, 38, 20595, 20000, true, 0, 90, false);
  assert(ramp.takePulse(maxDuty, true, 0) == powerLimitedOnTicks(20595, 50, profileOnTicks(20000)));
  ramp.sample(true, 60, 20595, 20000, true, frameUs, 90);
  assert(ramp.takePulse(maxDuty, true, frameUs) == powerLimitedOnTicks(20595, 300, profileOnTicks(20000)));
  ramp.sample(true, 100, 20595, 20000, true, frameUs + 6000000, 90);
  assert(ramp.takePulse(maxDuty, true, frameUs + 6000000) == powerLimitedOnTicks(20595, 900, profileOnTicks(20000)));
  ramp.sample(true, 100, 20600, 20000, true, 2 * frameUs + 6000000, 0);
  const auto fullPulse = ramp.takePulse(maxDuty, true, 2 * frameUs + 6000000);
  assert(estimatedHeaterWattsX10(20600, fullPulse, frameUs) == 949);
  assert(fullPulse <= profileOnTicks(20000));
  SongguoPid controller;
  assert(controller.update(450, 350) == maxDuty);
  assert(controller.update(450, 451) == 0);
  assert(controller.update(0, 450) == 0);
  assert(controller.update(450, 449) > 0);
  assert(nextPowerLimitWatts(90) == 95 && nextPowerLimitWatts(95) == 0);
  assert(estimatedHeaterWattsX10(20000, 20000, 100000) == 500);
}

static void testPowerProfiles() {
  assert(decodeQCVoltage(90) == 0); // Default stored by the original port.
  assert(decodeQCVoltage(0) == 0);
  assert(decodeQCVoltage(65535) == 0);
  assert(nextQCVoltage(0) == 90);
  assert(nextQCVoltage(118) == 120);
  assert(nextQCVoltage(120) == 0);
  assert(encodeQCVoltage(119) == 0);
  for (uint16_t option = 90; option <= 120; option += 2) {
    assert(decodeQCVoltage(encodeQCVoltage(option)) == option);
  }

  const uint16_t nominal[] = {9000, 12000, 15000, 20000};
  const uint8_t expectedCfg[] = {0, 1, 3, 2};
  for (int index = 0; index < pdProfileCount; index++) {
    const auto &profile = pdProfiles[index];
    assert(profile.millivolts == nominal[index]);
    assert((profile.cfg2 * 2 + profile.cfg3) == expectedCfg[index]);
    assert(voltageMatches(nominal[index], profile.millivolts));
    assert(!voltageMatches(5000, profile.millivolts));
  }
  assert(selectSupply(2, 0).targetMv == 15000);
  assert(selectSupply(3, 0).pdIndex == 3);
  assert(selectSupply(4, 0).pdIndex == 3);
  assert(!(selectSupply(0, 0) == selectSupply(2, 0)));
  const auto qc = encodeQCVoltage(90);
  assert(selectSupply(3, qc).qc && selectSupply(3, qc).targetMv == 9000);
  assert(selectSupply(0, qc) == selectSupply(3, qc));
  assert(!(selectSupply(0, qc) == selectSupply(0, 0)));
  assert(!voltageMatches(9000, 0));
  assert(!voltageMatches(22000, 20000));
  assert(powerLimitedOnTicks(9000, 150, profileOnTicks(20000)) == 29629);
  assert(powerLimitedOnTicks(12000, 150, profileOnTicks(20000)) == 16666);
  assert(powerLimitedOnTicks(20000, 150, profileOnTicks(20000)) == 6000);
}

static void testStockCalibration() {
  assert(songguoTipUnits(38) == 46);
  assert(songguoTipC(songguoTipUnits(38)) == 57);
  assert(songguoTipC(songguoTipUnits(89)) == 78);

}

static void testVoltageReadout() {
  uint16_t display = stableVoltageX10(5634, 0);
  assert(display == 56);
  for (uint32_t sample : {5665u, 5571u, 5634u, 5665u, 5603u}) {
    display = stableVoltageX10(sample, display);
    assert(display == 56);
  }
  display = stableVoltageX10(5676, display);
  assert(display == 57);
  assert(stableVoltageX10(5640, display) == 57);
  assert(stableVoltageX10(5624, display) == 56);
  assert(stableVoltageX10(12001, display) == 120);
  assert(stableVoltageX10(0, display) == 0);

  VoltageReadout readout;
  assert(readout.update(5634) == 56);
  for (uint32_t sample : {5696u, 5634u, 5696u, 5696u, 5634u}) {
    assert(readout.update(sample) == 56);
  }
  assert(readout.update(5696) == 56);
  assert(readout.update(5696) == 56);
  assert(readout.update(5696) == 57);
  assert(readout.update(5603) == 57);
  assert(readout.update(5603) == 57);
  assert(readout.update(5603) == 56);
  assert(readout.update(9000) == 90);
  assert(readout.update(0) == 0);
}

static bool getPixel(const uint8_t *frame, int x, int y) { return (frame[(y / 8) * uiWidth + x] >> (y % 8)) & 1; }

static void testDisplay() {
  static_assert(uiWidth == 128 && uiHeight == 64);
  static_assert(pageWidth(Panel::SH1107) == 64 && pageCount(Panel::SH1107) == 16);
  static_assert(pageWidth(Panel::SSD1306) == 128 && pageCount(Panel::SSD1306) == 8);
  assert(sh1107Status(0x47));
  assert(sh1107Status(0x07));
  assert(!sh1107Status(0xFF));
  assert(choosePanel(false, false, false, 0x47) == Panel::SH1107);
  assert(choosePanel(false, false, true, 0xFF) == Panel::SSD1306);
  assert(choosePanel(false, false, false, 0xFF) == Panel::SH1107);
  assert(choosePanel(true, false, true, 0xFF) == Panel::SH1107);
  assert(choosePanel(false, true, false, 0x47) == Panel::SSD1306);
  std::array<uint8_t, uiWidth * uiHeight / 8> frame{};
  // Distinct corner bits also exercise the top and bottom of the native panels.
  frame.front() = 0x01;
  frame.back() = 0x80;
  assert(sh1107Byte(frame.data(), 0, 63, false) == 0x01);
  assert(sh1107Byte(frame.data(), 15, 0, false) == 0x80);
  assert(ssd1306Byte(frame.data(), 0, 0, false) == 0x01);
  assert(ssd1306Byte(frame.data(), 7, 127, false) == 0x80);
  frame.back() = 0;
  assert(sh1107Byte(frame.data(), 15, 0, true) == 0x80);
  assert(ssd1306Byte(frame.data(), 7, 127, true) == 0x80);
  for (unsigned i = 0; i < frame.size(); i++) {
    frame[i] = static_cast<uint8_t>((i * 73 + i / 3 * 91) ^ (i >> 2));
  }
  for (bool flipped : {false, true}) {
    for (int y = 0; y < uiHeight; y++) {
      for (int x = 0; x < uiWidth; x++) {
        const int effectiveX = flipped ? uiWidth - 1 - x : x;
        const int effectiveY = flipped ? uiHeight - 1 - y : y;
        const auto sh1107 = sh1107Byte(frame.data(), effectiveX / 8, uiHeight - 1 - effectiveY, flipped);
        assert(((sh1107 >> (effectiveX % 8)) & 1) == getPixel(frame.data(), x, y));
        const auto ssd1306 = ssd1306Byte(frame.data(), effectiveY / 8, effectiveX, flipped);
        assert(((ssd1306 >> (effectiveY % 8)) & 1) == getPixel(frame.data(), x, y));
      }
    }
  }
}

static void testOrientation() {
  OrientationFilter orientation;
  assert(!orientation.update(0).has_value());
  assert(!orientation.update(-13312).has_value());
  assert(!orientation.update(-13440).has_value());
  assert(orientation.update(-13056) == false);
  assert(!orientation.update(16384).has_value());
  assert(!orientation.update(5500).has_value());
  assert(!orientation.update(12768).has_value());
  assert(!orientation.update(13120).has_value());
  assert(orientation.update(14352) == true);
  assert(orientation.update(13520) == true);
  assert(!orientation.update(0).has_value());
  assert(!orientation.update(-9600).has_value());
  assert(!orientation.update(-10000).has_value());
  assert(orientation.update(-12000) == false);
}

static void testUsbControl() {
  using namespace PTS200::Usb;
  assert(parseRequest("@PTS200 1 status").command == Command::Status);
  assert(parseRequest("@PTS200 2 screen").command == Command::Screen);
  assert(parseRequest("@PTS200 3 bootloader").command == Command::Bootloader);
  const auto press = parseRequest("@PTS200 4 press minus hold\r");
  assert(press.command == Command::Press && press.buttons == 2 && press.hold);
  assert(parseRequest("@PTS200 5 press center").buttons == 3);
  assert(parseRequest("@PTS200 1 pd-probe 20").command == Command::Invalid);
  assert(parseRequest("@PTS200 1 wifi-scan 4142").command == Command::Invalid);
  assert(parseRequest("@PTS200 1 heat-info").command == Command::Invalid);
  assert(parseRequest("@PTS200 0 reboot").id == 0);
}

int main() {
  testHeater();
  testStockCalibration();
  testPowerProfiles();
  testVoltageReadout();
  testDisplay();
  testOrientation();
  testUsbControl();
  std::puts("PTS200 heater, power profiles, voltage readout, display and rotation checks passed");
}
