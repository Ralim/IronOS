/*
 * LIS2DH12.cpp
 *
 *  Created on: 27Feb.,2018
 *      Author: Ralim
 */

#include "LIS2DH12.hpp"
#include "cmsis_os.h"
#include "configuration.h"
#include <array>

static const ACCEL_I2C_CLASS::I2C_REG i2c_registers[] = {
#ifdef MODEL_PTS200
    {    LIS_CTRL_REG1,       0x37, 0}, // 25 Hz
    {    LIS_CTRL_REG2,       0x00, 0}, // Include gravity in the axis readings.
#else
    {LIS_CTRL_REG1, 0x17, 0}, // 1 Hz
    {LIS_CTRL_REG2, 0x08, 0}, // High-pass filtered axis readings.
#endif
    {    LIS_CTRL_REG3, 0b01100000, 0}, // Setup interrupt pins
#ifdef ACCEL_LIS_TEMP
    {    LIS_CTRL_REG4, 0b10001000, 0}, // BDU and high resolution
    {             0x1F,       0xC0, 0}, // Enable the temperature sensor
#else
    {LIS_CTRL_REG4, 0b00001000, 0}, // Block update mode off, HR on
#endif
    {    LIS_CTRL_REG5, 0b00000010, 0}, //
    {    LIS_CTRL_REG6, 0b01100010, 0},
    // Basically setup the unit to run, and enable 4D orientation detection
    {     LIS_INT2_CFG, 0b01111110, 0}, // setup for movement detection
    {     LIS_INT2_THS,       0x28, 0}, //
    {LIS_INT2_DURATION,         64, 0}, //
    {     LIS_INT1_CFG, 0b01111110, 0}, //
    {     LIS_INT1_THS,       0x28, 0}, //
    {LIS_INT1_DURATION,         64, 0}
};

bool LIS2DH12::initalize() { return ACCEL_I2C_CLASS::writeRegistersBulk(LIS2DH_I2C_ADDRESS, i2c_registers, sizeof(i2c_registers) / sizeof(i2c_registers[0])); }

bool LIS2DH12::getAxisReadings(int16_t &x, int16_t &y, int16_t &z) {
  std::array<int16_t, 3> sensorData;

  if (!ACCEL_I2C_CLASS::Mem_Read(LIS2DH_I2C_ADDRESS, 0xA8, reinterpret_cast<uint8_t *>(sensorData.data()), sizeof(sensorData))) {
    return false;
  }

  x = sensorData[0];
  y = sensorData[1];
  z = sensorData[2];
  return true;
}

bool LIS2DH12::detect() {
  if (!ACCEL_I2C_CLASS::probe(LIS2DH_I2C_ADDRESS)) {
    return false;
  }
  // Read chip id to ensure its not an address collision
  uint8_t id = 0;
  if (ACCEL_I2C_CLASS::Mem_Read(LIS2DH_I2C_ADDRESS, LIS2DH_WHOAMI_REG, &id, 1)) {
#ifdef ACCEL_LIS_CLONE
    return (id == LIS2DH_WHOAMI_ID) || (id == LIS2DH_CLONE_WHOAMI_ID);
#else
    return (id == LIS2DH_WHOAMI_ID);
#endif
  }
  return false; // cant read ID
}

bool LIS2DH12::isClone() {
#ifdef ACCEL_LIS_CLONE
  uint8_t id = 0;
  if (ACCEL_I2C_CLASS::Mem_Read(LIS2DH_I2C_ADDRESS, LIS2DH_WHOAMI_REG, &id, 1)) {
    return (id == LIS2DH_CLONE_WHOAMI_ID);
  }
#endif
  return false;
}
