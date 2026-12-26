# BeeBox old boards: Wi-Fi diagnostics (same network)

Firmware plus a laptop dashboard for the boards already in hand: the Main Controller from the EasyEDA project `mc+splitter+WATCH` with one Sensor Patch from `SensorPatch_Final`, document `PCB1`. The RTC and microphones are not fitted and are never required.

The board joins Wi-Fi and serves its measurements. The dashboard, opened on a laptop **on the same network**, shows them live. It does not work across different networks.

**Status.** The firmware compiles for the ESP32-S3 with no warnings; all 22 GPIO numbers were checked by script against the Main Controller netlist; the data format was checked on a PC; the dashboard was tested in a browser against a mock board. Nothing here has run on the real boards yet.

## 1. Flash the board (operator)

Wiring: one 16-way FPC cable from Main Controller `FPC1` to the patch input `FPC301`; USB-C to the PC.

Arduino IDE: open `old_boards_wifi_diag/old_boards_wifi_diag.ino` (keep `diag_status.h` beside it). Install the "esp32" package by Espressif Systems.

| Setting | Value |
|---|---|
| Board | ESP32S3 Dev Module |
| USB CDC On Boot | **Enabled** |
| PSRAM | **Disabled** |
| Flash Mode | QIO 80 MHz |
| Partition Scheme | Default 4MB with spiffs, or any larger |

PlatformIO: from this folder, `pio run -t upload`, then `pio device monitor`.

## 2. Put the board on Wi-Fi (operator)

Open the serial monitor at 115200 baud.

1. Send `w`.
2. Type the network name, Enter.
3. Type the password, Enter.
4. Wait for `Wi-Fi connected. Dashboard address: 192.168.x.x` and pass that address on.

The network must be 2.4 GHz with a normal password. Enterprise logins and guest networks with a login page will not work. The name and password are stored in the chip only; they are not in the source and are never sent out. Send `f` to erase them.

Other commands: `i` address and signal, `t` pin self-test, `c` chain port off / on, `?` help.

## 3. Open the dashboard (laptop on the same network)

Open `dashboard/index.html` in a browser (double-click it). Type the board address and press Connect. `beebox.local` also works where the network supports it.

The dashboard reads the board once per second. If the board stops answering, the header says so and for how long; the values shown are then old.

## What it shows

| Card | Content |
|---|---|
| Findings | Plain-language diagnosis written by the firmware from everything below |
| Main Controller sensor | Temperature, humidity, bus line levels, devices found, good and failed reading counts |
| Sensor Patch sensor | The same on the separate chain bus |
| Chain port | Power and fault state, PATCH_ID voltage idle and selected, whether patch 1 answers the select line |
| LEDs | Level the firmware drives on each LED pin and the level read back; buttons to hold all off or all on |
| Power and resets | Last reset cause (brownout, watchdog, crash), boot / brownout / crash counters, USB, battery, charger |
| Pin self-test | Each chain line tested for stuck low, stuck high and shorts to its neighbour; each LED net tested with the ESP32 pin released |
| Event log | Last 24 events: boot, Wi-Fi, sensor and chain changes |

### Checking the stuck LEDs

1. Press **Hold all off**. The firmware drives GPIO39, 40 and 41 LOW.
2. Look at the board. An LED that is still lit is lit by hardware, not firmware.
3. The self-test rows "LED net, pin released" confirm it from the board's side: `reads HIGH` means another source feeds that LED.

LED1 (power) is wired to the 3.3 V rail and the patch LED follows the patch select line. Neither is on a GPIO, so the board cannot report them.

## Limits

- A board that does not boot or cannot join Wi-Fi sends nothing. Use the serial monitor then; the one-line report per cycle is still printed there.
- The 3.3 V rail is not measured. Only a brownout reset shows that it dipped.
- Regulator and charger power-good are on GPIO36/37, which the module needs for its PSRAM, so they are not read.
- Wi-Fi transmit bursts draw several hundred milliamps. On a weak supply this firmware can brown out where the serial-only firmware in `../old_boards_bringup/` does not.
- There is no password on the board's web page. Anyone on the same network can read the data and press the buttons.

## Trying the dashboard without hardware

```
python test/mock_board.py test/sample.json 8765
```

Then connect the dashboard to `127.0.0.1:8765`.
