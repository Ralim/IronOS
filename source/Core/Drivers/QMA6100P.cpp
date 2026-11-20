/*
 * QMA6100P.cpp
 *
 *  Driver for the QST QMA6100P 3-axis accelerometer.
 *  Init sequence and data format follow the QST datasheet and vendor driver.
 */

#include "QMA6100P.hpp"
#include "QMA6100P_defines.h"
#include "accelerometers_common.h"
#include <stdlib.h>

bool QMA6100P::detect() {
  if (!ACCEL_I2C_CLASS::probe(QMA6100P_ADDRESS)) {
    return false;
  }
  // Check the chip id in case another device answers on this address.
  uint8_t id = 0;
  if (!ACCEL_I2C_CLASS::Mem_Read(QMA6100P_ADDRESS, QMA6100P_REG_CHIP_ID, &id, 1)) {
    return false;
  }
  return id == QMA6100P_CHIP_ID;
}

// Init sequence from the QST vendor driver.
static const ACCEL_I2C_CLASS::I2C_REG i2c_registers[] = {
    {    QMA6100P_REG_SW_RESET, QMA6100P_SW_RESET_START, 20}, // start soft reset, wait 20ms
    {    QMA6100P_REG_SW_RESET,  QMA6100P_SW_RESET_STOP, 30}, // release reset, wait 30ms
    {          QMA6100P_REG_PM,   QMA6100P_PM_WAKE_MCLK,  0}, // wake mode, MCLK 51.2kHz
    {    QMA6100P_REG_TST0_ANA,   QMA6100P_TST0_ANA_VAL,  0}, // analog tuning (vendor)
    {     QMA6100P_REG_AFE_ANA,    QMA6100P_AFE_ANA_VAL,  0}, // analog front end (vendor)
    {    QMA6100P_REG_TST1_ANA,   QMA6100P_TST1_ANA_SET,  0}, // analog tuning set (vendor)
    {    QMA6100P_REG_TST1_ANA,   QMA6100P_TST1_ANA_CLR,  0}, // analog tuning clear (vendor)
    {QMA6100P_REG_RANGE_FILTER,       QMA6100P_RANGE_8G,  0}, // +/-8g full scale
    {  QMA6100P_REG_BAND_WIDTH,     QMA6100P_BW_DEFAULT,  0}, // default ODR / bandwidth
};

bool QMA6100P::initalize() { return ACCEL_I2C_CLASS::writeRegistersBulk(QMA6100P_ADDRESS, i2c_registers, sizeof(i2c_registers) / sizeof(i2c_registers[0])); }

void QMA6100P::getAxisReadings(int16_t &x, int16_t &y, int16_t &z) {
  uint8_t xyz[6] = {0};
  if (ACCEL_I2C_CLASS::Mem_Read(QMA6100P_ADDRESS, QMA6100P_REG_XOUT_LSB, xyz, 6) == false) {
    x = y = z = 0;
    return;
  }
  // 14-bit left-justified samples; arithmetic shift right-justifies and sign-extends.
  x = (int16_t)(((int16_t)((xyz[1] << 8) | xyz[0])) >> 2);
  y = (int16_t)(((int16_t)((xyz[3] << 8) | xyz[2])) >> 2);
  z = (int16_t)(((int16_t)((xyz[5] << 8) | xyz[4])) >> 2);
}

Orientation QMA6100P::getOrientation() {
  // Derived from the dominant gravity axis. Axis-to-hand mapping not yet verified on hardware.
  int16_t x = 0, y = 0, z = 0;
  getAxisReadings(x, y, z);

  int32_t ax = abs((int32_t)x);
  int32_t ay = abs((int32_t)y);
  int32_t az = abs((int32_t)z);

  if (az >= ax && az >= ay) {
    return Orientation::ORIENTATION_FLAT;
  }
  if (ax >= ay) {
    return (x < 0) ? Orientation::ORIENTATION_LEFT_HAND : Orientation::ORIENTATION_RIGHT_HAND;
  }
  return (y < 0) ? Orientation::ORIENTATION_LEFT_HAND : Orientation::ORIENTATION_RIGHT_HAND;
}
