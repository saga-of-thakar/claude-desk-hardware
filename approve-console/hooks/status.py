#!/usr/bin/env python3
"""Claude Code hook (all status events): forward the event to deskd. Never blocks, never fails.

Register it with "async": true. If deskd is down, it gives up after 0.3 s and exits 0.
"""
import json, os, sys, urllib.request

URL = os.environ.get("DESKD_URL", "http://127.0.0.1:8787")


def token():
    if os.environ.get("DESKD_TOKEN"):
        return os.environ["DESKD_TOKEN"]
    try:
        with open(os.path.expanduser("~/.deskd/token")) as f:   # deskd makes it on first start
            return f.read().strip()
    except OSError:
        return ""

def main():
    try:
        ev = json.load(sys.stdin)
        keep = {k: ev.get(k) for k in ("hook_event_name", "session_id", "cwd", "notification_type", "tool_name")}
        req = urllib.request.Request(URL + "/hook/status", data=json.dumps(keep).encode(),
                                     headers={"Content-Type": "application/json", "X-Desk-Token": token()})
        urllib.request.urlopen(req, timeout=0.3).read()
    except Exception:
        pass
    return 0

if __name__ == "__main__":
    sys.exit(main())
