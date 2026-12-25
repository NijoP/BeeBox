// BeeBox Main Controller (EasyEDA project "mc+splitter+WATCH", PCB1) - standalone bring-up
//
// What it does, with NOTHING plugged into the chain port:
//   - keeps the 3.3 V regulator enabled (PWR_HOLD)
//   - holds the sensor-chain port switched off and its signal pins low
//   - blinks LED4 (green) once per second as a heartbeat
//   - every 2 s reads the on-board SHT45 (temperature / humidity) and prints a status line
//   - LED3 (red) is on while the SHT45 does not answer
//   - LED5 (blue) flashes briefly on every good SHT45 reading
//
// What it never touches:
//   - the microphone U7 (no I2S code at all) and the RTC U9 (address 0x52 is never addressed)
//   - GPIO35/36/37: used inside the ESP32-S3-WROOM-1-N16R8 module for its PSRAM
//   - GPIO19/20 (USB) and GPIO0 except to read it
//
// Libraries: only the ESP32 Arduino core (Wire is part of the core).
// Arduino IDE settings: see ../UPLOAD_AND_ARDUINO_IDE_GUIDE.md
// (USB CDC On Boot must be Enabled, PSRAM must be Disabled).

#include <Wire.h>

// ---- Pins, from the as-built netlist ------------------------------------------------
const int PIN_BOOT = 0;           // strap, SW2. Read only.
const int PIN_VBAT_SENSE = 2;     // battery voltage through 1 M / 1 M (reads half)
const int PIN_VBUS_DET = 21;      // USB 5 V through 470 k / 680 k. Digital: HIGH = USB present
const int PIN_CHG_STAT_N = 38;    // charger status, LOW = charging
const int PIN_LED3_RED = 39;      // HIGH = on
const int PIN_LED4_GRN = 40;      // HIGH = on
const int PIN_LED5_BLU = 41;      // HIGH = on
const int PIN_PWR_HOLD = 47;      // HIGH keeps the regulator enabled
const int PIN_PWR_BTN = 48;       // LOW = power button pressed (always LOW while SW3 is shorted)

const int PIN_SYS_SDA = 9;        // on-board I2C: SHT45 (0x44), display header
const int PIN_SYS_SCL = 10;

// Sensor-chain port: kept off and quiet in this firmware.
const int PIN_SENSOR_PU_EN = 6;   // supply of the chain I2C pull-ups
const int PIN_CHAIN_PWR_EN = 7;   // chain power switch, HIGH = on
const int PIN_CHAIN_FAULT_N = 8;  // LOW = chain power fault. Read only.
const int PIN_TOKEN = 11;
const int PIN_TOKEN_CLK = 12;

const uint8_t SHT45_ADDR = 0x44;
const uint8_t SHT45_MEASURE = 0xFD;  // high repeatability, 8.3 ms max

const unsigned long BLINK_MS = 1000;
const unsigned long STATUS_MS = 2000;

unsigned long lastBlink = 0;
unsigned long lastStatus = 0;
bool heartbeatOn = false;
unsigned long goodReads = 0;
unsigned long failedReads = 0;

// ---- SHT45 -------------------------------------------------------------------------
uint8_t shtCrc(const uint8_t *p) {
  uint8_t crc = 0xFF;
  for (int i = 0; i < 2; i++) {
    crc ^= p[i];
    for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
  }
  return crc;
}

// Returns 0 = ok, 1 = no answer, 2 = short read, 3 = CRC error. Never waits longer than
// the Wire timeout set in setup().
int readSht45(float &tempC, float &humidity) {
  Wire.beginTransmission(SHT45_ADDR);
  Wire.write(SHT45_MEASURE);
  if (Wire.endTransmission() != 0) return 1;
  delay(10);
  if (Wire.requestFrom((int)SHT45_ADDR, 6) != 6) return 2;
  uint8_t d[6];
  for (int i = 0; i < 6; i++) d[i] = (uint8_t)Wire.read();
  if (shtCrc(d) != d[2] || shtCrc(d + 3) != d[5]) return 3;
  const uint16_t rawT = ((uint16_t)d[0] << 8) | d[1];
  const uint16_t rawH = ((uint16_t)d[3] << 8) | d[4];
  tempC = -45.0f + 175.0f * rawT / 65535.0f;
  humidity = -6.0f + 125.0f * rawH / 65535.0f;
  if (humidity < 0.0f) humidity = 0.0f;
  if (humidity > 100.0f) humidity = 100.0f;
  return 0;
}

// ---- Setup -------------------------------------------------------------------------
void setup() {
  // First: hold the regulator on.
  pinMode(PIN_PWR_HOLD, OUTPUT);
  digitalWrite(PIN_PWR_HOLD, HIGH);

  // Chain port off and quiet. Drive the levels before nothing else can float them.
  pinMode(PIN_CHAIN_PWR_EN, OUTPUT);
  digitalWrite(PIN_CHAIN_PWR_EN, LOW);
  pinMode(PIN_SENSOR_PU_EN, OUTPUT);
  digitalWrite(PIN_SENSOR_PU_EN, LOW);
  pinMode(PIN_TOKEN, OUTPUT);
  digitalWrite(PIN_TOKEN, LOW);
  pinMode(PIN_TOKEN_CLK, OUTPUT);
  digitalWrite(PIN_TOKEN_CLK, LOW);
  pinMode(PIN_CHAIN_FAULT_N, INPUT);

  pinMode(PIN_LED3_RED, OUTPUT);
  pinMode(PIN_LED4_GRN, OUTPUT);
  pinMode(PIN_LED5_BLU, OUTPUT);
  digitalWrite(PIN_LED3_RED, LOW);
  digitalWrite(PIN_LED4_GRN, LOW);
  digitalWrite(PIN_LED5_BLU, LOW);

  pinMode(PIN_BOOT, INPUT);
  pinMode(PIN_VBUS_DET, INPUT);
  pinMode(PIN_CHG_STAT_N, INPUT);
  pinMode(PIN_PWR_BTN, INPUT);

  Serial.begin(115200);  // USB serial. Never wait for it.

  Wire.begin(PIN_SYS_SDA, PIN_SYS_SCL, 100000);
  Wire.setTimeOut(50);   // ms; a stuck bus costs 50 ms per call, never a hang

  // Lamp test: red, green, blue, 300 ms each.
  const int leds[3] = {PIN_LED3_RED, PIN_LED4_GRN, PIN_LED5_BLU};
  for (int i = 0; i < 3; i++) {
    digitalWrite(leds[i], HIGH);
    delay(300);
    digitalWrite(leds[i], LOW);
  }

  Serial.print("\nBeeBox Main Controller bring-up (standalone, chain port off)\n"
               "Microphone and RTC are not fitted and are not used.\n");
}

// ---- Loop --------------------------------------------------------------------------
void printStatus() {
  float tempC = 0.0f;
  float humidity = 0.0f;
  const int sht = readSht45(tempC, humidity);

  const bool usb = digitalRead(PIN_VBUS_DET) == HIGH;
  const float vbat = analogReadMilliVolts(PIN_VBAT_SENSE) * 2.0f / 1000.0f;
  const bool boot = digitalRead(PIN_BOOT) == HIGH;
  const bool button = digitalRead(PIN_PWR_BTN) == LOW;
  const bool charging = digitalRead(PIN_CHG_STAT_N) == LOW;
  const bool chainFault = digitalRead(PIN_CHAIN_FAULT_N) == LOW;

  // Build the whole report first and send it with ONE write, so that a missing or slow
  // USB host can delay the loop by one write timeout at most.
  char line[320];
  int n = snprintf(line, sizeof(line),
                   "[%lu s] USB=%s VBAT=%.2fV CHG=%s GPIO0=%s BTN=%s CHAIN_FAULT=%s | SHT45 ",
                   millis() / 1000, usb ? "yes" : "no", vbat, charging ? "charging" : "idle",
                   boot ? "high" : "LOW", button ? "pressed" : "released", chainFault ? "YES" : "no");

  if (sht == 0) {
    goodReads++;
    n += snprintf(line + n, sizeof(line) - n, "%.2f C %.1f %%RH", tempC, humidity);
    digitalWrite(PIN_LED3_RED, LOW);
    digitalWrite(PIN_LED5_BLU, HIGH);
    delay(40);
    digitalWrite(PIN_LED5_BLU, LOW);
  } else {
    failedReads++;
    n += snprintf(line + n, sizeof(line) - n, "%s",
                  sht == 1 ? "no answer" : (sht == 2 ? "short read" : "CRC error"));
    digitalWrite(PIN_LED3_RED, HIGH);
  }

  n += snprintf(line + n, sizeof(line) - n, " (ok %lu, failed %lu)\n", goodReads, failedReads);
  if (!boot) {
    n += snprintf(line + n, sizeof(line) - n,
                  "  note: GPIO0 is LOW - SW2 still fitted or shorted; the app will not start after a reset\n");
  }
  if (button) {
    n += snprintf(line + n, sizeof(line) - n,
                  "  note: power button reads pressed - normal while SW3 is left as built\n");
  }
  Serial.print(line);
}

void loop() {
  const unsigned long now = millis();

  if (now - lastBlink >= BLINK_MS) {
    lastBlink = now;
    heartbeatOn = !heartbeatOn;
    digitalWrite(PIN_LED4_GRN, heartbeatOn ? HIGH : LOW);
  }

  if (now - lastStatus >= STATUS_MS) {
    lastStatus = now;
    printStatus();
  }

  delay(10);
}
