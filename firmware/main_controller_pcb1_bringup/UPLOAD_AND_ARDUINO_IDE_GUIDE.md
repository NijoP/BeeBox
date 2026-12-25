# Main Controller PCB1 — upload and Arduino IDE guide

For the Main Controller board made from the EasyEDA project `mc+splitter+WATCH`, document `PCB1`.

| Sketch | What it is for |
|---|---|
| `blink_test/blink_test.ino` | First test. Blinks LED3 (red) and prints a heartbeat. No I2C, no libraries. |
| `main_controller_bringup/main_controller_bringup.ino` | Second test. Reads the on-board temperature/humidity sensor and reports the board's status. The sensor-chain port stays switched off. |

**Status of this firmware.** Both sketches compile for the ESP32-S3 and passed a host-side dry run and a pin check against the board's netlist (see [Verification](#verification)). Neither has been run on the real board yet. The first upload is itself a test: if something differs from this guide, write down exactly what you saw.

## Board facts you need

- Module on the board: **ESP32-S3-WROOM-1-N16R8** (marking `MCN16R8`): 16 MB flash, 8 MB octal PSRAM.
- Programming is through the board's own USB-C port. There is no USB-to-serial chip and no auto-reset circuit.
- **SW1 (reset) has been removed.** All three push buttons on this board are wired so that they are closed all the time.
- **SW2 (boot) must be removed before the sketch can run.** While it is fitted, GPIO0 is held low and the chip goes into download mode on every reset. An upload can succeed and the sketch still never starts.
- **SW3 (power) stays fitted and untouched.** Its fault keeps the 3.3 V regulator enabled.
- Not fitted: microphone U7 and RTC U9. Neither sketch uses them.

| LED | Connected to | Logic |
|---|---|---|
| LED1 | 3.3 V rail through R25 | Power LED. On whenever the board is powered. Not on a GPIO. |
| LED3 red | GPIO39 through R27 (1 kΩ), cathode to GND | HIGH = on |
| LED4 green | GPIO40 through R28 (1 kΩ), cathode to GND | HIGH = on |
| LED5 blue | GPIO41 through R29 (1 kΩ), cathode to GND | HIGH = on |

## Arduino IDE settings (Tools menu)

Install the board package first: **Boards Manager → "esp32" by Espressif Systems**. Menu names differ slightly between versions of the package.

| Setting | Value |
|---|---|
| Board | **ESP32S3 Dev Module** |
| USB CDC On Boot | **Enabled** |
| USB Mode | **Hardware CDC and JTAG** |
| Upload Mode | **UART0 / Hardware CDC** |
| Flash Size | **16MB (128Mb)** |
| Flash Mode | **QIO 80MHz** (this one entry sets both flash mode and flash frequency) |
| PSRAM | **Disabled** |
| Partition Scheme | **16M Flash (3MB APP/9.9MB FATFS)** |
| CPU Frequency | 240MHz (WiFi) |
| Upload Speed | 921600 (ignored over native USB; any value works) |
| Core Debug Level | None |
| Erase All Flash Before Sketch Upload | Disabled |
| Port | macOS: `/dev/cu.usbmodem…` · Windows: the `COM` port that appears when the board is plugged in · Linux: `/dev/ttyACM…` |

On macOS do not pick `cu.Bluetooth-Incoming-Port` or `cu.debug-console`. If you are unsure which port is the board, unplug it, look at the list, plug it in, and pick the new entry.

## What to do

1. **Before any power.** Confirm SW2 is removed. With a meter on continuity and the board unpowered, SW1 pad 1 to pad 2 must not beep, and SW2 pad 1 to pad 2 must not beep. Pads 1 and 2 are the two pads facing each other across the switch body.
2. **Connect only the USB-C cable.** Nothing else plugged into the board.
3. Open `blink_test/blink_test.ino`, set the Tools menu as above, select the port.
4. Click **Upload**.
5. **If the port does not appear, or the upload cannot connect, force download mode by hand** (tweezers on the empty switch pads):
   1. Bridge **SW2 pad 1 to pad 2** and hold it.
   2. Briefly bridge **SW1 pad 1 to pad 2**, then let go.
   3. Wait one second.
   4. Release SW2.
   5. Select the port again (it may have changed) and click Upload.
6. **Reading the upload log.** `Hash of data verified.` followed by `Hard resetting via RTS pin...` (or `Hard resetting with a watchdog...`) means the upload **succeeded**. It is not an error.
7. **If the sketch does not start by itself** after a successful upload, reset the chip once: briefly bridge **SW1 pad 1 to pad 2**. Do not touch SW2 while doing this.
8. **Open the Serial Monitor**: Tools → Serial Monitor, baud **115200**. Close it again before the next upload.
9. When the blink test passes, repeat steps 3–8 with `main_controller_bringup/main_controller_bringup.ino`.

## What not to do

- **Do not connect any FPC cable, sensor patch, or the splitter board yet.** Keep the chain connector FPC1 and header H1 empty for both sketches.
- **Do not connect a battery** for these tests.
- **Do not remove, press-fit or rework SW3.**
- **Do not enable PSRAM** and do not choose any "OPI" memory option. On this board GPIO36 and GPIO37 carry power-status signals, and the N16R8 module uses those same pins for its PSRAM.
- **Do not use GPIO35, 36 or 37** in any sketch for this board.
- **Do not set USB CDC On Boot to Disabled.** The serial text would go to pins that are not connected to anything, and the board would look dead.
- **Do not bridge pad 1 to pad 3 or pad 2 to pad 4** of a switch footprint: those pairs are the same net and nothing happens. Do not let the tweezers touch anything except the two pads.
- **Do not leave SW2 bridged** after the upload. The chip would go back into download mode.
- **Do not upload with the Serial Monitor open in another program** (`screen`, PlatformIO monitor, a second IDE window). The port will be reported as busy.
- **Do not flash the older `BeeBox-bringup-fw` project.** It enables PSRAM and reads GPIO36/37.
- If the module becomes hot to the touch, or LED1 goes dim, unplug USB and stop.

## Expected behaviour

### blink_test

- LED1: on steadily.
- LED3 (red): one second on, one second off, repeating.
- LED4 and LED5: off. If LED4 stays lit while this sketch runs, report it — the sketch drives that pin low.
- Serial Monitor at 115200:

```
BeeBox Main Controller - blink test starting
Main Controller OK - LED ON
Main Controller OK - LED OFF
Main Controller OK - LED ON
```

The first line is easy to miss if the monitor opens late. The alternating lines are what matter.

### main_controller_bringup

- At start: LED3, LED4, LED5 light one after another for 0.3 s each (lamp test).
- LED4 (green): one second on, one second off. This is the heartbeat.
- LED5 (blue): a very short flash every 2 s, on each good sensor reading.
- LED3 (red): off. It stays on while the on-board SHT45 sensor does not answer.
- Serial Monitor at 115200, one status line every 2 s:

```
BeeBox Main Controller bring-up (standalone, chain port off)
Microphone and RTC are not fitted and are not used.
[2 s] USB=yes VBAT=0.00V CHG=idle GPIO0=high BTN=pressed CHAIN_FAULT=no | SHT45 25.00 C 50.0 %RH (ok 1, failed 0)
  note: power button reads pressed - normal while SW3 is left as built
```

The numbers above come from the dry run, not from a board. On the bench expect room temperature and humidity.

| Field | Meaning | Normal on the bench |
|---|---|---|
| `USB` | 5 V present on the USB connector | `yes` |
| `VBAT` | Battery voltage | Not meaningful with no battery connected |
| `CHG` | Charger status pin | Not meaningful with no battery connected |
| `GPIO0` | Boot strap level | `high`. `LOW` means SW2 is still fitted or its pads are bridged. |
| `BTN` | Power button | `pressed`, all the time, while SW3 is left as built |
| `CHAIN_FAULT` | Chain power switch fault flag | `no` |
| `SHT45` | On-board sensor | A temperature and a humidity. `no answer`, `short read` or `CRC error` point at the sensor U6 or its two bus lines. |

## If it does not work

| What you see | Most likely cause | What to do |
|---|---|---|
| No port appears at all | Chip held in reset, or not powered | Check EN (R1 pin 2) reads about 3.3 V and the 3.3 V rail (C1 pin 1) reads 3.3 V. |
| Upload ends with `Hash of data verified.` but nothing blinks | GPIO0 is low (SW2), or the chip was not reset | Remove SW2. Reset once by bridging SW1 pad 1 to pad 2. |
| `Failed to connect` / `No serial data received` | Wrong port, or not in download mode | Use the tweezers sequence in step 5. |
| `port is busy` / `Resource busy` | A serial monitor is open | Close it. |
| Port keeps appearing and disappearing | Flash is blank and the chip is restarting | Use the tweezers sequence in step 5, then upload. |
| LED blinks but the Serial Monitor is empty | USB CDC On Boot is Disabled, or wrong baud/port | Set it to Enabled and upload again. |
| Repeating `rst:` or panic lines | Wrong memory settings | Check Flash Size 16MB, PSRAM Disabled. |

## Verification

Done on a PC, without the board, on 25 December 2026.

| Check | Method | Result |
|---|---|---|
| Compiles for the ESP32-S3 | PlatformIO 6.2.0, espressif32 7.1.3 (Arduino core), 16 MB flash, QIO, PSRAM off, USB CDC on boot, `-Wall` | Both sketches build with no warnings from the sketch code. `blink_test`: 260,921 bytes flash, 18,664 bytes RAM. `main_controller_bringup`: 290,121 bytes flash, 19,368 bytes RAM. |
| Pin numbers | Every `PIN_…` constant looked up by script in the as-built netlist through the WROOM-1 module pin table | 20 constants, 0 mismatches |
| LED polarity | Netlist: GPIO → 1 kΩ → LED → GND for LED3, LED4, LED5 | Active HIGH confirmed from the netlist |
| No forbidden pins | Host dry run, 60 s of simulated time: any use of GPIO35/36/37, GPIO19/20, GPIO26–32, or a write to GPIO0 counts as a violation | 0 violations in all 9 runs |
| Power hold first | Host dry run | The first pin written is GPIO47 in both sketches |
| No mic or RTC access | Host dry run records every I2C address used | `blink_test`: no I2C at all. `main_controller_bringup`: only address 0x44 (the SHT45). No I2S code exists in either sketch. |
| Chain port stays off | Host dry run | GPIO7, GPIO6, GPIO11, GPIO12 all held low |
| No hang without the sensor | Host dry run: sensor absent, bad CRC, bus stuck (50 ms timeout per call) | Longest loop 10 ms, 21 ms, 60 ms. Heartbeat keeps its rhythm, red LED turns on. |
| No hang without a computer | Host dry run with every serial write assumed to block for 250 ms | Longest loop 311 ms. The first version of the sketch stalled for about 6 s in this case; the status line is now sent as one write. |

Limits of this verification: the dry run uses simple models of the pins, the I2C bus and the USB serial port. It checks the logic of the sketches, not the electrical behaviour of the board. The build was done with PlatformIO using the same Arduino core, not inside the Arduino IDE itself.
