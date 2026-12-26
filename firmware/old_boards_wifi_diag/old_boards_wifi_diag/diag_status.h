// Status record of the BeeBox Wi-Fi diagnostic firmware and its JSON form.
// Plain C++ with no Arduino dependency, so test/host_json_test.cpp can build it on a PC.
#pragma once
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define DIAG_MAX_FOUND 12
#define DIAG_MAX_TESTS 20
#define DIAG_MAX_EVENTS 24
#define DIAG_MAX_FINDINGS 10

struct BusStatus {
  bool sdaHigh = true, sclHigh = true;
  uint8_t found[DIAG_MAX_FOUND] = {0};
  uint8_t nFound = 0;
  bool scanned = false;
  bool shtOk = false;
  int shtErr = 0;            // 0 ok, 1 no answer, 2 short read, 3 CRC, 4 bus stuck
  float tempC = 0, rh = 0;
  uint32_t okCount = 0, failCount = 0;
};

struct LedStatus { bool drive = false, read = false; };

struct PinTest {
  char name[40];
  bool pass;
  char detail[84];
};

struct DiagEvent {
  uint32_t tSec;
  char text[88];
};

struct DiagStatus {
  const char *fw = "";
  uint32_t uptimeS = 0, cycle = 0;
  uint32_t bootCount = 0, brownoutCount = 0, crashCount = 0;
  const char *resetReason = "";
  uint32_t heapFree = 0, heapMin = 0;

  char ssid[36] = "";
  char ip[20] = "";
  int rssi = 0;
  uint32_t wifiDrops = 0;

  bool usb = false, gpio0High = true, charging = false, pwrBtnLow = false;
  float vbat = 0;

  const char *ledMode = "auto";
  LedStatus red, green, blue;

  BusStatus mainBus;

  bool chainWanted = true, chainOn = false, chainFault = false, selectOk = false;
  uint32_t chainFaultCount = 0;
  int idIdleMv = 0, idSelMv = 0;
  BusStatus patchBus;

  bool selftestRan = false;
  uint32_t selftestAtS = 0;
  PinTest tests[DIAG_MAX_TESTS];
  int nTests = 0;

  char findings[DIAG_MAX_FINDINGS][150];
  int nFindings = 0;

  DiagEvent events[DIAG_MAX_EVENTS];
  int nEvents = 0;      // number stored
  int eventHead = 0;    // index of the oldest stored event
};

struct JsonOut {
  char *b;
  size_t cap, n = 0;
  bool overflow = false;
  JsonOut(char *buf, size_t size) : b(buf), cap(size) { b[0] = 0; }
  void put(const char *fmt, ...) {
    if (overflow) return;
    va_list ap;
    va_start(ap, fmt);
    const int w = vsnprintf(b + n, cap - n, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= cap - n) { overflow = true; b[n] = 0; return; }
    n += (size_t)w;
  }
  void str(const char *s) {          // quoted and escaped
    put("\"");
    for (; *s && !overflow; s++) {
      const unsigned char c = (unsigned char)*s;
      if (c == '"' || c == '\\') put("\\%c", c);
      else if (c < 0x20) put("\\u%04x", c);
      else put("%c", c);
    }
    put("\"");
  }
  void b01(bool v) { put(v ? "true" : "false"); }
};

inline void diagBusJson(JsonOut &j, const BusStatus &s) {
  j.put("{\"sda_high\":"); j.b01(s.sdaHigh);
  j.put(",\"scl_high\":"); j.b01(s.sclHigh);
  j.put(",\"scanned\":"); j.b01(s.scanned);
  j.put(",\"found\":[");
  for (int i = 0; i < s.nFound; i++) j.put("%s%u", i ? "," : "", (unsigned)s.found[i]);
  j.put("],\"sht_ok\":"); j.b01(s.shtOk);
  j.put(",\"sht_err\":%d,\"temp_c\":%.2f,\"rh\":%.1f,\"ok_count\":%lu,\"fail_count\":%lu}", s.shtErr, s.tempC, s.rh,
        (unsigned long)s.okCount, (unsigned long)s.failCount);
}

inline void diagLedJson(JsonOut &j, const char *name, const LedStatus &l) {
  j.put("\"%s\":{\"drive\":", name); j.b01(l.drive);
  j.put(",\"read\":"); j.b01(l.read); j.put("}");
}

// Returns the JSON length, 0 if the buffer was too small.
inline size_t diagToJson(const DiagStatus &s, char *buf, size_t size) {
  JsonOut j(buf, size);
  j.put("{\"fw\":"); j.str(s.fw);
  j.put(",\"uptime_s\":%lu,\"cycle\":%lu,\"boot_count\":%lu,\"brownout_count\":%lu,\"crash_count\":%lu", (unsigned long)s.uptimeS,
        (unsigned long)s.cycle, (unsigned long)s.bootCount, (unsigned long)s.brownoutCount, (unsigned long)s.crashCount);
  j.put(",\"reset_reason\":"); j.str(s.resetReason);
  j.put(",\"heap_free\":%lu,\"heap_min\":%lu", (unsigned long)s.heapFree, (unsigned long)s.heapMin);
  j.put(",\"wifi\":{\"ssid\":"); j.str(s.ssid);
  j.put(",\"ip\":"); j.str(s.ip);
  j.put(",\"rssi\":%d,\"drops\":%lu}", s.rssi, (unsigned long)s.wifiDrops);
  j.put(",\"board\":{\"usb\":"); j.b01(s.usb);
  j.put(",\"vbat_v\":%.2f,\"gpio0_high\":", s.vbat); j.b01(s.gpio0High);
  j.put(",\"charging\":"); j.b01(s.charging);
  j.put(",\"pwr_btn_low\":"); j.b01(s.pwrBtnLow); j.put("}");
  j.put(",\"leds\":{\"mode\":"); j.str(s.ledMode); j.put(",");
  diagLedJson(j, "red", s.red); j.put(",");
  diagLedJson(j, "green", s.green); j.put(",");
  diagLedJson(j, "blue", s.blue); j.put("}");
  j.put(",\"main\":"); diagBusJson(j, s.mainBus);
  j.put(",\"chain\":{\"wanted\":"); j.b01(s.chainWanted);
  j.put(",\"on\":"); j.b01(s.chainOn);
  j.put(",\"fault\":"); j.b01(s.chainFault);
  j.put(",\"fault_count\":%lu,\"id_idle_mv\":%d,\"id_sel_mv\":%d,\"select_ok\":", (unsigned long)s.chainFaultCount, s.idIdleMv, s.idSelMv);
  j.b01(s.selectOk);
  j.put(",\"bus\":"); diagBusJson(j, s.patchBus); j.put("}");
  j.put(",\"selftest\":{\"ran\":"); j.b01(s.selftestRan);
  j.put(",\"at_s\":%lu,\"tests\":[", (unsigned long)s.selftestAtS);
  for (int i = 0; i < s.nTests; i++) {
    j.put("%s{\"name\":", i ? "," : ""); j.str(s.tests[i].name);
    j.put(",\"pass\":"); j.b01(s.tests[i].pass);
    j.put(",\"detail\":"); j.str(s.tests[i].detail); j.put("}");
  }
  j.put("]},\"findings\":[");
  for (int i = 0; i < s.nFindings; i++) { j.put(i ? "," : ""); j.str(s.findings[i]); }
  j.put("],\"events\":[");
  for (int i = 0; i < s.nEvents; i++) {
    const DiagEvent &e = s.events[(s.eventHead + i) % DIAG_MAX_EVENTS];
    j.put("%s{\"t_s\":%lu,\"text\":", i ? "," : "", (unsigned long)e.tSec); j.str(e.text); j.put("}");
  }
  j.put("]}");
  return j.overflow ? 0 : j.n;
}
