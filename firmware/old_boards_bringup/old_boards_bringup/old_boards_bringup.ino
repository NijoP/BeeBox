// BeeBox OLD fabricated boards - bring-up and diagnostic firmware
//
//   Main Controller : EasyEDA project "mc+splitter+WATCH"
//   Sensor Patch    : EasyEDA project "SensorPatch_Final", document PCB1
//   Test setup      : ONE Sensor Patch on the Main Controller chain port (FPC1)
//
// What it does every 2 s:
//   - scans the on-board I2C bus and reads the Main Controller SHT45 (U6)
//   - switches the chain port on, selects patch 1, scans the chain I2C bus and reads
//     the Sensor Patch SHT45 (U305)
//   - prints one readable report on the USB serial port (115200)
//
// LEDs (all three GPIO LEDs are ACTIVE HIGH: GPIO -> 1 k -> LED -> GND):
//   LED4 green : heartbeat, 0.5 s on / 0.5 s off, always
//   LED5 blue  : one short flash for every good Sensor Patch reading
//   LED3 red   : three fast flashes when a reading failed in that cycle
//   LED1       : power LED, wired straight to the 3.3 V rail. Always on. Not a GPIO.
//   Patch LED  : LED301 on the patch is wired to the patch-select line. It is on while
//                the patch is selected, so with this firmware it is on (normal).
// No GPIO LED is ever left on steadily by this firmware.
//
// Not fitted and never used: microphones (U7, patch U306) and the RTC (U9, address 0x52).
// There is no I2S code. The RTC is only ever seen by the bus scan, never required.
//
// Never touched: GPIO35/36/37 (inside the ESP32-S3-WROOM-1-N16R8 module they belong to
// its PSRAM), GPIO19/20 (USB), GPIO0 (boot strap, read only).
//
// Libraries: only the ESP32 Arduino core. Settings: see ../README.md
// (USB CDC On Boot = Enabled, PSRAM = Disabled).
//
// Serial commands: c = chain power off / on (send before plugging or unplugging a patch)

#include <Arduino.h>
#include <Wire.h>
#include <stdarg.h>

// ---- Main Controller pins (ESP32-S3 GPIO numbers, from the board netlist) ------------
const int PIN_BOOT = 0;           // strap. Read only.
const int PIN_I2S_SD = 1;         // microphone data (not fitted). Left as input.
const int PIN_VBAT_SENSE = 2;     // battery through 1 M / 1 M (reads half)
const int PIN_PATCH_ID = 3;       // chain PATCH_ID through R45 (1 k); R44 10 k pull-up
const int PIN_CHAIN_SCL = 4;      // chain I2C clock through R30 (33 R)
const int PIN_CHAIN_SDA = 5;      // chain I2C data through R31 (33 R)
const int PIN_SENSOR_PU_EN = 6;   // feeds the chain I2C pull-ups R38/R39 (2.2 k). HIGH = on
const int PIN_CHAIN_PWR_EN = 7;   // chain power switch U5. HIGH = on
const int PIN_CHAIN_FAULT_N = 8;  // U5 fault, LOW = over-current. Read only.
const int PIN_SYS_SDA = 9;        // on-board I2C: SHT45 U6 (0x44). Pull-ups R40/R41 2.2 k
const int PIN_SYS_SCL = 10;
const int PIN_TOKEN = 11;         // patch-select data through R32 (33 R)
const int PIN_TOKEN_CLK = 12;     // patch-select clock through R33 (33 R)
const int PIN_I2S_BCLK = 13;      // microphone clock (not fitted). Held LOW.
const int PIN_I2S_WS = 14;        // microphone word select (not fitted). Held LOW.
const int PIN_VBUS_DET = 21;      // HIGH = USB 5 V present
const int PIN_LED3_RED = 39;      // HIGH = on
const int PIN_LED4_GRN = 40;      // HIGH = on
const int PIN_LED5_BLU = 41;      // HIGH = on
const int PIN_PWR_HOLD = 47;      // HIGH keeps the 3.3 V regulator enabled

const uint8_t SHT45_ADDR = 0x44;
const uint8_t SHT45_MEASURE = 0xFD;   // high-precision measurement, 8.3 ms max
const uint8_t RTC_ADDR = 0x52;        // RV-3028, not fitted. Only named in the scan.

const unsigned long CYCLE_MS = 2000;
const int PATCH_ID_SELECTED_MIN_MV = 900;   // one patch selected reads about 1200 mV:
const int PATCH_ID_SELECTED_MAX_MV = 1600;  // R44 10 k pull-up against R304 5.76 k on the patch
const int PATCH_ID_IDLE_MIN_MV = 2400;      // nothing selected reads above 3 V

TwoWire &busMain = Wire;
TwoWire &busChain = Wire1;

bool chainWanted = true;     // toggled by the 'c' command
bool chainOn = false;
unsigned long lastCycle = 0;
unsigned long blueOffAt = 0;
unsigned long redUntil = 0;
unsigned long cycles = 0;

char out[1400];
int outLen = 0;

void say(const char *fmt, ...) {
  if (outLen >= (int)sizeof(out) - 1) return;
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(out + outLen, sizeof(out) - outLen, fmt, ap);
  va_end(ap);
  if (n > 0) outLen = min(outLen + n, (int)sizeof(out) - 1);
}

void flushOut() {
  Serial.write((const uint8_t *)out, outLen);   // one write per report
  outLen = 0;
}

// ---- SHT45 ----------------------------------------------------------------------------
uint8_t crc8(const uint8_t *d, int len) {
  uint8_t crc = 0xFF;
  for (int i = 0; i < len; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
  }
  return crc;
}

// 0 = ok, 1 = no answer, 2 = short read, 3 = CRC error
int readSht45(TwoWire &bus, float &tempC, float &rh) {
  bus.beginTransmission(SHT45_ADDR);
  bus.write(SHT45_MEASURE);
  if (bus.endTransmission() != 0) return 1;
  delay(10);
  if (bus.requestFrom((int)SHT45_ADDR, 6) != 6) return 2;
  uint8_t d[6];
  for (int i = 0; i < 6; i++) d[i] = (uint8_t)bus.read();
  if (crc8(d, 2) != d[2] || crc8(d + 3, 2) != d[5]) return 3;
  const uint16_t rawT = ((uint16_t)d[0] << 8) | d[1];
  const uint16_t rawH = ((uint16_t)d[3] << 8) | d[4];
  tempC = -45.0f + 175.0f * rawT / 65535.0f;
  rh = constrain(-6.0f + 125.0f * rawH / 65535.0f, 0.0f, 100.0f);
  return 0;
}

const char *shtError(int e) {
  return e == 1 ? "no answer at 0x44" : (e == 2 ? "short read" : "CRC error");
}

// Scans one bus and reports what answers. Returns the number of devices, -1 if the bus
// is held low (then it is not scanned, so a stuck bus cannot stall the loop).
int scanBus(TwoWire &bus, int pinSda, int pinScl, const char *name) {
  const bool sdaHigh = digitalRead(pinSda) == HIGH;
  const bool sclHigh = digitalRead(pinScl) == HIGH;
  if (!sdaHigh || !sclHigh) {
    say("  %s scan : BUS STUCK (SDA=%s SCL=%s) - check pull-ups, shorts, connector\n", name,
        sdaHigh ? "high" : "LOW", sclHigh ? "high" : "LOW");
    return -1;
  }
  int found = 0;
  say("  %s scan :", name);
  for (uint8_t a = 0x08; a <= 0x77; a++) {
    bus.beginTransmission(a);
    if (bus.endTransmission() == 0) {
      found++;
      say(" 0x%02X%s", a, a == SHT45_ADDR ? "(SHT45)" : (a == RTC_ADDR ? "(RTC)" : ""));
    }
  }
  if (found == 0) say(" nothing answered");
  say("\n");
  return found;
}

// ---- Chain port -------------------------------------------------------------------------
void tokenClock() {
  delayMicroseconds(200);
  digitalWrite(PIN_TOKEN_CLK, HIGH);   // the patch flip-flop latches TOKEN on this rising edge
  delayMicroseconds(200);
  digitalWrite(PIN_TOKEN_CLK, LOW);
}

void chainDeselectAll() {              // shift zeros through every patch
  digitalWrite(PIN_TOKEN, LOW);
  for (int i = 0; i < 8; i++) tokenClock();
}

void chainSelectFirst() {              // one "1" into the first patch only
  chainDeselectAll();
  digitalWrite(PIN_TOKEN, HIGH);
  tokenClock();
  digitalWrite(PIN_TOKEN, LOW);
  delay(2);
}

void chainPower(bool on) {
  if (on == chainOn) return;
  if (on) {
    digitalWrite(PIN_SENSOR_PU_EN, HIGH);
    digitalWrite(PIN_CHAIN_PWR_EN, HIGH);
    delay(50);                          // patch rail and decoupling settle
    busChain.begin(PIN_CHAIN_SDA, PIN_CHAIN_SCL, 100000);
    busChain.setTimeOut(50);
    chainDeselectAll();                 // the patch flip-flop powers up in a random state
  } else {
    busChain.end();
    pinMode(PIN_CHAIN_SDA, INPUT);
    pinMode(PIN_CHAIN_SCL, INPUT);
    digitalWrite(PIN_TOKEN, LOW);
    digitalWrite(PIN_TOKEN_CLK, LOW);
    digitalWrite(PIN_CHAIN_PWR_EN, LOW);
    digitalWrite(PIN_SENSOR_PU_EN, LOW);
  }
  chainOn = on;
}

// ---- Setup ------------------------------------------------------------------------------
void setup() {
  pinMode(PIN_PWR_HOLD, OUTPUT);
  digitalWrite(PIN_PWR_HOLD, HIGH);

  // LEDs first: whatever an earlier firmware left behind, they are off from here on.
  const int leds[3] = {PIN_LED3_RED, PIN_LED4_GRN, PIN_LED5_BLU};
  for (int i = 0; i < 3; i++) {
    pinMode(leds[i], OUTPUT);
    digitalWrite(leds[i], LOW);
  }

  // Chain port off and quiet until it is switched on deliberately.
  const int lows[6] = {PIN_CHAIN_PWR_EN, PIN_SENSOR_PU_EN, PIN_TOKEN, PIN_TOKEN_CLK, PIN_I2S_BCLK, PIN_I2S_WS};
  for (int i = 0; i < 6; i++) {
    pinMode(lows[i], OUTPUT);
    digitalWrite(lows[i], LOW);
  }
  pinMode(PIN_CHAIN_FAULT_N, INPUT);
  pinMode(PIN_I2S_SD, INPUT);
  pinMode(PIN_BOOT, INPUT);
  pinMode(PIN_VBUS_DET, INPUT);
  pinMode(PIN_CHAIN_SDA, INPUT);
  pinMode(PIN_CHAIN_SCL, INPUT);

  Serial.begin(115200);   // USB serial. Never wait for it: the board must run with no PC.

  busMain.begin(PIN_SYS_SDA, PIN_SYS_SCL, 100000);
  busMain.setTimeOut(50);  // ms. A dead bus costs 50 ms per call, never a hang.

  // Lamp test: red, green, blue, 300 ms each, then all off.
  for (int i = 0; i < 3; i++) {
    digitalWrite(leds[i], HIGH);
    delay(300);
    digitalWrite(leds[i], LOW);
  }

  say("\n=== BeeBox OLD boards bring-up (Main Controller + 1 Sensor Patch) ===\n"
      "RTC and microphones are not fitted: skipped, never required.\n"
      "LED4 green = heartbeat, LED5 blue = good patch reading, LED3 red = failed reading.\n"
      "LED1 is the power LED (always on). Send c to switch the chain port off / on.\n");
  flushOut();
}

// ---- One report -------------------------------------------------------------------------
void report() {
  cycles++;
  bool failed = false;
  float t = 0.0f, h = 0.0f;

  say("\n--- cycle %lu, t = %lu s ---\n", cycles, millis() / 1000);
  say("  board     : USB %s, VBAT %.2f V, GPIO0 %s\n", digitalRead(PIN_VBUS_DET) ? "present" : "absent",
      analogReadMilliVolts(PIN_VBAT_SENSE) * 2.0f / 1000.0f, digitalRead(PIN_BOOT) ? "high" : "LOW");

  // Main Controller bus
  const int nMain = scanBus(busMain, PIN_SYS_SDA, PIN_SYS_SCL, "MAIN ");
  say("  RTC       : %s\n", "not fitted, skipped");
  int e = nMain < 0 ? 1 : readSht45(busMain, t, h);
  if (e == 0) say("  MAIN SHT45: %.2f C  %.1f %%RH\n", t, h);
  else { say("  MAIN SHT45: FAILED - %s\n", nMain < 0 ? "bus stuck" : shtError(e)); failed = true; }

  // Chain port and Sensor Patch
  bool patchOk = false;
  if (!chainWanted) {
    chainPower(false);
    say("  CHAIN     : switched OFF by command (safe to plug / unplug). Send c to switch on.\n");
  } else {
    chainPower(true);
    if (digitalRead(PIN_CHAIN_FAULT_N) == LOW) {
      chainPower(false);
      say("  CHAIN     : POWER FAULT (over-current or short) - switched off, retry next cycle\n");
      failed = true;
    } else {
      chainDeselectAll();
      const int idIdle = analogReadMilliVolts(PIN_PATCH_ID);
      chainSelectFirst();
      const int idSel = analogReadMilliVolts(PIN_PATCH_ID);
      const bool selected = idSel > PATCH_ID_SELECTED_MIN_MV && idSel < PATCH_ID_SELECTED_MAX_MV && idIdle > PATCH_ID_IDLE_MIN_MV;
      say("  CHAIN     : power on, no fault. PATCH_ID %d mV idle, %d mV with patch 1 selected -> %s\n",
          idIdle, idSel,
          selected ? "patch 1 answers the select line"
                   : (idSel >= PATCH_ID_IDLE_MIN_MV ? "NO patch reacts (cable, patch power, select chip)"
                                                    : "unexpected level (see README)"));
      const int nChain = scanBus(busChain, PIN_CHAIN_SDA, PIN_CHAIN_SCL, "PATCH");
      e = nChain < 0 ? 1 : readSht45(busChain, t, h);
      if (e == 0) { say("  PATCH SHT45: %.2f C  %.1f %%RH\n", t, h); patchOk = true; }
      else { say("  PATCH SHT45: FAILED - %s\n", nChain < 0 ? "bus stuck" : shtError(e)); failed = true; }
    }
  }

  const unsigned long now = millis();
  if (patchOk) { digitalWrite(PIN_LED5_BLU, HIGH); blueOffAt = now + 150; }
  if (failed) redUntil = now + 480;
  say("  LEDs      : green heartbeat running, blue %s, red %s\n",
      patchOk ? "1 flash (patch reading good)" : "off", failed ? "3 fast flashes (a reading failed)" : "off");
  flushOut();
}

void loop() {
  const unsigned long now = millis();

  digitalWrite(PIN_LED4_GRN, (now / 500) % 2 ? HIGH : LOW);
  if (blueOffAt != 0 && (long)(now - blueOffAt) >= 0) { digitalWrite(PIN_LED5_BLU, LOW); blueOffAt = 0; }
  digitalWrite(PIN_LED3_RED, ((long)(redUntil - now) > 0 && ((redUntil - now) / 80) % 2 == 1) ? HIGH : LOW);

  while (Serial.available() > 0) {
    const int c = Serial.read();
    if (c == 'c' || c == 'C') {
      chainWanted = !chainWanted;
      lastCycle = now - CYCLE_MS;   // report at once
    }
  }

  if (now - lastCycle >= CYCLE_MS) {
    lastCycle = now;
    report();
  }
  delay(5);
}
