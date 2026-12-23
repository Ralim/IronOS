#pragma once

#include "Supply.hpp"
#include "configuration.h"
#include <stdint.h>

namespace PTS200 {
constexpr uint32_t frameUs         = 100000;
constexpr int64_t  latestStartUs   = 3000;
constexpr uint32_t rmtResolutionHz = 400000;
constexpr uint32_t frameTicks      = uint64_t{frameUs} * rmtResolutionHz / 1000000;
constexpr unsigned pulseSlices     = 94;
constexpr uint16_t sliceTicks      = rmtResolutionHz / 1000;
constexpr uint16_t settlingMs      = 2;
constexpr uint8_t  maxDuty         = 255;
constexpr uint32_t waveformTicks   = pulseSlices * (sliceTicks - 1);
constexpr uint16_t fullFrameDuty   = (maxDuty * frameTicks + waveformTicks / 2) / waveformTicks;
static_assert(latestStartUs + pulseSlices * 1000 + settlingMs * 1000 < frameUs);

constexpr uint32_t profileOnTicks(uint16_t supplyMv) {
  // Preserve the on-time ceilings of the previous full-power PD profiles.
  constexpr uint32_t fullPowerTicks = 18 * (rmtResolutionHz / 200 - 1);
  return supplyMv == 20000 ? fullPowerTicks : fullPowerTicks * 170 / maxDuty;
}
static_assert(profileOnTicks(20000) <= waveformTicks);

constexpr uint16_t nextPowerLimitWatts(uint16_t watts) {
  if (watts >= MAX_POWER_LIMIT) {
    return 0;
  }
  const auto next = (watts / POWER_LIMIT_STEPS + 1) * POWER_LIMIT_STEPS;
  return next < MAX_POWER_LIMIT ? next : MAX_POWER_LIMIT;
}

constexpr uint16_t noTipMv               = UINT16_MAX;
constexpr int16_t  fallbackHandleTempX10 = 250;
constexpr int16_t  maxHandleTempX10      = 700;
constexpr int16_t  lisTemperatureX10(uint8_t msb) { return fallbackHandleTempX10 + 10 * (int(msb) - ((msb & 0x80) ? 256 : 0)); }
// Songguo 4.5.1 and this unit's saved PTS tip both use 200, 280 and 360 C.
constexpr int songguoTipUnits(int millivolts) {
  const int units = (4432 * millivolts + 296650) / 10000;
  return units < 20 ? 20 : units > 1000 ? 1000 : units;
}
constexpr int  songguoTipC(int units) { return units < 200 ? 15 + units * 185 / 200 : units; }
constexpr bool tipConnected(uint16_t millivolts) { return millivolts != noTipMv && songguoTipC(songguoTipUnits(millivolts)) <= 500; }

constexpr uint32_t powerLimitedOnTicks(uint32_t inputMv, uint16_t wattsX10, uint32_t maxOnTicks) {
  if (inputMv < 8000 || inputMv > 21000) {
    return 0;
  }
  const uint64_t ticks = uint64_t{wattsX10} * TIP_RESISTANCE * 10000 * frameTicks / (inputMv * inputMv);
  return ticks < maxOnTicks ? ticks : maxOnTicks;
}

constexpr uint16_t nominalPDLimitX10(uint16_t supplyMv) {
  const uint64_t watts = uint64_t{supplyMv} * supplyMv * profileOnTicks(supplyMv) / (10000ull * TIP_RESISTANCE * frameTicks);
  return watts < HARDWARE_MAX_WATTAGE_X10 ? watts : HARDWARE_MAX_WATTAGE_X10;
}

constexpr uint16_t estimatedHeaterWattsX10(uint32_t inputMv, uint64_t ticks, uint32_t elapsedUs) {
  if (!elapsedUs || inputMv > 21000) {
    return 0;
  }
  const uint64_t wattsX10 = uint64_t{inputMv} * inputMv * ticks * 100 / (uint64_t{TIP_RESISTANCE} * rmtResolutionHz * elapsedUs);
  return wattsX10 > UINT16_MAX ? UINT16_MAX : wattsX10;
}

constexpr uint16_t sliceOnTicks(uint32_t totalOnTicks, unsigned slice) { return totalOnTicks / pulseSlices + (slice < totalOnTicks % pulseSlices); }

constexpr uint32_t inputMillivolts(uint16_t adcMv) { return (adcMv * 313u + 5) / 10; }
constexpr int32_t  tipDeltaC(uint32_t microvolts) { return (microvolts * 5378u + 50000u) / 100000u; }

enum class HeatFault : uint8_t { None, StaleSample, InvalidSample, Display, LowTipSignal, HotTipSignal, Supply, SensorResponse };

// PID_v1 uses proportional-on-error with derivative on measurement and a
// 100 ms sample period. Songguo's output is inverted for its heater polarity.
class SongguoPid {
public:
  uint8_t update(int targetC, int measuredC) {
    if (targetC <= 0) {
      integral = 0;
      previous = measuredC;
      active   = false;
      return 0;
    }
    const int  error      = targetC - measuredC;
    const bool nearTarget = error > -30 && error < 30;
    integral              = clamp(integral + error * (nearTarget ? 30 : 5));
    const int derivative  = active ? measuredC - previous : 0;
    previous              = measuredC;
    active                = true;
    return clamp(1100 * error + integral - derivative * (nearTarget ? 5000 : 1000)) / 100;
  }

private:
  static constexpr int clamp(int value) { return value < 0 ? 0 : value > 25500 ? 25500 : value; }
  int                  integral = 0;
  int                  previous = 0;
  bool                 active   = false;
};

// Ramp in the heater adapter so a cold load cannot request full power on its
// first pulse. This is independent of the Songguo temperature controller.
constexpr uint16_t startupWattsX10(uint16_t supplyMv, bool sensorResponded, int64_t responseAgeUs) {
  if (!sensorResponded) {
    return 50;
  }
  if (supplyMv < 15000) {
    return 150;
  }
  if (supplyMv < 20000 || responseAgeUs < 2000000) {
    return 300;
  }
  if (responseAgeUs < 4000000) {
    return 400;
  }
  if (responseAgeUs < 6000000) {
    return 800;
  }
  return HARDWARE_MAX_WATTAGE_X10;
}

class HeaterFrame {
public:
  void sample(bool valid, uint16_t tipMv, uint32_t inputMv, uint16_t targetMv, bool displayReady, int64_t nowUs, uint16_t settingWatts, bool sensorResponded = true) {
    const auto reason = !valid                               ? HeatFault::InvalidSample
                        : !displayReady                      ? HeatFault::Display
                        : !tipConnected(tipMv)               ? HeatFault::HotTipSignal
                        : !voltageMatches(inputMv, targetMv) ? HeatFault::Supply
                                                             : HeatFault::None;
    if (heating && reason != HeatFault::None && firstFault == HeatFault::None) {
      firstFault = reason;
    }
    startUs                 = nowUs;
    armed                   = reason == HeatFault::None;
    const uint16_t selected = settingWatts && settingWatts < MAX_POWER_LIMIT ? settingWatts * 10 : HARDWARE_MAX_WATTAGE_X10;
    if (heating && sensorResponded && !responseSinceUs) {
      responseSinceUs = nowUs;
    }
    const auto startupLimit = startupWattsX10(targetMv, sensorResponded, responseSinceUs ? nowUs - responseSinceUs : 0);
    limitX10                = selected < startupLimit ? selected : startupLimit;
    allowedTicks            = powerLimitedOnTicks(inputMv, limitX10, profileOnTicks(targetMv));
  }

  uint16_t nextLimitX10() const { return armed ? limitX10 : 0; }
  void     refreshStart(int64_t nowUs) { startUs = nowUs; }
  void     inhibit() { armed = false; }

  HeatFault fault() const { return firstFault; }

  uint32_t takePulse(uint8_t duty, bool heatingRequested, int64_t nowUs) {
    const bool ready = armed && nowUs >= startUs && nowUs - startUs <= latestStartUs;
    armed            = false;
    if (!heatingRequested) {
      heating         = false;
      responseSinceUs = 0;
      firstFault      = HeatFault::None;
      return 0;
    }
    if (!ready || firstFault != HeatFault::None || !duty) {
      return 0;
    }
    const uint32_t requested = uint32_t{duty} * waveformTicks / maxDuty;
    const uint32_t ticks     = requested < allowedTicks ? requested : allowedTicks;
    heating |= ticks != 0;
    return ticks;
  }

private:
  int64_t   startUs         = 0;
  int64_t   responseSinceUs = 0;
  uint16_t  limitX10        = 0;
  uint32_t  allowedTicks    = 0;
  bool      armed           = false;
  bool      heating         = false;
  HeatFault firstFault      = HeatFault::None;
};
} // namespace PTS200
