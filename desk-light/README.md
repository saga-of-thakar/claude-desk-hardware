# Desk light

A light on my desk that shows what Claude Code is doing, on an ESP32 board with its built-in LED.

| Light | Meaning |
|---|---|
| Slow glow | Working |
| Fast double blink | It needs you |
| Solid | Done |

Touch any touch pin or press BOOT to clear it. With several sessions open, the most urgent state wins. There is also a live page at `http://esp32.local`.

**Status: running on a real board.**

## What went wrong on the real board

- **The light blinked on its own.** Loose jumper wires act as antennas: readings moved by up to 50% with nobody touching them. The code now takes the middle of the last 5 readings, and a touch must last 3 readings.
- **The page froze for up to 5 seconds.** The browser held a spare connection open and the simple web server waited on it. Moving to an async server with a WebSocket brought updates down to 13 to 170 ms.

None of this showed up until the board was on the desk.

## Set up

```sh
cp include/secrets.example.h include/secrets.h    # Wi-Fi and an update password; git-ignored
cp ota.ini.example ota.ini                        # the same update password; git-ignored
pio run -e esp32dev -t upload                     # first time, over USB
pio run -e ota -t upload                          # later, over Wi-Fi
```

Copy `hooks/esp32-status.sh` to `~/.claude/hooks/` and call it from `~/.claude/settings.json`:

| Claude Code event | Argument |
|---|---|
| UserPromptSubmit, PostToolUse | `working` |
| PermissionRequest, Notification | `waiting` |
| Stop | `done` |
| SessionEnd | `end` |

The script runs in the background, so Claude is never slowed down, even with the board unplugged.

## Limit

The board accepts status messages from anyone on the same Wi-Fi, without a password. They can only change the light. Use it on a home network.
