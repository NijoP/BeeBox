# BeeBox old boards: bring-up and diagnostic firmware

For the boards already in hand: the Main Controller made from the EasyEDA project `mc+splitter+WATCH`, and one Sensor Patch made from `SensorPatch_Final`, document `PCB1`. The RTC and both microphones are not fitted; the firmware never needs them.

**Status.** The sketch compiles for the ESP32-S3 with no warnings, and all 20 GPIO numbers were checked by script against the Main Controller netlist. It has not been run on the real boards yet.

## Wiring

1. One 16-way 0.5 mm FPC cable from the Main Controller `FPC1` to the patch **input** connector `FPC301`. The patch output `FPC302` stays empty.
2. USB-C cable from the Main Controller to the PC. Nothing else.
3. Plug or unplug the patch only with USB removed, or after sending `c` in the serial monitor (chain port off).

## Upload

Arduino IDE: open `old_boards_bringup/old_boards_bringup.ino`. Install the "esp32" package by Espressif Systems.

| Setting | Value |
|---|---|
| Board | ESP32S3 Dev Module |
| USB CDC On Boot | **Enabled** |
| PSRAM | **Disabled** |
| Flash Mode | QIO 80 MHz |
| Flash Size | 16MB (or leave the default) |
| Upload Mode | UART0 / Hardware CDC |
| USB Mode | Hardware CDC and JTAG |

PlatformIO: from this folder, `pio run -t upload`, then `pio device monitor`.

If the port does not appear or the upload fails to connect, put the board in download mode: hold GPIO0 to GND (SW2 pads) while plugging in USB, upload, then unplug and replug with GPIO0 released.

## Serial monitor

115200 baud. A report every 2 s:

```
--- cycle 12, t = 25 s ---
  board     : USB present, VBAT 0.00 V, GPIO0 high
  MAIN  scan : 0x44(SHT45)
  RTC       : not fitted, skipped
  MAIN SHT45: 27.41 C  52.3 %RH
  CHAIN     : power on, no fault. PATCH_ID 3120 mV idle, 1185 mV with patch 1 selected -> patch 1 answers the select line
  PATCH scan : 0x44(SHT45)
  PATCH SHT45: 27.02 C  54.0 %RH
  LEDs      : green heartbeat running, blue 1 flash (patch reading good), red off
```

Send `c` to switch the chain port off, and `c` again to switch it on.

## LEDs

| LED | Driven by | Behaviour with this firmware |
|---|---|---|
| LED1 (green, power) | 3.3 V rail through R25 | Always on while powered. Not on a GPIO; no firmware can change it. |
| LED3 (red) | GPIO39, HIGH = on | Off. Three fast flashes when a reading failed in that cycle. |
| LED4 (green) | GPIO40, HIGH = on | Heartbeat: 0.5 s on, 0.5 s off. |
| LED5 (blue) | GPIO41, HIGH = on | Off. One short flash for each good Sensor Patch reading. |
| Patch LED301 | Patch select line through R305 | On while the patch is selected, so on with this firmware. |

At power-up there is a lamp test: red, green, blue, 0.3 s each.

### Why the LEDs were stuck on

- **LED1 is wired straight to the 3.3 V rail.** It is on whenever the board has power. That is by design.
- **LED3, LED4 and LED5 are plain active-HIGH outputs** (GPIO → 1 kΩ → LED → GND) with no pull-up, latch or strapping function on the board. They can only be solidly on if the firmware in the chip drives the pins HIGH. The earlier prototype firmware did exactly that as status lamps: blue = patch detected, red = chain anomaly, green = heartbeat or event. A firmware that stops (for example waiting for a part that is not fitted) leaves them at the last level it wrote.
- **The patch LED is not a status LED.** It follows the patch select flip-flop, which powers up in a random state and stays there until the Main Controller clocks it.

This firmware writes all three GPIO LEDs LOW as its first action and clocks the patch select chain clear as soon as chain power is on. Which firmware was on the board when the LEDs were seen stuck is not known, so the cause above is from the schematic, not from a measurement.

## Pins used

| Function | GPIO | Notes |
|---|---|---|
| PWR_HOLD | 47 | HIGH keeps the 3.3 V regulator on |
| LED3 / LED4 / LED5 | 39 / 40 / 41 | Active HIGH |
| Main I2C SDA / SCL | 9 / 10 | SHT45 U6 at 0x44; 2.2 kΩ pull-ups R40/R41 to 3.3 V |
| Chain I2C SDA / SCL | 5 / 4 | Through 33 Ω to FPC1 pins 8 / 5 |
| Chain pull-up supply | 6 | HIGH feeds the chain 2.2 kΩ pull-ups R38/R39. The patch has no pull-ups of its own. |
| Chain power enable | 7 | HIGH switches 3.3 V onto FPC1 pins 2, 3 |
| Chain fault | 8 | LOW = over-current |
| TOKEN / TOKEN_CLK | 11 / 12 | FPC1 pins 10 / 11. Select data and clock for the patch flip-flop U301 |
| PATCH_ID sense | 3 | FPC1 pin 15. About 3.1 V idle, about 1.2 V with one patch selected (10 kΩ pull-up R44 against 5.76 kΩ R304) |
| I2S BCLK / WS / SD | 13 / 14 / 1 | Microphones not fitted: BCLK and WS held LOW, SD input |
| VBAT sense / USB detect | 2 / 21 | Reported only |

On the patch, the SHT45 (U305, address 0x44) sits behind the analog switch U302. It reaches the chain I2C lines only while the patch is selected, which is why both sensors can share address 0x44 on two separate buses.

GPIO35, 36 and 37 are never used: the module (marked N16R8) uses them for its PSRAM.

## Reading a failure

| Report line | Likely cause |
|---|---|
| `MAIN SHT45: FAILED - no answer` | U6 solder, 3.3 V at U6, or R40/R41 |
| `CHAIN : POWER FAULT` | Short on the patch or cable, or cable inserted reversed |
| `PATCH_ID` stays near 3.1 V when selected | Cable, patch power, select chip U301, or Q302/R304 |
| `PATCH_ID` selects but `PATCH scan : nothing answered` | Analog switch U302 or SHT45 U305 solder |
| `BUS STUCK` | A line shorted to ground, or the pull-ups are not powered |
