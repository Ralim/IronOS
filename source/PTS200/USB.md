# PTS200 USB control

Connect the iron directly to a computer and install `pyserial` with
`python -m pip install pyserial`. Run the following commands from `source/PTS200`.
If multiple ports are present, pass `--port PORT` before the command.

| Command after `python pts200_usb.py` | Function |
| --- | --- |
| `info` | Device and protocol version |
| `status` | Temperature, measured VBUS, requested and active supply, heater permission and reset reason |
| `motion` | Accelerometer samples and configured orientation |
| `screen display.png --scale 4` | Save an OLED screenshot |
| `press minus` | Send a button press. Accepts `plus`, `minus` or `center`, with optional `--hold`. |
| `settings` | Read PD voltage, power limit and heat logging setting |
| `set pd_volts 20` | Save a 9, 12, 15 or 20 V request for charger operation |
| `set power_limit_w 90` | Save a power limit in 5 W increments through 95 W. Zero removes the user limit. |
| `set heat_logging 1` | Enable logging. Use 0 to disable it. |
| `heat-runs` | List up to eight retained heating attempts, newest first |
| `heat-trace --run ID` | Read the samples from a selected heating attempt |
| `reboot` | Restart the firmware |
| `bootloader` | Restart into ESP32-S2 ROM download mode for esptool |

Settings writes require an idle USB connection. Heating is disabled on a detected
USB data host. If the ROM USB port does not appear, unplug the iron and reconnect
it while holding the centre button.

## Record a heating run

Open **Advanced settings → Heat log** and press **+** to switch between **Off**
and **On**. The setting is off on a fresh install and is saved across restarts.
Start heating on the charger. End soldering before unplugging to save the
final samples. Checkpoints are saved every five seconds and before raising
the power ceiling. Each run retains up to 640 samples. The trace reports
elapsed time, ADC counts, tip millivolts, filtered temperature, estimated
average heater power and the planned ceiling. Turning logging off stops new
writes and preserves saved runs.

## JSON-RPC settings access

The USB interface is CDC ACM using TinyUSB. The settings API accepts individual
JSON-RPC 2.0 requests with a numeric or string ID, one UTF-8 object per line.
ESP-IDF's cJSON library parses and writes the JSON. The Python tool uses
JSON-RPC for every command in the table. Method names match the command names,
except `setting` selects `settings.get` or `settings.set`. The firmware still
accepts the earlier protocol for existing scripts. Batch requests are not
implemented.

`press` takes `button` and optional Boolean `hold`. `set` takes `name` and
`value`. `heat-trace` takes an optional sample `offset` and returns pages of
up to 32 samples. `screen` returns framebuffer metadata and hexadecimal
chunks, which the Python tool assembles into a PNG.

Use `setting INDEX` to read any setting in the IronOS settings table, or
`setting INDEX VALUE` to save a bounded value. The indices and native units
are listed in `source/Core/Inc/Settings.h`. Keep the tool and firmware from
the same revision. For example, power limit has index 24 and uses watts.

```json
{"jsonrpc":"2.0","id":1,"method":"settings.get","params":{"index":24}}
{"jsonrpc":"2.0","id":2,"method":"settings.set","params":{"index":24,"value":90}}
```

The reply reports the index, stored value and inclusive bounds. Some settings
take effect on the next boot. The separate PTS200 logging flag remains
available through `settings` and `set heat_logging 0|1`.

Heating traces are stored in a dedicated flash partition. With logging
enabled, the firmware saves an increased power ceiling before allowing
the PID task to use it. The `next_limit_w` field records that ceiling.
The `heater_w` field estimates power over the preceding sample interval.

Use `heat-runs` to list up to eight separately retained attempts, newest first.
Use `heat-trace --run ID` to export a specific attempt. An attempt marked
incomplete has no saved normal stop. Its boot reset reason describes the
boot that preceded the attempt.
