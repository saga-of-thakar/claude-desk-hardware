#!/usr/bin/env python3
"""Claude Code PermissionRequest hook: ask the desk console's buttons.

Outcomes:
  button A  -> print allow JSON
  button B  -> print deny JSON
  anything else (deskd down, no console board online, nobody present, timeout, error)
            -> print nothing, exit 0, and Claude Code shows its normal terminal prompt.
This hook never approves on its own.
"""
import json, os, sys, urllib.request

URL = os.environ.get("DESKD_URL", "http://127.0.0.1:8787")
WAIT = float(os.environ.get("DESKD_APPROVE_WAIT", "45"))


def token():
    if os.environ.get("DESKD_TOKEN"):
        return os.environ["DESKD_TOKEN"]
    try:
        with open(os.path.expanduser("~/.deskd/token")) as f:   # deskd makes it on first start
            return f.read().strip()
    except OSError:
        return ""

def out(behavior, **extra):
    print(json.dumps({"hookSpecificOutput": {"hookEventName": "PermissionRequest",
                                             "decision": {"behavior": behavior, **extra}}}))

def main():
    try:
        ev = json.load(sys.stdin)
        body = {k: ev.get(k) for k in ("session_id", "cwd", "tool_name", "tool_input")}
        body["_wait"] = WAIT
        req = urllib.request.Request(URL + "/hook/approve", data=json.dumps(body).encode(),
                                     headers={"Content-Type": "application/json", "X-Desk-Token": token()})
        decision = json.load(urllib.request.urlopen(req, timeout=WAIT + 5)).get("decision")
    except Exception:
        return 0
    if decision == "allow":
        out("allow")
    elif decision == "deny":
        out("deny", message="Denied with the desk button. Ask the user before trying another way.")
    return 0

if __name__ == "__main__":
    sys.exit(main())
