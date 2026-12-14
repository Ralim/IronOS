#pragma once

#include <stdint.h>

namespace PTS200 {
bool    startUsbControl();
bool    usbHostSeen();
uint8_t remoteButtons();
void    selectUsbUpdateMode();
} // namespace PTS200
