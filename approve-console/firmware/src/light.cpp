// Status light: LED ring (16) or strip (60), plus the onboard blue LED as a fallback.
//
// deskd decides the state; this board only draws it:
//   needs_input  amber, two quick blinks      (a Claude session or approval waits for you)
//   fleet_fail   red, fast blink              (an agent run failed and nobody cleared it)
//   done         green, solid                 (a session finished)
//   working      violet, slow glow            (Claude is working)
//   idle         off, or the last 16 agent runs as dim green/red pixels
//   no deskd     one dim blue pixel walking   (board is up, bridge is not)
// Touch the wire on GPIO4 or press BOOT to clear "done" and fleet failures.
#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include <ArduinoJson.h>
#include "config.h"
#include "deskbus.h"

static Adafruit_NeoPixel leds(LED_COUNT, PIN_LEDS, NEO_GRB + NEO_KHZ800);

static String pattern = "boot";
static uint8_t cr = 0, cg = 0, cb = 0;
static String history;
static uint32_t lastPoll = 0, lastOk = 0;

// ---- touch: loose wires are antennas, so take the median of 5 and need 3 hits in a row ----
static uint16_t touchBase = 0;
static uint16_t touchMedian() {
  uint16_t v[5];
  for (int i = 0; i < 5; i++) v[i] = touchRead(PIN_TOUCH);
  for (int i = 1; i < 5; i++)
    for (int j = i; j > 0 && v[j - 1] > v[j]; j--) { uint16_t t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
  return v[2];
}

static bool touched() {
  static uint8_t hits = 0;
  static uint32_t last = 0, cooldown = 0;
  if (millis() - last < 40) return false;
  last = millis();
  uint16_t m = touchMedian();
  if (m < touchBase * 6 / 10) hits++;
  else { hits = 0; if (m > touchBase) touchBase = (touchBase * 15 + m) / 16; }  // track drift upwards
  if (hits >= 3 && millis() > cooldown) {
    hits = 0;
    cooldown = millis() + 1500;
    return true;
  }
  return false;
}

static void fill(uint8_t level) {  // level 0-255 scales the current colour
  uint32_t c = leds.Color(cr * level / 255, cg * level / 255, cb * level / 255);
  for (int i = 0; i < LED_COUNT; i++) leds.setPixelColor(i, c);
  digitalWrite(PIN_ONBOARD_LED, level > 60 ? HIGH : LOW);
}

static void render() {
  uint32_t t = millis();
  if (pattern == "boot" || t - lastOk > 3000) {          // no bridge: one dim blue pixel walking
    leds.clear();
    leds.setPixelColor((t / 150) % LED_COUNT, leds.Color(0, 0, 25));
    digitalWrite(PIN_ONBOARD_LED, (t / 1000) % 2);
  } else if (pattern == "glow") {                          // slow breathe, 3 s period
    float p = (1 - cosf(2 * PI * (t % 3000) / 3000.0f)) / 2;
    fill(20 + (uint8_t)(235 * p));
  } else if (pattern == "blink2") {                        // on-off-on, then a pause, 1.5 s period
    uint32_t p = t % 1500;
    fill((p < 150 || (p > 300 && p < 450)) ? 255 : 0);
  } else if (pattern == "alert") {                         // fast blink, 0.5 s period
    fill((t % 500) < 250 ? 255 : 0);
  } else if (pattern == "solid") {
    fill(255);
  } else {                                                  // off: show agent history if any
    leds.clear();
    digitalWrite(PIN_ONBOARD_LED, LOW);
    for (int i = 0; i < (int)history.length() && i < LED_COUNT; i++)
      leds.setPixelColor(i, history[i] == 'g' ? leds.Color(0, 12, 0) : leds.Color(14, 0, 0));
  }
  leds.show();
}

static void clearState() {
  JsonDocument empty;
  empty.to<JsonObject>();
  if (deskbus::post("/board/clear", empty)) {
    pattern = "off";   // instant feedback; next poll confirms
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_ONBOARD_LED, OUTPUT);
  pinMode(PIN_BOOT_BTN, INPUT_PULLUP);
  leds.begin();
  leds.setBrightness(LED_MAX_BRIGHT);
  leds.clear();
  leds.show();
  uint32_t sum = 0;
  for (int i = 0; i < 8; i++) { sum += touchMedian(); delay(20); }
  touchBase = sum / 8;
  Serial.printf("[light] touch baseline %u\n", touchBase);
  deskbus::begin("desk-light");
}

void loop() {
  deskbus::loop();
  uint32_t now = millis();
  if (now - lastPoll >= POLL_MS) {
    lastPoll = now;
    JsonDocument d;
    if (deskbus::get("/board/light", d)) {
      pattern = (const char*)(d["pattern"] | "off");
      cr = d["color"][0] | 0;
      cg = d["color"][1] | 0;
      cb = d["color"][2] | 0;
      history = (const char*)(d["history"] | "");
      lastOk = now;
    }
  }
  if (touched() || digitalRead(PIN_BOOT_BTN) == LOW) {
    clearState();
    delay(200);
  }
  static uint32_t lastFrame = 0;
  if (now - lastFrame >= 20) {   // 50 fps
    lastFrame = now;
    render();
  }
}
