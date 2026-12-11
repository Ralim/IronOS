# IronOS on the PTS200

This firmware targets the PTS200 with an ESP32-S2 and 4 MiB of flash. It uses the full 128×64 display and selects the SH1107 or SSD1306 driver at startup. The standard image includes heating, all available languages, USB-PD, QC, and standalone USB updates. It is built with ESP-IDF rather than the ARM/RISC-V build system.

## Build

Install ESP-IDF 5.5.3 with the `esp32s2` toolchain and activate its environment. In `source/PTS200`, run the following commands. `make pts200` in the repository root runs the firmware build.

```sh
python -m pip install -r ../../Translations/requirements.txt
idf.py -B build -D SDKCONFIG=build/sdkconfig build
esptool --chip esp32s2 merge-bin -o PTS200-IronOS.bin --flash-size 4MB \
  0x1000 build/bootloader/bootloader.bin \
  0x8000 build/partition_table/partition-table.bin \
  0xe000 build/ota_data_initial.bin \
  0x10000 build/IronOS-PTS200.bin
```

The full image includes the bootloader, partition table, initial OTA data and application. For an update of an existing IronOS installation, create an app-only UF2 with `idf.py -B build uf2-ota`. For a smaller multilingual image, set `-D 'IRONOS_LANGUAGES=DE;EN'`.

See the [installation and recovery guide](../../Documentation/Flashing/PTS200.md) and the [hardware test notes](HardwareValidation.md).

## Board tests

```sh
c++ -std=c++17 -Wall -Wextra -Werror -I ../Core/BSP/PTS200 \
  tests/board_logic.cpp -o build/board-logic-test
./build/board-logic-test
```

## USB control

On a computer, the normal firmware exposes `PTS200 Control` as a USB serial port. Install `pyserial` and run the tool from `source/PTS200`.

```sh
python -m pip install pyserial
python pts200_usb.py status
python pts200_usb.py screen pts200.png --scale 4
python pts200_usb.py press minus
python pts200_usb.py bootloader
```

The available commands are `info`, `status`, `motion`, `screen`, `press`, `reboot` and `bootloader`. The status response distinguishes requested voltage from the active heater supply. USB button commands require a 5 V data host, where heater output is locked off. USB restart commands require leaving soldering mode first. The ROM updater and the TinyUF2 update drive remain available for installing an image.

See the [USB control reference](USB.md) for all commands and logging instructions.
