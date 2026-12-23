/*
 * preRTOS.c
 *
 *  Created on: 29 May 2020
 *      Author: Ralim
 */

#include "BSP.h"
#include "I2CBB1.hpp"
#include "I2CBB2.hpp"
#include "Pins.h"
#include "Setup.h"
#include <I2C_Wrapper.hpp>
#if defined(FS2711_CHECK_BOTH_I2C_BUSES) && POW_PD_EXT == 2
#include "FS2711.hpp"
#endif

#if defined(I2C_SOFT_BUS_1) || defined(I2C_SOFT_BUS_2)
static void softI2CGPIOInit(GPIO_TypeDef *sdaPort, uint16_t sdaPin, GPIO_TypeDef *sclPort, uint16_t sclPin) {
  // Set GPIO's to output open drain
  GPIO_InitTypeDef GPIO_InitStruct;
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_MEDIUM;
  GPIO_InitStruct.Mode  = GPIO_MODE_OUTPUT_OD;
  GPIO_InitStruct.Pull  = GPIO_PULLUP;
  GPIO_InitStruct.Pin   = sdaPin;
  HAL_GPIO_Init(sdaPort, &GPIO_InitStruct);
  GPIO_InitStruct.Pin = sclPin;
  HAL_GPIO_Init(sclPort, &GPIO_InitStruct);
}
#endif /* I2C_SOFT_BUS_1 || I2C_SOFT_BUS_2 */

void preRToSInit() {
  /* Reset of all peripherals, Initializes the Flash interface and the Systick.
   */
  HAL_Init();
  Setup_HAL(); // Setup all the HAL objects
  BSPInit();
#ifdef I2C_SOFT_BUS_1
  softI2CGPIOInit(SDA_GPIO_Port, SDA_Pin, SCL_GPIO_Port, SCL_Pin);
  I2CBB1::init();
#endif /* I2C_SOFT_BUS_1 */
#ifdef I2C_SOFT_BUS_2
  softI2CGPIOInit(SDA2_GPIO_Port, SDA2_Pin, SCL2_GPIO_Port, SCL2_Pin);
  I2CBB2::init();
#endif /* I2C_SOFT_BUS_2 */
#if defined(FS2711_CHECK_BOTH_I2C_BUSES) && POW_PD_EXT == 2
  // Detect and set FS2711 I2C bus num
  FS2711::detect_i2c_bus_num();
#endif /* defined(FS2711_CHECK_BOTH_I2C_BUSES) && POW_PD_EXT == 2 */
}
