#pragma once
#include "HeaterFrame.hpp"
namespace PTS200 {
struct HeatSample {
  uint32_t elapsedMs;
  int16_t  raw;
  int16_t  tipMv;
  int16_t  filteredC;
  uint16_t heaterWattsX10;
  uint16_t nextLimitX10;
};
inline constexpr uint32_t heatRunSlots = 8;
struct HeatTrace {
  uint32_t   run;
  uint32_t   resetReason;
  uint32_t   completed;
  uint32_t   count;
  HeatSample samples[640];
};
bool     heatLoggingEnabled();
void     loadHeatLogging();
bool     setHeatLogging(bool enabled);
bool     saveHeatTrace(const HeatTrace &trace);
bool     readHeatTrace(HeatTrace &trace, uint32_t run = 0);
uint32_t latestHeatRun();
} // namespace PTS200
