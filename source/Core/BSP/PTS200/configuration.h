#pragma once
#include <stdint.h>

#define SOLDERING_TEMP               260
#define SLEEP_TEMP                   150
#define BOOST_TEMP                   50
#define BOOST_MODE_ENABLED           1
#define SLEEP_TIME                   6 // One minute
#define SHUTDOWN_TIME                5
#define AUTO_START_MODE              0
#define LOCKING_MODE                 0
#define COOLING_TEMP_BLINK           0
#define ORIENTATION_MODE             0
#define MAX_ORIENTATION_MODE         2
#define REVERSE_BUTTON_TEMP_CHANGE   0
#define TEMP_CHANGE_SHORT_STEP       5
#define TEMP_CHANGE_LONG_STEP        10
#define TEMP_CHANGE_SHORT_STEP_MAX   50
#define TEMP_CHANGE_LONG_STEP_MAX    90
#define MIN_BRIGHTNESS               1
#define MAX_BRIGHTNESS               101
#define BRIGHTNESS_STEP              25
#define DEFAULT_BRIGHTNESS           51
#define SENSITIVITY                  7
#define DETAILED_SOLDERING           0
#define DETAILED_IDLE                1
#define THERMAL_RUNAWAY_TIME_SEC     12
#define THERMAL_RUNAWAY_TEMP_C       3
#define DESCRIPTION_SCROLL_SPEED     0
#define ANIMATION_LOOP               1
#define ANIMATION_SPEED              settingOffSpeed_t::MEDIUM
#define TEMPERATURE_INF              0
#define CUT_OUT_SETTING              0
#define RECOM_VOL_CELL               33
#define POWER_PULSE_INCREMENT        1
#define POWER_PULSE_MAX              0
#define POWER_PULSE_WAIT_MAX         9
#define POWER_PULSE_DURATION_MAX     9
#define POWER_PULSE_DEFAULT          0
#define POWER_PULSE_WAIT_DEFAULT     4
#define POWER_PULSE_DURATION_DEFAULT 1

// Feed calibrated millivolts into IronOS's raw ADC interface. The 100x gain
// expresses calibration offsets in input microvolts, as on the other irons.
#define BSP_TIP_TEMPERATURE
#define ADC_MAX_READING           2500
#define ADC_VDD_MV                2500
#define OP_AMP_GAIN_STAGE         100
#define CALIBRATION_OFFSET        346
#define MIN_CALIBRATION_OFFSET    0
#define VOLTAGE_DIV               512
#define MIN_TEMP_C                50
#define MIN_TEMP_F                122
#define MAX_TEMP_C                450
#define MAX_TEMP_F                842
#define MIN_BOOST_TEMP_C          10
#define MIN_BOOST_TEMP_F          18
#define MAX_BOOST_SETTING         100
#define PID_TIM_HZ                10
#define PID_POWER_LIMIT           15
#define POWER_LIMIT               0
#define MAX_POWER_LIMIT           95
#define POWER_LIMIT_STEPS         5
#define HARDWARE_MAX_WATTAGE_X10  950
#define TIP_RESISTANCE            40 // Original PTS200 tip, 4 ohms
#define TIP_THERMAL_MASS          12
#define TIP_THERMAL_INERTIA       32
#define FILTER_DISPLAYED_TIP_TEMP 4

#define OLED_128x32 // Reuse the 128-pixel-wide fonts, icons and shared drawing functions.
#define OLED_128x64
#define OLED_TRANSITIONS_INSTANT
#define OLED_BSP_DRIVER
#define BUZZER_SETTING
#define POW_DC
#define POW_QC
#define POW_CH224K
#define QC_VOLTAGE_MIN     0
#define QC_VOLTAGE_MAX     376 // 12.0 V encoded for the PTS200
#define QC_VOLTAGE_DEFAULT 0
#define USB_PD_MODE_MAX    3
#define DC_MIN_VOLTAGE_X10 80
#define NEEDS_VBUS_PROBE   0
#define USB_PD_TIMEOUT     0
#define ACCEL_LIS
#define ACCEL_LIS_TEMP
#define ACCEL_I2C_CLASS FRToSI2C
#define CANT_DIRECT_READ_SETTINGS
