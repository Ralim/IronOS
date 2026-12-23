#pragma once

#include "driver/gpio.h"
#include "esp_err.h"

namespace PTS200 {
constexpr gpio_num_t heaterPin    = GPIO_NUM_5;
constexpr gpio_num_t tipAdcPin    = GPIO_NUM_1;
constexpr gpio_num_t inputAdcPin  = GPIO_NUM_6;
constexpr gpio_num_t centerPin    = GPIO_NUM_0;
constexpr gpio_num_t plusPin      = GPIO_NUM_2;
constexpr gpio_num_t minusPin     = GPIO_NUM_4;
constexpr gpio_num_t buzzerPin    = GPIO_NUM_3;
constexpr gpio_num_t displayReset = GPIO_NUM_7;
constexpr gpio_num_t sda          = GPIO_NUM_8;
constexpr gpio_num_t scl          = GPIO_NUM_9;
constexpr gpio_num_t qcPlusPin    = GPIO_NUM_14;
constexpr gpio_num_t qcMinusPin   = GPIO_NUM_13;
constexpr gpio_num_t pdCfg0       = GPIO_NUM_16;
constexpr gpio_num_t pdCfg1       = GPIO_NUM_17;
constexpr gpio_num_t pdCfg2       = GPIO_NUM_18;

void      initBoard();
void      initI2C();
esp_err_t readDisplayStatus(uint8_t &status);
void      startSampling();
} // namespace PTS200
