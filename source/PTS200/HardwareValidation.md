# PTS200 hardware validation

Tests used one PTS200 with an ESP32-S2, 4 MiB of flash, an SH1107 display, a
LIS2DH12 accelerometer and the nominal 4 Ω tip supplied with the iron. The
test setup used a 140 W USB-PD power supply from China and an Apple USB-C
cable. The four-row display, buttons and automatic rotation were verified
on this unit. The SSD1306 path has host tests for controller selection and
pixel mapping. Hardware validation with an SSD1306 and tests with other
tips are pending.

## Heating tests at 20 V

| Power limit | Observation |
| --- | --- |
| 45 W | Both PWM frequencies from the comparison reached 350 °C and 450 °C. Both held 450 °C in the recorded runs. |
| 75 W | The 1 kHz build reached 350 °C in about 14 seconds, similar to the earlier 200 Hz measurement. Peak estimated heater power was 73.1 W. |
| 85 W | The iron restarted with 1 kHz PWM. The last saved sample at 6.32 s recorded 185 °C, the newly released 85 W ceiling and an estimated 77.5 W over the preceding sample interval. The peak recorded estimate was 77.8 W. |

The tests establish operation at 75 W on this setup. The configured 95 W
maximum is a firmware ceiling. Stability at that power depends on the
particular iron, tip, cable and supply.

## Heating control and power estimates

The PTS200 port implements the Songguo 4.5.1 temperature conversion,
trimmed eight-sample measurement, 5% smoothing, nominal tip calibration and
PID gains. The control frame is approximately 100 ms. The heater uses
1 kHz PWM at all supported supply voltages, with a 2 ms settling delay
before temperature sampling. The same temperature calibration applies
across the PD profiles. The firmware assumes the supplied 4 Ω tip.

On the test unit the reading stayed around 57 °C at the ADC floor. Above
that floor, a warm tip produced a reading immediately after reconnecting.
The startup power limit stays at up to 5 W until the sensor responds.
At 20 V the ramp then passes through 30 W, 40 W and 80 W, bounded by the
selected limit and the maximum permitted heater on-time.

The menu and heat trace estimate average heater power from VBUS, heater
on-time and nominal tip resistance. Input power and instantaneous peak
current require independent measurements. The CH224K GPIO interface
requests fixed PD voltages. It provides no charger identity or current limit.

## Source attribution

The PTS200 integration adapts tip sensing, calibration and heater control
from [Songguo-PTS200 v4.5.1 by Eddddddddy](https://github.com/Eddddddddy/Songguo-PTS200/blob/15b91b0331815d6d70531226ab7aa8b8f6d533a3/SolderingPen_ESP32S2/SolderingPen_ESP32S2.ino).
The original firmware uses [Brett Beauregard's Arduino PID library](https://github.com/br3ttb/Arduino-PID-Library).
The IronOS implementation follows that controller's proportional and derivative conventions.

Additional hardware references are [ESPIron-PTS200 by vortigont](https://github.com/vortigont/ESPIron-PTS200/tree/de0296d313d4d341e3f22d6f9515dcb3dc461fea)
and [IronOS issue #1846](https://github.com/Ralim/IronOS/issues/1846).
