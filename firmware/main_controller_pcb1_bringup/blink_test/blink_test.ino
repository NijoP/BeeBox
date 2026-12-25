// BeeBox Main Controller (EasyEDA project "mc+splitter+WATCH", PCB1) - blink test
//
// Blinks LED3 (red) once per second and prints a heartbeat on the USB serial port.
// Uses only pinMode / digitalWrite / Serial / delay. No I2C, no I2S, no libraries,
// so the missing microphone (U7) and RTC (U9) cannot affect it.
//
// Module on the board: ESP32-S3-WROOM-1-N16R8.
// Arduino IDE settings: see ../UPLOAD_AND_ARDUINO_IDE_GUIDE.md
// (USB CDC On Boot must be Enabled, PSRAM must be Disabled).
//
// Pins, from the as-built netlist:
//   GPIO39 -> R27 (1 k) -> LED3 red   -> GND   HIGH = on
//   GPIO40 -> R28 (1 k) -> LED4 green -> GND   HIGH = on (held off here)
//   GPIO41 -> R29 (1 k) -> LED5 blue  -> GND   HIGH = on (held off here)
//   GPIO47 = PWR_HOLD, HIGH keeps the 3.3 V regulator enabled
// LED1 is the power LED (3.3 V rail through R25). It is not on a GPIO and cannot blink.
// Never use GPIO35, 36 or 37 on this board: the module uses them for its internal PSRAM.

const int PIN_PWR_HOLD = 47;
const int PIN_LED3_RED = 39;
const int PIN_LED4_GRN = 40;
const int PIN_LED5_BLU = 41;

bool ledOn = false;

void setup() {
  pinMode(PIN_PWR_HOLD, OUTPUT);
  digitalWrite(PIN_PWR_HOLD, HIGH);

  pinMode(PIN_LED3_RED, OUTPUT);
  pinMode(PIN_LED4_GRN, OUTPUT);
  pinMode(PIN_LED5_BLU, OUTPUT);
  digitalWrite(PIN_LED3_RED, LOW);
  digitalWrite(PIN_LED4_GRN, LOW);
  digitalWrite(PIN_LED5_BLU, LOW);

  Serial.begin(115200);  // USB serial. Do not wait for it: the board must run with no PC attached.
  delay(1500);
  Serial.println();
  Serial.println("BeeBox Main Controller - blink test starting");
}

void loop() {
  ledOn = !ledOn;
  digitalWrite(PIN_LED3_RED, ledOn ? HIGH : LOW);
  Serial.println(ledOn ? "Main Controller OK - LED ON" : "Main Controller OK - LED OFF");
  delay(1000);
}
