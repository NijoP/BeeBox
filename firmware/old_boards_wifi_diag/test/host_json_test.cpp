// PC-side check of the JSON writer: g++ -std=c++17 -I../old_boards_wifi_diag host_json_test.cpp -o t && ./t > sample.json
// Fills a worst-case status record and prints the JSON. Exit code 1 if it did not fit.
#include "diag_status.h"

static char buf[9000];
static DiagStatus s;

int main() {
  s.fw = "wifi-diag 1.0"; s.uptimeS = 4000000; s.cycle = 2000000; s.bootCount = 99999; s.brownoutCount = 12; s.crashCount = 3;
  s.resetReason = "brownout (3.3 V rail dipped)"; s.heapFree = 250000; s.heapMin = 200000;
  strcpy(s.ssid, "Lab \"2.4\" \\ net"); strcpy(s.ip, "192.168.100.123"); s.rssi = -67; s.wifiDrops = 4;
  s.usb = true; s.vbat = 3.92f; s.charging = true; s.pwrBtnLow = true;
  s.ledMode = "auto"; s.green.drive = s.green.read = true;
  s.mainBus.scanned = true; s.mainBus.nFound = DIAG_MAX_FOUND; for (int i = 0; i < DIAG_MAX_FOUND; i++) s.mainBus.found[i] = 0x40 + i;
  s.mainBus.shtOk = true; s.mainBus.tempC = 27.41f; s.mainBus.rh = 52.3f; s.mainBus.okCount = 123456; s.mainBus.failCount = 12;
  s.chainOn = true; s.selectOk = true; s.idIdleMv = 3120; s.idSelMv = 401; s.patchBus = s.mainBus; s.patchBus.shtOk = false; s.patchBus.shtErr = 3;
  s.selftestRan = true; s.selftestAtS = 12; s.nTests = DIAG_MAX_TESTS;
  for (int i = 0; i < DIAG_MAX_TESTS; i++) {
    snprintf(s.tests[i].name, sizeof(s.tests[i].name), "Chain SDA and SCL not shorted number %02d", i);
    s.tests[i].pass = i % 3 != 0;
    memset(s.tests[i].detail, 'd', sizeof(s.tests[i].detail) - 1); s.tests[i].detail[sizeof(s.tests[i].detail) - 1] = 0;
  }
  s.nFindings = DIAG_MAX_FINDINGS;
  for (int i = 0; i < DIAG_MAX_FINDINGS; i++) { memset(s.findings[i], 'f', 149); s.findings[i][149] = 0; }
  s.nEvents = DIAG_MAX_EVENTS; s.eventHead = 5;
  for (int i = 0; i < DIAG_MAX_EVENTS; i++) { s.events[i].tSec = 1000000 + i; memset(s.events[i].text, 'e', 87); s.events[i].text[87] = 0; }
  const size_t n = diagToJson(s, buf, sizeof(buf));
  if (n == 0) { fprintf(stderr, "JSON did not fit\n"); return 1; }
  fwrite(buf, 1, n, stdout);
  fprintf(stderr, "worst-case JSON bytes: %u\n", (unsigned)n);
  return 0;
}
