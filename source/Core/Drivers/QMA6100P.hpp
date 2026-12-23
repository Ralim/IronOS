/*
 * QMA6100P.hpp
 *
 *  Driver for the QST QMA6100P 3-axis accelerometer.
 */

#ifndef CORE_DRIVERS_QMA6100P_HPP_
#define CORE_DRIVERS_QMA6100P_HPP_
#include "BSP.h"
#include "QMA6100P_defines.h"
#include "accelerometers_common.h"

class QMA6100P {
public:
  static bool        detect();
  static bool        initalize();
  static Orientation getOrientation();
  static void        getAxisReadings(int16_t &x, int16_t &y, int16_t &z);
};

#endif /* CORE_DRIVERS_QMA6100P_HPP_ */
