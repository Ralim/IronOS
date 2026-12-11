#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

typedef TaskHandle_t osThreadId;

// The IronOS call sites pass FreeRTOS ticks. The PTS200 runs at 1000 Hz.
static inline void osDelay(TickType_t ticks) { vTaskDelay(ticks); }
