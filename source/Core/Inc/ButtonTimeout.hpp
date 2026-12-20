#pragma once

#include "Buttons.hpp"
#include "Defines.h"
#include "Settings.h"
#include "main.hpp"

// Only use button inactivity after detection has finished. A working
// accelerometer with sensitivity set to zero is a deliberate user choice.
inline bool useButtonTimeouts() {
#ifdef MODEL_TS80P
  return DetectedAccelerometerVersion == AccelType::None;
#else
  return false;
#endif
}

inline bool buttonShutdownDue() {
  if (!useButtonTimeouts()) {
    return false;
  }
  const TickType_t minutes = getSettingValue(SettingsOptions::ShutdownTime);
  return minutes && (TickType_t)(xTaskGetTickCount() - lastButtonTime) >= minutes * TICKS_MIN;
}
