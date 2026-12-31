// Desk console: OLED + two buttons (+ optional motion sensor).
//
// Approve mode: deskd has a pending Claude Code permission request.
//   Screen shows tool, project and command. Button A = allow, button B = deny.
//   No press before the countdown ends = deskd answers "ask" and the terminal prompt takes over.
// Idle mode: desk display. Overall state, today's counts, fleet failures, one live metric.
//   Long press A (1 s) = clear ("done" and fleet failures).
// Motion sensor (USE_PIR 1): no motion for AWAY_AFTER_MS = screen off and we report present=0,
//   so deskd sends approvals to the terminal instead of an empty desk.
#include <Arduino.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <ArduinoJson.h>
#include "config.h"
#include "deskbus.h"

#if OLED_SH1106
U8G2_SH1106_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE, PIN_OLED_SCL, PIN_OLED_SDA);
#else
U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE, PIN_OLED_SCL, PIN_OLED_SDA);
#endif

struct Button {
  uint8_t pin;
  bool down = false;
  uint32_t since = 0;
  bool longFired = false;
  // returns 1 = short press (on release), 2 = long press (once, while held)
  int poll() {
    bool now = digitalRead(pin) == LOW;
    uint32_t t = millis();
    int ev = 0;
    if (now != down && t - since > 30) {  // 30 ms debounce
      if (!now && !longFired) ev = 1;
      down = now;
      since = t;
      longFired = false;
    } else if (down && !longFired && t - since > 1000) {
      longFired = true;
      ev = 2;
    }
    return ev;
  }
};

static Button btnA{PIN_BTN_ALLOW}, btnB{PIN_BTN_DENY};
static JsonDocument st;              // last state from deskd
static bool haveState = false;
static uint32_t lastPoll = 0, lastOk = 0, lastMotion = 0;
static bool present = true, screenOn = true;
static int shownId = 0;              // approval id on screen, and since when
static uint32_t shownSince = 0;
static String flash;                 // short message after a press
static uint32_t flashUntil = 0;

static void showFlash(const char* msg, uint32_t ms = 900) {
  flash = msg;
  flashUntil = millis() + ms;
}

// Word-wrap text into the box, small font. Returns lines used.
static int drawWrapped(const char* text, int x, int y, int w, int maxLines, int lineH) {
  String s(text);
  int line = 0;
  while (s.length() && line < maxLines) {
    int n = s.length();
    while (n > 0 && oled.getStrWidth(s.substring(0, n).c_str()) > w) n--;
    if (n < (int)s.length()) {               // break at a space if we can
      int sp = s.lastIndexOf(' ', n);
      if (sp > n / 2) n = sp;
    }
    if (line == maxLines - 1 && n < (int)s.length()) {
      String last = s.substring(0, max(0, n - 3)) + "...";
      oled.drawStr(x, y + line * lineH, last.c_str());
    } else {
      oled.drawStr(x, y + line * lineH, s.substring(0, n).c_str());
    }
    s = s.substring(n);
    s.trim();
    line++;
  }
  return line;
}

static const char* stateWord(const char* s) {
  if (!strcmp(s, "needs_input")) return "NEEDS YOU";
  if (!strcmp(s, "fleet_fail")) return "AGENT FAILED";
  if (!strcmp(s, "done")) return "DONE";
  if (!strcmp(s, "working")) return "WORKING";
  return "IDLE";
}

static void drawApprove() {
  JsonObject a = st["approval"];
  char buf[48];
  oled.setDrawColor(1);
  oled.drawBox(0, 0, 128, 12);
  oled.setDrawColor(0);
  oled.setFont(u8g2_font_6x10_tf);
  snprintf(buf, sizeof buf, "APPROVE? %s", (const char*)(a["tool"] | "?"));
  oled.drawStr(2, 9, buf);
  snprintf(buf, sizeof buf, "%ds", (int)(a["expires_in"] | 0));
  oled.drawStr(126 - oled.getStrWidth(buf), 9, buf);
  oled.setDrawColor(1);
  oled.setFont(u8g2_font_5x7_tf);
  oled.drawStr(0, 20, (const char*)(a["project"] | ""));
  drawWrapped(a["summary"] | "", 0, 29, 128, 4, 8);
  oled.drawHLine(0, 54, 128);
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(0, 63, "A: allow");
  oled.drawStr(80, 63, "B: deny");
  int more = (st["pending"] | 1) - 1;
  if (more > 0) {
    snprintf(buf, sizeof buf, "+%d", more);
    oled.drawStr(56, 63, buf);
  }
}

static void drawIdle() {
  char buf[40];
  JsonObject s = st["stats"];
  oled.setFont(u8g2_font_helvB10_tf);
  oled.drawStr(0, 12, stateWord(st["state"] | "idle"));
  oled.setFont(u8g2_font_5x7_tf);
  snprintf(buf, sizeof buf, "%d live", (int)(st["sessions"] | 0));
  oled.drawStr(127 - oled.getStrWidth(buf), 10, buf);
  oled.drawHLine(0, 15, 128);
  oled.setFont(u8g2_font_6x10_tf);
  snprintf(buf, sizeof buf, "prompts %d  tools %d", (int)(s["prompts"] | 0), (int)(s["tools"] | 0));
  oled.drawStr(0, 26, buf);
  snprintf(buf, sizeof buf, "ok %d  no %d  term %d", (int)(s["approved"] | 0), (int)(s["denied"] | 0),
           (int)(s["fallback"] | 0));
  oled.drawStr(0, 37, buf);
  if (st["fleet_fail"].is<const char*>()) {
    snprintf(buf, sizeof buf, "FAIL %s", (const char*)st["fleet_fail"]);
  } else {
    snprintf(buf, sizeof buf, "agents ok %d fail %d", (int)(s["fleet_ok"] | 0), (int)(s["fleet_fail"] | 0));
  }
  oled.drawStr(0, 48, buf);
  if (st["metric"].is<JsonObject>()) {
    oled.setFont(u8g2_font_5x7_tf);
    oled.drawStr(0, 63, st["metric"]["label"] | "");
    oled.setFont(u8g2_font_helvB10_tf);
    const char* v = st["metric"]["value"] | "";
    oled.drawStr(127 - oled.getStrWidth(v), 63, v);
  }
}

static void draw() {
  oled.clearBuffer();
  if (millis() < flashUntil) {
    oled.setFont(u8g2_font_helvB12_tf);
    oled.drawStr((128 - oled.getStrWidth(flash.c_str())) / 2, 38, flash.c_str());
  } else if (!deskbus::online()) {
    oled.setFont(u8g2_font_6x10_tf);
    oled.drawStr(0, 12, "No Wi-Fi");
    oled.drawStr(0, 28, "Approvals go to");
    oled.drawStr(0, 40, "the terminal.");
  } else if (!haveState || millis() - lastOk > 3000) {
    oled.setFont(u8g2_font_6x10_tf);
    oled.drawStr(0, 12, "No bridge (deskd)");
    oled.drawStr(0, 28, "Approvals go to");
    oled.drawStr(0, 40, "the terminal.");
    oled.setFont(u8g2_font_5x7_tf);
    oled.drawStr(0, 60, deskbus::ip().c_str());
  } else if (!strcmp(st["mode"] | "idle", "approve")) {
    drawApprove();
  } else {
    drawIdle();
  }
  oled.sendBuffer();
}

static void decide(const char* decision) {
  JsonDocument b;
  b["id"] = st["approval"]["id"];
  b["decision"] = decision;
  bool ok = deskbus::post("/board/decide", b);
  showFlash(ok ? (decision[0] == 'a' ? "APPROVED" : "DENIED") : "too late");
  st["mode"] = "idle";   // don't let a second press hit the same request before the next poll
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BTN_ALLOW, INPUT_PULLUP);
  pinMode(PIN_BTN_DENY, INPUT_PULLUP);
#if USE_PIR
  pinMode(PIN_PIR, INPUT);
#endif
  oled.begin();
  oled.clearBuffer();
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(0, 12, "desk console");
  oled.drawStr(0, 28, "joining Wi-Fi...");
  oled.sendBuffer();
  deskbus::begin("desk-console");
  lastMotion = millis();
}

void loop() {
  deskbus::loop();
  uint32_t now = millis();

#if USE_PIR
  if (digitalRead(PIN_PIR) == HIGH) lastMotion = now;
  present = now - lastMotion < AWAY_AFTER_MS;
#endif

  if (now - lastPoll >= POLL_MS) {
    lastPoll = now;
    JsonDocument d;
    if (deskbus::get(present ? "/board/console?present=1" : "/board/console?present=0", d)) {
      st = d;
      haveState = true;
      lastOk = now;
    }
  }

  bool approving = haveState && now - lastOk < 3000 && !strcmp(st["mode"] | "idle", "approve");
  if (approving && (int)st["approval"]["id"] != shownId) {
    shownId = st["approval"]["id"];
    shownSince = now;
  }
  // A press within 700 ms of a new request appearing was meant for the previous one: ignore it.
  bool armed = approving && now - shownSince > 700 && now > flashUntil;
  int a = btnA.poll(), b = btnB.poll();
  if (a || b) {
    lastMotion = now;        // a press means someone is here
    present = true;
  }
  if (armed && a == 1) decide("allow");
  else if (armed && b == 1) decide("deny");
  else if (!approving && a == 2) {
    JsonDocument empty;
    empty.to<JsonObject>();
    showFlash(deskbus::post("/board/clear", empty) ? "cleared" : "no bridge");
  }

  bool wantOn = present || approving || millis() < flashUntil;
  if (wantOn != screenOn) {
    oled.setPowerSave(wantOn ? 0 : 1);
    screenOn = wantOn;
  }
  static uint32_t lastDraw = 0;
  if (screenOn && now - lastDraw > 100) {
    lastDraw = now;
    draw();
  }
}
