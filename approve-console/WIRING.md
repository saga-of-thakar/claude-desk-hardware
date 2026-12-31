# Wiring

No soldering for anything below, except the 16-LED ring if it came without pins (see the end).

The 30-pin ESP32 DevKit is wide. On one breadboard it covers all holes on one side. Put the board across the
**join of the two breadboards** (left pin row in one, right pin row in the other), so each side has free holes.

## Board 1: desk console (approve button + desk display)

| Part | Part pin | ESP32 pin |
|---|---|---|
| OLED 0.96" (I2C) | VCC | 3V3 |
| | GND | GND |
| | SDA | GPIO21 |
| | SCL | GPIO22 |
| Button A (allow) | one leg | GPIO32 |
| | diagonal leg | GND |
| Button B (deny) | one leg | GPIO33 |
| | diagonal leg | GND |
| Motion sensor HC-SR501 (optional) | VCC | VIN (5V) |
| | OUT | GPIO27 |
| | GND | GND |

- 4-leg push buttons: place them across the middle gap of the breadboard. Use two legs on opposite corners,
  so you never wire two legs that are always connected.
- No resistors needed for buttons: the code turns on the ESP32's internal pull-up.
- Motion sensor: set `USE_PIR 1` in `firmware/include/config.h`. Turn its "time" knob fully anticlockwise
  (shortest) and the jumper to "repeat" (H) if it has one. It needs about 60 s to settle after power on.
- If the OLED shows noise or a shifted picture, it is an SH1106 chip: set `OLED_SH1106 1`.

## Board 2: status light

| Part | Part pin | ESP32 pin |
|---|---|---|
| LED ring 16 / strip | 5V / VCC | VIN (5V) |
| | GND | GND |
| | DIN | GPIO16, through a 330 ohm resistor (from the resistor box) |
| Touch wire | a bare jumper wire end | GPIO4 (T0) |

- Keep `LED_MAX_BRIGHT` at 40 on USB power. 16 LEDs at full white draw about 1 A.
- The touch wire: keep it short. Long loose wires pick up noise and the light clears itself.
  The code already takes the median of 5 readings and needs 3 hits in a row.
- With no ring at all, the onboard blue LED still shows the state (glow, blinks, solid).
- **16-LED ring:** many rings come as bare pads. If yours has no pins or wires, it needs soldering.
  You can use an LED strip with a connector instead (set `LED_COUNT` to match), or run with only the onboard LED.
