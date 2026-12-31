#!/usr/bin/env python3
"""deskctl: talk to deskd from the terminal, cron jobs and agents.

  deskctl status                          full state as JSON
  deskctl fleet NAME ok|fail [NOTE]       report one agent run (status light + display)
  deskctl run NAME -- CMD ARGS...         run CMD, report ok/fail by its exit code, pass the exit code on
  deskctl metric LABEL VALUE              show a live number on the desk display
  deskctl clear                           same as touching the light / long press on the console
  deskctl test-approve [TOOL] [TEXT]      send a fake approval request, print the decision
  deskctl sim-console                     act as the console board in this terminal (a=allow, d=deny)
  deskctl sim-light                       print what the light board would show
"""
import json, os, subprocess, sys, time, urllib.request

URL = os.environ.get("DESKD_URL", "http://127.0.0.1:8787")


def token():
    if os.environ.get("DESKD_TOKEN"):
        return os.environ["DESKD_TOKEN"]
    try:
        with open(os.path.expanduser("~/.deskd/token")) as f:   # deskd makes it on first start
            return f.read().strip()
    except OSError:
        return ""


def call(path, body=None, timeout=5):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(URL + path, data=data, headers={"Content-Type": "application/json", "X-Desk-Token": token()})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.load(r)


def report(name, ok, note=""):
    try:
        call("/fleet", {"name": name, "ok": ok, "note": note}, timeout=5)
    except Exception as e:  # reporting must never break the job itself
        print(f"deskctl: could not reach deskd ({e})", file=sys.stderr)


def sim_console():
    import select, termios, tty
    fd = sys.stdin.fileno()
    old = termios.tcgetattr(fd)
    tty.setcbreak(fd)
    try:
        while True:
            b = call("/board/console?present=1")
            line = f"[{b['state']}] sessions={b['sessions']} " + " ".join(f"{k}={v}" for k, v in b["stats"].items())
            if b["mode"] == "approve":
                a = b["approval"]
                line = f"APPROVE? {a['tool']} ({a['project']}): {a['summary']}  [a]llow [d]eny  {a['expires_in']}s"
            print("\r\033[K" + line[:200], end="", flush=True)
            if select.select([sys.stdin], [], [], 0.4)[0]:
                k = sys.stdin.read(1)
                if b["mode"] == "approve" and k in "ad":
                    call("/board/decide", {"id": b["approval"]["id"], "decision": "allow" if k == "a" else "deny"})
                elif k == "c":
                    call("/board/clear", {})
                elif k == "q":
                    break
    except KeyboardInterrupt:
        pass
    finally:
        termios.tcsetattr(fd, termios.TCSADRAIN, old)
        print()


def main(argv):
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__); return 0
    cmd, rest = argv[0], argv[1:]
    if cmd == "status":
        print(json.dumps(call("/status"), indent=2)); return 0
    if cmd == "fleet" and len(rest) >= 2:
        report(rest[0], rest[1] in ("ok", "pass", "0", "true"), " ".join(rest[2:])); return 0
    if cmd == "run" and "--" in rest:
        name, c = rest[0], rest[rest.index("--") + 1:]
        t = time.time()
        rc = subprocess.call(c)
        report(name, rc == 0, f"exit {rc} in {int(time.time() - t)}s")
        return rc
    if cmd == "metric" and len(rest) == 2:
        call("/metric", {"label": rest[0], "value": rest[1]}); return 0
    if cmd == "clear":
        call("/board/clear", {}); return 0
    if cmd == "test-approve":
        tool = rest[0] if rest else "Bash"
        text = " ".join(rest[1:]) or "git push origin main"
        r = call("/hook/approve", {"session_id": "test", "cwd": os.getcwd(), "tool_name": tool,
                                   "tool_input": {"command": text}}, timeout=60)
        print(r["decision"]); return 0
    if cmd == "sim-console":
        sim_console(); return 0
    if cmd == "sim-light":
        while True:
            print(json.dumps(call("/board/light")), flush=True); time.sleep(1)
    print(__doc__); return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
