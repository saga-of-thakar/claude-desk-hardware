#!/bin/sh
# Tell the ESP32 desk light what this Claude Code session is doing.
# Usage (from a hook): esp32-status.sh working|waiting|done|end   (hook JSON arrives on stdin)
# Never blocks Claude: the request runs in the background and fails silently if the board is off.
json=$(cat)
sid=$(printf '%s' "$json" | sed -n 's/.*"session_id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' | head -n 1 | cut -c1-8)
( curl -4 -s -m 3 "http://esp32.local/claude?st=$1&s=${sid:-unknown}" >/dev/null 2>&1 & )
exit 0
