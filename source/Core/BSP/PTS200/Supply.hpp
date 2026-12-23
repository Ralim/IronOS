#pragma once

#include <stdint.h>

namespace PTS200 {
struct PDProfile {
  uint16_t millivolts;
  bool     cfg2;
  bool     cfg3;
};

inline constexpr PDProfile pdProfiles[] = {
    { 9000, false, false},
    {12000, false,  true},
    {15000,  true,  true},
    {20000,  true, false}
};
inline constexpr uint8_t pdProfileCount = sizeof(pdProfiles) / sizeof(pdProfiles[0]);
// Older PTS200 single-language images stored 90 in this otherwise unused
// setting. A separate encoding ensures updating never selects QC by accident.
constexpr uint16_t qcStorageOffset = 256;
constexpr uint16_t qcMinX10        = 90;
constexpr uint16_t qcMaxX10        = 120;
constexpr uint16_t qcStepX10       = 2;
constexpr uint32_t vbusToleranceMv = 1000;

constexpr bool     validQCVoltage(uint16_t voltageX10) { return voltageX10 >= qcMinX10 && voltageX10 <= qcMaxX10 && voltageX10 % qcStepX10 == 0; }
constexpr uint16_t nextQCVoltage(uint16_t voltageX10) { return !validQCVoltage(voltageX10) ? qcMinX10 : voltageX10 < qcMaxX10 ? voltageX10 + qcStepX10 : 0; }
constexpr uint16_t decodeQCVoltage(uint16_t encoded) { return encoded > qcStorageOffset && validQCVoltage(encoded - qcStorageOffset) ? encoded - qcStorageOffset : 0; }
constexpr uint16_t encodeQCVoltage(uint16_t voltageX10) { return validQCVoltage(voltageX10) ? voltageX10 + qcStorageOffset : 0; }
struct SupplySelection {
  uint16_t targetMv;
  bool     qc;
  uint8_t  pdIndex;

  constexpr bool operator==(const SupplySelection &other) const { return targetMv == other.targetMv && qc == other.qc; }
};

constexpr uint8_t normalisePDProfile(uint16_t index) {
  // Index 4 was the second 20 V entry in previous PTS200 builds.
  return index < pdProfileCount ? index : index == 4 ? 3 : 0;
}

constexpr SupplySelection selectSupply(uint16_t pdIndex, uint16_t encodedQcVoltage) {
  const uint16_t qcVoltageX10 = decodeQCVoltage(encodedQcVoltage);
  if (qcVoltageX10) {
    return {uint16_t(qcVoltageX10 * 100), true, 0};
  }
  const uint8_t index = normalisePDProfile(pdIndex);
  return {pdProfiles[index].millivolts, false, index};
}

constexpr bool voltageMatches(uint32_t actualMv, uint16_t targetMv) {
  return targetMv >= 9000 && targetMv <= 20000 && actualMv >= targetMv - vbusToleranceMv && actualMv <= targetMv + vbusToleranceMv;
}

constexpr uint16_t roundedVoltageX10(uint32_t millivolts) { return (millivolts + 50u) / 100u; }

constexpr uint16_t stableVoltageX10(uint32_t millivolts, uint16_t previousX10) {
  // Extend each tenth's rounding interval by 25 mV in either direction.
  constexpr uint32_t halfWindowMv = 75;
  const uint32_t     previousMv   = previousX10 * 100u;
  if (millivolts && previousX10 && millivolts + halfWindowMv >= previousMv && millivolts <= previousMv + halfWindowMv) {
    return previousX10;
  }
  return roundedVoltageX10(millivolts);
}

class VoltageReadout {
public:
  uint16_t update(uint32_t millivolts) {
    const uint16_t next = stableVoltageX10(millivolts, shown);
    // Apply startup, lost readings and changes larger than one tenth immediately.
    if (!millivolts || !shown || next > shown + 1 || next + 1 < shown) {
      shown = next;
      count = 0;
    } else if (next == shown) {
      count = 0;
    } else {
      if (next != candidate) {
        candidate = next;
        count     = 0;
      }
      if (++count == 3) {
        shown = next;
        count = 0;
      }
    }
    return shown;
  }

private:
  uint16_t shown     = 0;
  uint16_t candidate = 0;
  uint8_t  count     = 0;
};

uint32_t measuredInputMillivolts();
uint16_t activeSupplyMillivolts();
void     initSupply();
void     initSupplyChanges();
void     applySupplySettings();
void     finishSupplyStartup(bool onDataHost, bool coldBoot);
} // namespace PTS200
