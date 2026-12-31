# Approve console

A small screen with two buttons for Claude Code. When Claude asks for permission, the request shows on the screen: press A to allow, B to deny. When nothing is waiting, it shows what your sessions and agents are doing. A second board drives an LED ring.

**Status: built and tested in software, not yet run on the real boards.** 20 tests pass and the firmware compiles. The [desk light](../desk-light) is the part that runs on real hardware.

## Rules it must not break

- **Never approve by default.** If the bridge is down, the board is offline, nobody is there, or 45 seconds pass, the normal terminal prompt decides.
- **Never approve what the screen cannot show.** Only short, one-line shell commands, file reads and web searches can be approved here. Edits, file writes and every other tool go to the terminal.
- **No accidental second press.** The board ignores the buttons for 700 ms after a new request appears.
- **Only trusted callers.** Every request needs a token, also from programs on the same Mac.

Wiring: [WIRING.md](WIRING.md)

## 1. Run the bridge (no hardware needed)

```sh
python3 bridge/deskd.py                     # leave running; or install the launchd job below
python3 bridge/deskctl.py sim-console       # second terminal: acts as the console board (a/d/c/q)
python3 bridge/deskctl.py test-approve Bash "git push"   # third terminal: press a or d in the sim
```

## 2. Hook it into Claude Code

Merge `hooks/settings-snippet.json` into `~/.claude/settings.json` (or one project's `.claude/settings.json`
to try it first). Paths assume you cloned this repo to `~/claude-desk-hardware`.
With deskd stopped, the hooks send nothing and exit at once. The tests check this on the bridge side; check it once
in real Claude Code too (next line).

Test once after installing: stop deskd, run something that needs permission, and check the normal prompt appears.

## 3. Flash the boards

```sh
python3 -m venv ~/.pio-venv && ~/.pio-venv/bin/pip install platformio   # once
cd firmware
cp include/secrets.example.h include/secrets.h      # fill in Wi-Fi, the Mac's IP, an OTA password
cp ota.ini.example ota.ini                         # same OTA password
~/.pio-venv/bin/pio run -e console -t upload       # board 1 on USB
~/.pio-venv/bin/pio run -e light -t upload         # board 2 on USB
~/.pio-venv/bin/pio device monitor                 # serial log
# later, over Wi-Fi:  ~/.pio-venv/bin/pio run -e console_ota -t upload
```

The Mac's IP: `ipconfig getifaddr en0`. The board token: `cat ~/.deskd/token` (deskd makes it on first start).
deskd listens on all interfaces so the boards can reach it.
If the board does not show up as a serial port, the cable may be charge-only, or the board needs the CH340 driver.

## 4. Agents and numbers

```sh
python3 bridge/deskctl.py run gst-recon -- python3 my_agent.py   # reports ok/fail by exit code
python3 bridge/deskctl.py fleet inbox-agent fail "timeout"
python3 bridge/deskctl.py metric "Invoices" 1204
```

## 5. Keep deskd running

```sh
sed "s#__HARDWARE_DIR__#$PWD#" launchd/in.sagathakar.deskd.plist > ~/Library/LaunchAgents/in.sagathakar.deskd.plist
launchctl load ~/Library/LaunchAgents/in.sagathakar.deskd.plist     # logs: /tmp/deskd.log
```

## Build status

- Bridge and hooks: 20 tests pass. Run `python3 -m unittest discover -s tests`.
- Firmware: `console` and `light` compile.
- Not yet tested on a real board.
