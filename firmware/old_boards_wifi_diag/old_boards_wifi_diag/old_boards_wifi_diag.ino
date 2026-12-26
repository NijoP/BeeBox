// BeeBox OLD fabricated boards - Wi-Fi diagnostic firmware (same network only)
//
//   Main Controller : EasyEDA project "mc+splitter+WATCH"
//   Sensor Patch    : EasyEDA project "SensorPatch_Final", document PCB1 (one patch on FPC1)
//   RTC and microphones are NOT fitted and are never required.
//
// The board joins the operator's 2.4 GHz Wi-Fi and serves its measurements as JSON:
//   http://<board-ip>/api/status      (also http://beebox.local/api/status)
// The dashboard in ../dashboard/index.html, opened on a laptop on the SAME network,
// reads that address once per second.
//
// Wi-Fi name and password are typed into the serial monitor (115200) and stored in the
// chip. They are never in this file and never sent out.
//
// Serial commands (send the letter):
//   w  set Wi-Fi name and password      f  forget Wi-Fi
//   i  show Wi-Fi state and address     t  run the pin self-test
//   c  chain port off / on              ?  help
//
// LEDs (ACTIVE HIGH: GPIO -> 1 k -> LED -> GND), in "auto" mode:
//   LED4 green heartbeat 0.5 s / 0.5 s, LED5 blue one flash per good patch reading,
//   LED3 red three fast flashes per failed reading. LED1 is the power LED (not a GPIO).
//
// Never touched: GPIO35/36/37 (PSRAM inside the N16R8 module), GPIO19/20 (USB).
// Settings: see ../README.md (USB CDC On Boot = Enabled, PSRAM = Disabled).

#include <Arduino.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_system.h>
#include "diag_status.h"

const char *FW_VERSION = "wifi-diag 1.0";

// ---- Main Controller pins (ESP32-S3 GPIO numbers, from the board netlist) ------------
const int PIN_BOOT = 0;           // strap. Read only.
const int PIN_I2S_SD = 1;         // microphone data (not fitted). Input.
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
const int PIN_CHG_STAT_N = 38;    // charger status, LOW = charging
const int PIN_LED3_RED = 39;      // HIGH = on
const int PIN_LED4_GRN = 40;      // HIGH = on
const int PIN_LED5_BLU = 41;      // HIGH = on
const int PIN_PWR_HOLD = 47;      // HIGH keeps the 3.3 V regulator enabled
const int PIN_PWR_BTN = 48;       // LOW = power button pressed

const uint8_t SHT45_ADDR = 0x44;
const uint8_t SHT45_MEASURE = 0xFD;
const unsigned long CYCLE_MS = 2000;
const int PATCH_ID_SELECTED_MIN_MV = 900;   // one patch selected reads about 1200 mV:
const int PATCH_ID_SELECTED_MAX_MV = 1600;  // R44 10 k pull-up against R304 5.76 k on the patch
const int PATCH_ID_IDLE_MIN_MV = 2400;      // nothing selected reads above 3 V

TwoWire &busMain = Wire;
TwoWire &busChain = Wire1;
WebServer server(80);
Preferences prefs;

DiagStatus st;
char json[9000];

enum LedMode { LED_AUTO, LED_ALL_OFF, LED_ALL_ON };
LedMode ledMode = LED_AUTO;
bool chainOn = false;
bool wantSelftest = true;       // one run after boot
unsigned long lastCycle = 0, blueOffAt = 0, redUntil = 0;

String wifiSsid, wifiPass;
bool wifiWasUp = false, serverStarted = false;
unsigned long lastWifiHint = 0;

enum SerialState { SER_IDLE, SER_ASK_SSID, SER_ASK_PASS };
SerialState serState = SER_IDLE;
String serLine;
unsigned long serLastChar = 0;

// ---- Event log --------------------------------------------------------------------------
void addEvent(const char *fmt, ...) {
  int slot;
  if (st.nEvents < DIAG_MAX_EVENTS) slot = (st.eventHead + st.nEvents++) % DIAG_MAX_EVENTS;
  else { slot = st.eventHead; st.eventHead = (st.eventHead + 1) % DIAG_MAX_EVENTS; }
  st.events[slot].tSec = millis() / 1000;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(st.events[slot].text, sizeof(st.events[slot].text), fmt, ap);
  va_end(ap);
  Serial.printf("[%lu s] %s\n", (unsigned long)st.events[slot].tSec, st.events[slot].text);
}

void addFinding(const char *fmt, ...) {
  if (st.nFindings >= DIAG_MAX_FINDINGS) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(st.findings[st.nFindings++], sizeof(st.findings[0]), fmt, ap);
  va_end(ap);
}

void addTest(const char *name, bool pass, const char *fmt, ...) {
  if (st.nTests >= DIAG_MAX_TESTS) return;
  PinTest &t = st.tests[st.nTests++];
  snprintf(t.name, sizeof(t.name), "%s", name);
  t.pass = pass;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(t.detail, sizeof(t.detail), fmt, ap);
  va_end(ap);
}

// ---- SHT45 and bus scan -----------------------------------------------------------------
uint8_t crc8(const uint8_t *d, int len) {
  uint8_t crc = 0xFF;
  for (int i = 0; i < len; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
  }
  return crc;
}

int readSht45(TwoWire &bus, float &tempC, float &rh) {   // 0 ok, 1 no answer, 2 short, 3 CRC
  bus.beginTransmission(SHT45_ADDR);
  bus.write(SHT45_MEASURE);
  if (bus.endTransmission() != 0) return 1;
  delay(10);
  if (bus.requestFrom((int)SHT45_ADDR, 6) != 6) return 2;
  uint8_t d[6];
  for (int i = 0; i < 6; i++) d[i] = (uint8_t)bus.read();
  if (crc8(d, 2) != d[2] || crc8(d + 3, 2) != d[5]) return 3;
  tempC = -45.0f + 175.0f * (((uint16_t)d[0] << 8) | d[1]) / 65535.0f;
  rh = constrain(-6.0f + 125.0f * (((uint16_t)d[3] << 8) | d[4]) / 65535.0f, 0.0f, 100.0f);
  return 0;
}

// Scan and read one bus. A bus held low is not scanned, so it cannot stall the loop.
void measureBus(TwoWire &bus, int pinSda, int pinScl, BusStatus &s, const char *name) {
  const bool wasOk = s.shtOk;
  s.sdaHigh = digitalRead(pinSda) == HIGH;
  s.sclHigh = digitalRead(pinScl) == HIGH;
  s.nFound = 0;
  s.scanned = s.sdaHigh && s.sclHigh;
  if (s.scanned) {
    for (uint8_t a = 0x08; a <= 0x77; a++) {
      bus.beginTransmission(a);
      if (bus.endTransmission() == 0 && s.nFound < DIAG_MAX_FOUND) s.found[s.nFound++] = a;
    }
    s.shtErr = readSht45(bus, s.tempC, s.rh);
  } else {
    s.shtErr = 4;
  }
  s.shtOk = s.shtErr == 0;
  if (s.shtOk) s.okCount++; else s.failCount++;
  if (s.shtOk != wasOk || (s.okCount + s.failCount) == 1)
    addEvent("%s SHT45 %s", name, s.shtOk ? "reading OK" : (s.shtErr == 4 ? "FAILED: bus held low" : (s.shtErr == 1 ? "FAILED: no answer" : "FAILED: bad data")));
}

// ---- Chain port -------------------------------------------------------------------------
void tokenClock() {
  delayMicroseconds(200);
  digitalWrite(PIN_TOKEN_CLK, HIGH);   // patch flip-flop latches TOKEN on this rising edge
  delayMicroseconds(200);
  digitalWrite(PIN_TOKEN_CLK, LOW);
}

void chainDeselectAll() {
  digitalWrite(PIN_TOKEN, LOW);
  for (int i = 0; i < 8; i++) tokenClock();
}

void chainSelectFirst() {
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
    delay(50);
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

// ---- LEDs -------------------------------------------------------------------------------
void driveLeds(unsigned long now) {
  bool r, g, b;
  if (ledMode == LED_ALL_OFF) r = g = b = false;
  else if (ledMode == LED_ALL_ON) r = g = b = true;
  else {
    g = (now / 500) % 2;
    b = blueOffAt != 0 && (long)(blueOffAt - now) > 0;
    r = (long)(redUntil - now) > 0 && ((redUntil - now) / 80) % 2 == 1;
  }
  digitalWrite(PIN_LED3_RED, r); digitalWrite(PIN_LED4_GRN, g); digitalWrite(PIN_LED5_BLU, b);
  st.red.drive = r; st.green.drive = g; st.blue.drive = b;
  st.red.read = digitalRead(PIN_LED3_RED); st.green.read = digitalRead(PIN_LED4_GRN); st.blue.read = digitalRead(PIN_LED5_BLU);
}

// ---- Pin self-test ----------------------------------------------------------------------
// Releases or drives one pin at a time and reads the result. Takes about 0.3 s.
bool readWith(int pin, int mode) {
  pinMode(pin, mode);
  delay(3);
  return digitalRead(pin) == HIGH;
}

void runSelftest() {
  st.nTests = 0;
  st.selftestRan = true;
  st.selftestAtS = millis() / 1000;

  // 1. LED pins released: with the ESP32 pin floating and a weak pull-down, the net must
  //    read LOW. HIGH means something else on the board is feeding the LED.
  const int leds[3] = {PIN_LED3_RED, PIN_LED4_GRN, PIN_LED5_BLU};
  const char *ledNames[3] = {"LED3 red net, pin released", "LED4 green net, pin released", "LED5 blue net, pin released"};
  for (int i = 0; i < 3; i++) {
    const bool high = readWith(leds[i], INPUT_PULLDOWN);
    addTest(ledNames[i], !high, high ? "reads HIGH: another source drives this LED net" : "reads LOW: only the ESP32 pin can light it");
    pinMode(leds[i], OUTPUT);
    digitalWrite(leds[i], LOW);
  }

  // 2. Chain port switched off.
  chainPower(false);
  delay(20);
  const bool faultIdle = digitalRead(PIN_CHAIN_FAULT_N) == HIGH;
  addTest("Chain fault line, port off", faultIdle, faultIdle ? "HIGH (no fault)" : "LOW with the port off: U5 fault pin or R12 pull-up");
  const int idOff = analogReadMilliVolts(PIN_PATCH_ID);
  addTest("PATCH_ID, port off", idOff > PATCH_ID_IDLE_MIN_MV, "%d mV (expected above %d mV from R44 pull-up)", idOff, PATCH_ID_IDLE_MIN_MV);

  // 3. Chain port switched on, nothing selected.
  chainPower(true);
  delay(20);
  const bool powered = digitalRead(PIN_CHAIN_FAULT_N) == HIGH;
  addTest("Chain power-up", powered, powered ? "no fault with power on" : "FAULT: over-current or short on cable or patch");
  if (powered) {
    busChain.end();
    const bool sda = readWith(PIN_CHAIN_SDA, INPUT), scl = readWith(PIN_CHAIN_SCL, INPUT);
    addTest("Chain SDA idles high", sda, sda ? "HIGH through R39" : "LOW: shorted to ground, or pull-up R39 / GPIO6 path open");
    addTest("Chain SCL idles high", scl, scl ? "HIGH through R38" : "LOW: shorted to ground, or pull-up R38 / GPIO6 path open");
    pinMode(PIN_CHAIN_SDA, OUTPUT_OPEN_DRAIN); digitalWrite(PIN_CHAIN_SDA, LOW); delay(3);
    const bool sdaLow = digitalRead(PIN_CHAIN_SDA) == LOW, sclStays = digitalRead(PIN_CHAIN_SCL) == HIGH;
    pinMode(PIN_CHAIN_SDA, INPUT); delay(3);
    pinMode(PIN_CHAIN_SCL, OUTPUT_OPEN_DRAIN); digitalWrite(PIN_CHAIN_SCL, LOW); delay(3);
    const bool sclLow = digitalRead(PIN_CHAIN_SCL) == LOW, sdaStays = digitalRead(PIN_CHAIN_SDA) == HIGH;
    pinMode(PIN_CHAIN_SCL, INPUT);
    addTest("Chain SDA / SCL can be pulled low", sdaLow && sclLow, "SDA %s, SCL %s", sdaLow ? "ok" : "stays HIGH (shorted to 3.3 V)", sclLow ? "ok" : "stays HIGH (shorted to 3.3 V)");
    if (sda && scl) addTest("Chain SDA and SCL not shorted together", sclStays && sdaStays, (sclStays && sdaStays) ? "independent" : "one follows the other: bridge between SDA and SCL");

    const bool tkLow = !readWith(PIN_TOKEN, INPUT_PULLDOWN), tkHigh = readWith(PIN_TOKEN, INPUT_PULLUP);
    addTest("TOKEN line free", tkLow && tkHigh, (tkLow && tkHigh) ? "follows weak pull-up and pull-down" : (tkLow ? "stuck LOW: shorted to ground" : "stuck HIGH: shorted to 3.3 V"));
    pinMode(PIN_TOKEN, OUTPUT); digitalWrite(PIN_TOKEN, LOW);
    const bool ckLow = !readWith(PIN_TOKEN_CLK, INPUT_PULLDOWN), ckHigh = readWith(PIN_TOKEN_CLK, INPUT_PULLUP);
    addTest("TOKEN_CLK line free", ckLow && ckHigh, (ckLow && ckHigh) ? "follows weak pull-up and pull-down" : (ckLow ? "stuck LOW: shorted to ground" : "stuck HIGH: shorted to 3.3 V"));
    if (ckLow && ckHigh && tkLow && tkHigh) {
      digitalWrite(PIN_TOKEN, HIGH);
      const bool apart = !readWith(PIN_TOKEN_CLK, INPUT_PULLDOWN);
      digitalWrite(PIN_TOKEN, LOW);
      addTest("TOKEN and TOKEN_CLK not shorted together", apart, apart ? "independent" : "TOKEN_CLK follows TOKEN: bridge between them");
    }
    pinMode(PIN_TOKEN_CLK, OUTPUT); digitalWrite(PIN_TOKEN_CLK, LOW);
    busChain.begin(PIN_CHAIN_SDA, PIN_CHAIN_SCL, 100000);
    busChain.setTimeOut(50);

    // 4. Patch select path.
    chainDeselectAll();
    const int idIdle = analogReadMilliVolts(PIN_PATCH_ID);
    chainSelectFirst();
    const int idSel = analogReadMilliVolts(PIN_PATCH_ID);
    chainDeselectAll();
    addTest("PATCH_ID with nothing selected", idIdle > PATCH_ID_IDLE_MIN_MV, "%d mV (expected above %d mV)", idIdle, PATCH_ID_IDLE_MIN_MV);
    addTest("Patch 1 answers select", idSel > PATCH_ID_SELECTED_MIN_MV && idSel < PATCH_ID_SELECTED_MAX_MV, "%d mV when selected (expected about 1200 mV)", idSel);
  }

  int fails = 0;
  for (int i = 0; i < st.nTests; i++) fails += !st.tests[i].pass;
  addEvent("Self-test: %d checks, %d failed", st.nTests, fails);
}

// ---- One measurement cycle --------------------------------------------------------------
void buildFindings() {
  st.nFindings = 0;
  if (strncmp(st.resetReason, "brownout", 8) == 0) addFinding("The last reset was a BROWNOUT: the 3.3 V rail dipped. Check the USB cable and port, the battery, and regulator U3.");
  else if (st.brownoutCount > 0) addFinding("%lu brownout reset(s) since the counters were cleared: supply is marginal under load (Wi-Fi bursts draw the most).", (unsigned long)st.brownoutCount);
  if (st.crashCount > 0) addFinding("%lu firmware crash or watchdog reset(s) recorded.", (unsigned long)st.crashCount);
  for (int i = 0; i < st.nTests && i < 3; i++)
    if (!st.tests[i].pass) addFinding("%s: reads HIGH. This LED is lit by a hardware fault, not by firmware.", st.tests[i].name);
  if (!st.mainBus.scanned) addFinding("Main Controller I2C bus held low (SDA %s, SCL %s): short to ground or pull-ups R40/R41 missing.", st.mainBus.sdaHigh ? "high" : "LOW", st.mainBus.sclHigh ? "high" : "LOW");
  else if (!st.mainBus.shtOk) addFinding("Main Controller SHT45 (U6) %s while the bus idles high: U6 solder joints or its 3.3 V supply.", st.mainBus.shtErr == 1 ? "does not answer at 0x44" : "returns bad data");
  if (st.chainWanted && st.chainFault) addFinding("Chain port POWER FAULT: over-current or short on the FPC cable or patch (or cable inserted reversed).");
  if (st.chainOn) {
    if (st.idIdleMv <= PATCH_ID_IDLE_MIN_MV) addFinding("PATCH_ID is %d mV with nothing selected: line shorted low or a patch is stuck selected.", st.idIdleMv);
    else if (!st.selectOk) addFinding("No patch reacts to the select line (PATCH_ID stays at %d mV): FPC cable, patch power, select chip U301, or Q302/R304.", st.idSelMv);
    if (!st.patchBus.scanned) addFinding("Chain I2C bus held low (SDA %s, SCL %s): short on cable or patch, or pull-ups R38/R39 not powered.", st.patchBus.sdaHigh ? "high" : "LOW", st.patchBus.sclHigh ? "high" : "LOW");
    else if (st.selectOk && !st.patchBus.shtOk) addFinding("Patch select works but its SHT45 (U305) %s: analog switch U302 or U305 solder joints.", st.patchBus.shtErr == 1 ? "does not answer" : "returns bad data");
  }
  int fails = 0;
  for (int i = 3; i < st.nTests; i++) fails += !st.tests[i].pass;
  if (fails) addFinding("%d chain pin self-test check(s) failed: see the self-test table.", fails);
  if (st.nFindings == 0) addFinding("No fault detected by the firmware.");
}

void measure() {
  st.cycle++;
  st.uptimeS = millis() / 1000;
  st.heapFree = ESP.getFreeHeap();
  st.heapMin = ESP.getMinFreeHeap();
  st.usb = digitalRead(PIN_VBUS_DET) == HIGH;
  st.vbat = analogReadMilliVolts(PIN_VBAT_SENSE) * 2.0f / 1000.0f;
  st.gpio0High = digitalRead(PIN_BOOT) == HIGH;
  st.charging = digitalRead(PIN_CHG_STAT_N) == LOW;
  st.pwrBtnLow = digitalRead(PIN_PWR_BTN) == LOW;

  measureBus(busMain, PIN_SYS_SDA, PIN_SYS_SCL, st.mainBus, "Main");

  bool patchOk = false, failed = !st.mainBus.shtOk;
  if (!st.chainWanted) {
    chainPower(false);
    st.chainFault = false;
    st.patchBus.shtOk = false;
    st.selectOk = false;
  } else {
    chainPower(true);
    const bool fault = digitalRead(PIN_CHAIN_FAULT_N) == LOW;
    if (fault) {
      chainPower(false);                // retried on the next cycle
      st.chainFaultCount++;
      if (!st.chainFault) addEvent("Chain port POWER FAULT, switched off, retrying");
      failed = true;
      st.patchBus.shtOk = false;
      st.selectOk = false;
    } else {
      if (st.chainFault) addEvent("Chain port fault cleared");
      chainDeselectAll();
      st.idIdleMv = analogReadMilliVolts(PIN_PATCH_ID);
      chainSelectFirst();
      st.idSelMv = analogReadMilliVolts(PIN_PATCH_ID);
      const bool sel = st.idSelMv > PATCH_ID_SELECTED_MIN_MV && st.idSelMv < PATCH_ID_SELECTED_MAX_MV && st.idIdleMv > PATCH_ID_IDLE_MIN_MV;
      if (sel != st.selectOk) addEvent(sel ? "Patch 1 answers the select line (%d mV)" : "Patch 1 no longer answers the select line (%d mV)", st.idSelMv);
      st.selectOk = sel;
      measureBus(busChain, PIN_CHAIN_SDA, PIN_CHAIN_SCL, st.patchBus, "Patch");
      patchOk = st.patchBus.shtOk;
      failed = failed || !patchOk;
    }
    st.chainFault = fault;
  }
  st.chainOn = chainOn;

  const unsigned long now = millis();
  if (patchOk) blueOffAt = now + 150;
  if (failed) redUntil = now + 480;
  buildFindings();

  Serial.printf("[%lu s] main %s | patch %s | chain %s | wifi %s\n", (unsigned long)st.uptimeS,
                st.mainBus.shtOk ? (String(st.mainBus.tempC, 2) + " C " + String(st.mainBus.rh, 1) + " %RH").c_str() : "FAILED",
                st.patchBus.shtOk && st.chainOn ? (String(st.patchBus.tempC, 2) + " C " + String(st.patchBus.rh, 1) + " %RH").c_str() : "FAILED",
                !st.chainWanted ? "off by command" : (st.chainFault ? "POWER FAULT" : (st.selectOk ? "patch selected" : "no patch reacts")),
                WiFi.status() == WL_CONNECTED ? st.ip : "not connected");
}

// ---- Wi-Fi and web server ---------------------------------------------------------------
void sendJson(int code, const char *body) {
  server.sendHeader("Access-Control-Allow-Origin", "*");   // lets the laptop dashboard read it
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", body);
}

void handleStatus() {
  st.uptimeS = millis() / 1000;
  st.rssi = WiFi.RSSI();
  st.ledMode = ledMode == LED_AUTO ? "auto" : (ledMode == LED_ALL_OFF ? "all_off" : "all_on");
  st.chainOn = chainOn;
  const size_t n = diagToJson(st, json, sizeof(json));
  sendJson(n ? 200 : 500, n ? json : "{\"error\":\"status too large\"}");
}

void handleCmd() {
  const String c = server.arg("do");
  bool ok = true;
  if (c == "leds_auto") ledMode = LED_AUTO;
  else if (c == "leds_off") ledMode = LED_ALL_OFF;
  else if (c == "leds_on") ledMode = LED_ALL_ON;
  else if (c == "chain_on") st.chainWanted = true;
  else if (c == "chain_off") st.chainWanted = false;
  else if (c == "selftest") wantSelftest = true;
  else if (c == "reboot") { sendJson(200, "{\"ok\":true}"); delay(200); ESP.restart(); }
  else ok = false;
  if (ok) { addEvent("Command from dashboard: %s", c.c_str()); lastCycle = millis() - CYCLE_MS; }
  sendJson(ok ? 200 : 400, ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"unknown command\"}");
}

void wifiStart() {
  if (wifiSsid.length() == 0) return;
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.setHostname("beebox");
  WiFi.begin(wifiSsid.c_str(), wifiPass.c_str());
  snprintf(st.ssid, sizeof(st.ssid), "%s", wifiSsid.c_str());
  addEvent("Wi-Fi: joining \"%s\"", st.ssid);
}

void wifiService(unsigned long now) {
  const bool up = WiFi.status() == WL_CONNECTED;
  if (up && !wifiWasUp) {
    snprintf(st.ip, sizeof(st.ip), "%s", WiFi.localIP().toString().c_str());
    if (!serverStarted) {
      server.on("/", []() { server.send(200, "text/plain", "BeeBox diagnostic board. Data: /api/status . Open dashboard/index.html on a laptop on this network."); });
      server.on("/api/status", HTTP_GET, handleStatus);
      server.on("/api/cmd", handleCmd);
      server.begin();
      MDNS.begin("beebox");
      serverStarted = true;
    }
    addEvent("Wi-Fi connected. Dashboard address: %s", st.ip);
  } else if (!up && wifiWasUp) {
    st.wifiDrops++;
    st.ip[0] = 0;
    addEvent("Wi-Fi connection lost, reconnecting");
  }
  wifiWasUp = up;
  if (!up && now - lastWifiHint >= 15000) {
    lastWifiHint = now;
    if (wifiSsid.length() == 0) Serial.println("Wi-Fi is not set up. Send  w  to enter the network name and password.");
    else Serial.printf("Wi-Fi: still trying \"%s\" (2.4 GHz only; check name and password, send w to change).\n", st.ssid);
  }
}

// ---- Serial console ---------------------------------------------------------------------
void printHelp() {
  Serial.print("Commands: w = set Wi-Fi, f = forget Wi-Fi, i = Wi-Fi state and address,\n"
               "          t = pin self-test, c = chain port off / on, ? = help\n");
}

void handleLine(String line) {
  if (serState == SER_ASK_SSID) {
    if (line.length() == 0 || line.length() > 32) { Serial.println("Cancelled (name must be 1 to 32 characters)."); serState = SER_IDLE; return; }
    wifiSsid = line;
    Serial.println("Now type the Wi-Fi password and press Enter (leave empty for an open network):");
    serState = SER_ASK_PASS;
    return;
  }
  if (serState == SER_ASK_PASS) {
    serState = SER_IDLE;
    if (line.length() > 63) { Serial.println("Cancelled (password longer than 63 characters)."); return; }
    wifiPass = line;
    prefs.putString("ssid", wifiSsid);
    prefs.putString("pass", wifiPass);
    Serial.println("Saved. Connecting...");
    WiFi.disconnect();
    wifiStart();
    return;
  }
  line.trim();
  if (line.length() == 0) return;
  switch (line[0]) {
    case 'w': case 'W': Serial.println("Type the Wi-Fi network name (2.4 GHz) and press Enter:"); serState = SER_ASK_SSID; break;
    case 'f': case 'F': prefs.remove("ssid"); prefs.remove("pass"); wifiSsid = ""; wifiPass = ""; st.ssid[0] = 0; WiFi.disconnect(true); Serial.println("Wi-Fi forgotten."); break;
    case 'i': case 'I':
      if (WiFi.status() == WL_CONNECTED) Serial.printf("Wi-Fi \"%s\" connected, %d dBm. Dashboard address: %s  (or beebox.local)\n", st.ssid, WiFi.RSSI(), st.ip);
      else Serial.printf("Wi-Fi not connected (%s).\n", wifiSsid.length() ? "trying" : "not set up, send w");
      break;
    case 't': case 'T': wantSelftest = true; lastCycle = millis() - CYCLE_MS; break;
    case 'c': case 'C': st.chainWanted = !st.chainWanted; Serial.printf("Chain port %s.\n", st.chainWanted ? "ON" : "OFF (safe to plug / unplug)"); lastCycle = millis() - CYCLE_MS; break;
    default: printHelp();
  }
}

void serialService(unsigned long now) {
  while (Serial.available() > 0) {
    const char c = (char)Serial.read();
    serLastChar = now;
    if (c == '\r' || c == '\n') {
      if (serLine.length() > 0 || serState == SER_ASK_PASS) { handleLine(serLine); serLine = ""; }
    } else if (serLine.length() < 80) {
      serLine += c;
    }
  }
  // Serial monitors set to "No line ending": take the text after a short pause.
  if (serLine.length() > 0 && now - serLastChar > 400) { handleLine(serLine); serLine = ""; }
}

// ---- Setup and loop ---------------------------------------------------------------------
const char *resetReasonText(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_SW: return "software restart";
    case ESP_RST_PANIC: return "crash (panic)";
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout (3.3 V rail dipped)";
    case ESP_RST_DEEPSLEEP: return "wake from deep sleep";
    case ESP_RST_EXT: return "reset pin";
    default: return "other";
  }
}

void setup() {
  pinMode(PIN_PWR_HOLD, OUTPUT);
  digitalWrite(PIN_PWR_HOLD, HIGH);

  // LEDs first: whatever an earlier firmware left behind, they are off from here on.
  const int leds[3] = {PIN_LED3_RED, PIN_LED4_GRN, PIN_LED5_BLU};
  for (int i = 0; i < 3; i++) { pinMode(leds[i], OUTPUT); digitalWrite(leds[i], LOW); }

  const int lows[6] = {PIN_CHAIN_PWR_EN, PIN_SENSOR_PU_EN, PIN_TOKEN, PIN_TOKEN_CLK, PIN_I2S_BCLK, PIN_I2S_WS};
  for (int i = 0; i < 6; i++) { pinMode(lows[i], OUTPUT); digitalWrite(lows[i], LOW); }
  const int ins[8] = {PIN_CHAIN_FAULT_N, PIN_I2S_SD, PIN_BOOT, PIN_VBUS_DET, PIN_CHG_STAT_N, PIN_PWR_BTN, PIN_CHAIN_SDA, PIN_CHAIN_SCL};
  for (int i = 0; i < 8; i++) pinMode(ins[i], INPUT);

  Serial.begin(115200);   // USB serial. Never wait for it.
  Serial.setTimeout(10);

  busMain.begin(PIN_SYS_SDA, PIN_SYS_SCL, 100000);
  busMain.setTimeOut(50);

  // Boot bookkeeping, kept in the chip across resets.
  prefs.begin("beebox", false);
  const esp_reset_reason_t rr = esp_reset_reason();
  st.fw = FW_VERSION;
  st.resetReason = resetReasonText(rr);
  st.bootCount = prefs.getUInt("boots", 0) + 1;
  st.brownoutCount = prefs.getUInt("brown", 0) + (rr == ESP_RST_BROWNOUT ? 1 : 0);
  st.crashCount = prefs.getUInt("crash", 0) + ((rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT) ? 1 : 0);
  prefs.putUInt("boots", st.bootCount);
  prefs.putUInt("brown", st.brownoutCount);
  prefs.putUInt("crash", st.crashCount);
  wifiSsid = prefs.getString("ssid", "");
  wifiPass = prefs.getString("pass", "");

  // Lamp test: red, green, blue, 300 ms each, then all off.
  for (int i = 0; i < 3; i++) { digitalWrite(leds[i], HIGH); delay(300); digitalWrite(leds[i], LOW); }

  Serial.print("\n=== BeeBox OLD boards Wi-Fi diagnostics ===\nRTC and microphones are not fitted: skipped.\n");
  printHelp();
  addEvent("Boot %lu, reset cause: %s", (unsigned long)st.bootCount, st.resetReason);
  wifiStart();
}

void loop() {
  const unsigned long now = millis();
  driveLeds(now);
  serialService(now);
  wifiService(now);
  if (serverStarted) server.handleClient();

  if (now - lastCycle >= CYCLE_MS) {
    lastCycle = now;
    if (wantSelftest) { wantSelftest = false; runSelftest(); }
    measure();
  }
  delay(2);
}
