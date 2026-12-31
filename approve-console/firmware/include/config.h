#pragma once
// ---- Pins and options. Change here, not in the code. See WIRING.md. ----

// Console board (env:console)
#define PIN_OLED_SDA      21
#define PIN_OLED_SCL      22
#define OLED_SH1106       0      // 1 if the 0.96" OLED shows garbage/offset columns (SH1106 chip, not SSD1306)
#define PIN_BTN_ALLOW     32     // button to GND, internal pull-up
#define PIN_BTN_DENY      33     // button to GND, internal pull-up
#define USE_PIR           0      // 1 when the motion sensor (HC-SR501) is wired
#define PIN_PIR           27     // PIR OUT pin. PIR VCC to 5V (VIN), GND to GND
#define AWAY_AFTER_MS     (5UL * 60 * 1000)  // no motion this long = away: screen off, approvals go to terminal

// Light board (env:light)
#define PIN_LEDS          16     // ring/strip DIN, through a 330 ohm resistor
#define LED_COUNT         16     // 16 for the ring, 60 for the 1 m strip
#define LED_MAX_BRIGHT    40     // 0-255. Keep low on USB power (16 LEDs at full white = ~1 A)
#define PIN_TOUCH         T0     // GPIO4. A jumper wire you touch to clear "done" and fleet failures
#define PIN_ONBOARD_LED   2      // blue LED on most ESP32 DevKits; mirrors the state with no ring at all
#define PIN_BOOT_BTN      0      // BOOT button also clears

// Both
#define POLL_MS           400    // how often a board asks deskd for state
