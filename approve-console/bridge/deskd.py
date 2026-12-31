#!/usr/bin/env python3
"""deskd: the Mac-side bridge between Claude Code hooks, agents and the ESP32 boards.

Standard library only. Run:  python3 bridge/deskd.py  (listens on 0.0.0.0:8787)

Who talks to it:
  hooks/status.py   POST /hook/status    every Claude Code hook event (fire and forget)
  hooks/approve.py  POST /hook/approve   PermissionRequest; blocks until a button press or timeout
  deskctl.py        POST /fleet /metric  agent runs and live numbers
  console board     GET  /board/console  OLED + buttons; POST /board/decide, /board/clear
  light board       GET  /board/light    LED ring; POST /board/clear

Safety rule: an approval is only routed to the board when a console board polled in the
last CONSOLE_FRESH_S seconds and reports someone present. Otherwise /hook/approve answers
"ask" at once and Claude Code shows its normal terminal prompt. Timeout also answers "ask".
Nothing is ever approved by default.

Access: calls from this Mac (127.0.0.1) need nothing. Every call from the network needs the
header X-Desk-Token, whose value is in ~/.deskd/token (made on first start; copy it into secrets.h).
Commands longer than the OLED can show go straight to the terminal, so you never approve what you can't read.
"""
from __future__ import annotations

import argparse
import itertools
import json
import os
import secrets
import threading
import time
from datetime import date
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

CONSOLE_FRESH_S = 5.0          # console board must have polled this recently
APPROVE_WAIT_S = 45.0          # how long a hook waits for a button press
WORKING_STALE_S = 10 * 60      # a "working" session with no events for this long becomes idle
DONE_STALE_S = 30 * 60         # "done" fades to idle after this long
FLEET_HISTORY = 16             # one pixel per run on a 16-LED ring
SUMMARY_MAX = 96              # what fits on the OLED (4 lines x ~24 chars); longer goes to the terminal
STATE_FILE = Path(os.environ.get("DESKD_STATE", Path.home() / ".deskd" / "state.json"))

# Overall state priority, highest first. Used by both boards.
PRIORITY = ["needs_input", "fleet_fail", "done", "working", "idle"]

LIGHT = {
    # state: (pattern, rgb)
    "needs_input": ("blink2", (255, 140, 0)),
    "fleet_fail": ("alert", (255, 0, 0)),
    "done": ("solid", (0, 200, 60)),
    "working": ("glow", (90, 60, 255)),
    "idle": ("off", (0, 0, 0)),
}


def _short(text: str, n: int) -> str:
    text = " ".join(str(text).split())
    return text if len(text) <= n else text[: n - 3] + "..."


# Tools the console may approve: the field it shows, and extra fields that do not change what happens.
# Everything else goes to the terminal, because the small screen would hide part of the request.
SHOWABLE = {
    "Bash": ("command", {"description", "timeout"}),
    "Read": ("file_path", {"offset", "limit", "pages"}),
    "WebSearch": ("query", set()),
}


def summarize_tool(tool: str, tool_input: dict) -> str | None:
    """The whole request as one line for the OLED, or None if the screen cannot show all of it."""
    ti = tool_input or {}
    if tool not in SHOWABLE:
        return None
    field, harmless = SHOWABLE[tool]
    text = ti.get(field)
    if not isinstance(text, str) or not text.strip() or set(ti) - {field} - harmless:
        return None
    text = text.strip()
    if len(text) > SUMMARY_MAX or not text.isascii() or not text.isprintable():   # new lines, hidden or unusual characters
        return None
    return text


class Desk:
    """All state, guarded by one lock. Pure logic, no HTTP, so tests can drive it."""

    def __init__(self, state_file: Path | None = STATE_FILE, clock=time.time):
        self.lock = threading.Condition()
        self.clock = clock
        self.state_file = state_file
        self.sessions: dict[str, dict] = {}        # session_id -> {state, t, cwd}
        self.approvals: list[dict] = []            # FIFO of pending approvals
        self.decisions: dict[int, str] = {}        # approval id -> allow|deny
        self.ids = itertools.count(1)
        self.console_seen = 0.0
        self.console_present = True
        self.light_seen = 0.0
        self.fleet_runs: list[dict] = []           # newest last
        self.fleet_unacked_fail = 0
        self.metric: dict | None = None
        self.day = date.today().isoformat()
        self.counts = self._zero_counts()
        self._load()

    # ---- persistence (daily counts and fleet history only) ----
    @staticmethod
    def _zero_counts():
        return {"prompts": 0, "tools": 0, "approved": 0, "denied": 0, "fallback": 0,
                "fleet_ok": 0, "fleet_fail": 0}

    def _load(self):
        if not self.state_file or not self.state_file.exists():
            return
        try:
            data = json.loads(self.state_file.read_text())
        except (OSError, ValueError):
            return
        if data.get("day") == self.day:
            self.counts.update(data.get("counts", {}))
        self.fleet_runs = data.get("fleet_runs", [])[-FLEET_HISTORY:]
        self.fleet_unacked_fail = int(data.get("fleet_unacked_fail", 0))
        self.metric = data.get("metric")

    def _save(self):
        if not self.state_file:
            return
        try:
            self.state_file.parent.mkdir(parents=True, exist_ok=True)
            tmp = self.state_file.with_suffix(".tmp")
            tmp.write_text(json.dumps({
                "day": self.day, "counts": self.counts, "fleet_runs": self.fleet_runs,
                "fleet_unacked_fail": self.fleet_unacked_fail, "metric": self.metric,
            }))
            tmp.replace(self.state_file)
        except OSError:
            pass

    def _roll_day(self):
        today = date.today().isoformat()
        if today != self.day:
            self.day = today
            self.counts = self._zero_counts()

    # ---- Claude Code hook events ----
    def hook_event(self, ev: dict):
        name = ev.get("hook_event_name", "")
        sid = ev.get("session_id") or "unknown"
        now = self.clock()
        with self.lock:
            self._roll_day()
            s = self.sessions.setdefault(sid, {"state": "idle", "t": now, "cwd": ev.get("cwd", "")})
            if name == "SessionEnd":
                self.sessions.pop(sid, None)
            elif name == "UserPromptSubmit":
                self.counts["prompts"] += 1
                s["state"] = "working"
            elif name in ("PreToolUse", "PostToolUse", "PostToolUseFailure"):
                if name == "PostToolUse":
                    self.counts["tools"] += 1
                s["state"] = "working"
            elif name == "Notification":
                # idle_prompt fires ~60 s after Stop while waiting for the next prompt: that is "done", not "needs me"
                if ev.get("notification_type") not in ("auth_success", "idle_prompt"):
                    s["state"] = "needs_input"
            elif name == "PermissionRequest":
                s["state"] = "needs_input"
            elif name == "Stop":
                s["state"] = "done"
            elif name == "SessionStart":
                s["state"] = "idle"
            s["t"] = now
            self._save()
            self.lock.notify_all()

    # ---- approvals ----
    def console_ready(self) -> bool:
        return (self.clock() - self.console_seen) < CONSOLE_FRESH_S and self.console_present

    def request_approval(self, ev: dict, wait_s: float = APPROVE_WAIT_S) -> str:
        """Blocks. Returns allow | deny | ask. 'ask' means: let the terminal prompt handle it."""
        tool = ev.get("tool_name", "?")
        summary = summarize_tool(tool, ev.get("tool_input", {}))
        with self.lock:
            if summary is None or not self.console_ready():
                self.counts["fallback"] += 1
                return "ask"
            aid = next(self.ids)
            sid = ev.get("session_id") or "unknown"
            self.approvals.append({
                "id": aid, "tool": tool,
                "summary": summary,
                "project": Path(ev.get("cwd", "") or ".").name,
                "session": sid, "t": self.clock(), "deadline": self.clock() + wait_s,
            })
            self.sessions.setdefault(sid, {"state": "idle", "t": self.clock(), "cwd": ev.get("cwd", "")})
            self.sessions[sid]["state"] = "needs_input"
            self.lock.notify_all()
            end = time.monotonic() + wait_s
            while aid not in self.decisions:
                left = end - time.monotonic()
                if left <= 0:
                    break
                self.lock.wait(min(left, 1.0))
            decision = self.decisions.pop(aid, "ask")
            self.approvals = [a for a in self.approvals if a["id"] != aid]
            key = {"allow": "approved", "deny": "denied"}.get(decision, "fallback")
            self.counts[key] += 1
            if decision == "allow" and sid in self.sessions:
                self.sessions[sid]["state"] = "working"
            self._save()
            self.lock.notify_all()
            return decision

    def decide(self, aid: int, decision: str) -> bool:
        if decision not in ("allow", "deny"):
            return False
        with self.lock:
            if not any(a["id"] == aid for a in self.approvals):
                return False
            self.decisions[aid] = decision
            self.lock.notify_all()
            return True

    # ---- fleet and metric ----
    def fleet(self, name: str, ok: bool, note: str = ""):
        with self.lock:
            self._roll_day()
            self.fleet_runs.append({"name": _short(name, 24), "ok": bool(ok), "note": _short(note, 60), "t": self.clock()})
            self.fleet_runs = self.fleet_runs[-FLEET_HISTORY:]
            if ok:
                self.counts["fleet_ok"] += 1
            else:
                self.counts["fleet_fail"] += 1
                self.fleet_unacked_fail += 1
            self._save()

    def set_metric(self, label: str, value: str):
        with self.lock:
            self.metric = {"label": _short(label, 20), "value": _short(value, 12), "t": self.clock()}
            self._save()

    def clear(self):
        """Touch / long press on a board: done and stale needs_input -> idle, fleet failures acknowledged.
        A pending approval still shows: it lives in self.approvals, not in session state."""
        with self.lock:
            for s in self.sessions.values():
                if s["state"] in ("done", "needs_input"):
                    s["state"] = "idle"
            self.fleet_unacked_fail = 0
            self._save()

    # ---- what the boards see ----
    def _session_states(self):
        now = self.clock()
        out = []
        for s in self.sessions.values():
            st, age = s["state"], now - s["t"]
            if st == "working" and age > WORKING_STALE_S:
                st = "idle"
            if st == "done" and age > DONE_STALE_S:
                st = "idle"
            out.append(st)
        return out

    def overall(self) -> str:
        states = set(self._session_states())
        if self.approvals:
            states.add("needs_input")
        if self.fleet_unacked_fail:
            states.add("fleet_fail")
        for p in PRIORITY:
            if p in states:
                return p
        return "idle"

    def board_console(self, present: bool | None = None) -> dict:
        with self.lock:
            self._roll_day()
            self.console_seen = self.clock()
            if present is not None:
                self.console_present = present
            st = self.overall()
            body = {"state": st, "stats": dict(self.counts),
                    "sessions": sum(1 for x in self._session_states() if x != "idle"),
                    "metric": self.metric, "pending": len(self.approvals)}
            if self.approvals:
                a = self.approvals[0]
                body["mode"] = "approve"
                body["approval"] = {"id": a["id"], "tool": a["tool"], "summary": a["summary"],
                                    "project": a["project"],
                                    "expires_in": max(0, int(a["deadline"] - self.clock()))}
            else:
                body["mode"] = "idle"
            last_fail = next((r for r in reversed(self.fleet_runs) if not r["ok"]), None)
            if self.fleet_unacked_fail and last_fail:
                body["fleet_fail"] = last_fail["name"]
            return body

    def board_light(self) -> dict:
        with self.lock:
            self.light_seen = self.clock()
            st = self.overall()
            pattern, rgb = LIGHT[st]
            return {"state": st, "pattern": pattern, "color": list(rgb),
                    "history": "".join("g" if r["ok"] else "r" for r in self.fleet_runs)}

    def status(self) -> dict:
        with self.lock:
            now = self.clock()
            return {"overall": self.overall(), "counts": self.counts, "day": self.day,
                    "sessions": {k: {**v, "age_s": int(now - v["t"])} for k, v in self.sessions.items()},
                    "approvals": self.approvals, "fleet_runs": self.fleet_runs,
                    "fleet_unacked_fail": self.fleet_unacked_fail, "metric": self.metric,
                    "console_seen_s": int(now - self.console_seen) if self.console_seen else None,
                    "console_present": self.console_present,
                    "light_seen_s": int(now - self.light_seen) if self.light_seen else None}


def make_handler(desk: Desk, approve_wait: float, token: str):
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"   # keep-alive for the boards' polling

        def log_message(self, fmt, *args):
            if os.environ.get("DESKD_VERBOSE"):
                super().log_message(fmt, *args)

        def _json(self, code: int, obj):
            data = json.dumps(obj).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def _body(self) -> dict:
            n = int(self.headers.get("Content-Length") or 0)
            if not n:
                return {}
            try:
                v = json.loads(self.rfile.read(n))
                return v if isinstance(v, dict) else {}
            except ValueError:
                return {}

        def _allowed(self, path: str) -> bool:
            # Every caller needs the token, also on this Mac: a web page or another program must not approve anything.
            return bool(token) and secrets.compare_digest(self.headers.get("X-Desk-Token", ""), token)

        def do_GET(self):
            u = urlparse(self.path)
            if not self._allowed(u.path):
                return self._json(403, {"error": "forbidden"})
            q = parse_qs(u.query)
            if u.path == "/board/console":
                present = None
                if "present" in q:
                    present = q["present"][0] not in ("0", "false")
                return self._json(200, desk.board_console(present))
            if u.path == "/board/light":
                return self._json(200, desk.board_light())
            if u.path in ("/", "/status"):
                return self._json(200, desk.status())
            return self._json(404, {"error": "not found"})

        def do_POST(self):
            u = urlparse(self.path)
            b = self._body()
            if not self._allowed(u.path):
                return self._json(403, {"error": "forbidden"})
            if u.path == "/hook/status":
                desk.hook_event(b)
                return self._json(200, {"ok": True})
            if u.path == "/hook/approve":
                wait = float(b.pop("_wait", approve_wait))
                return self._json(200, {"decision": desk.request_approval(b, wait)})
            if u.path == "/board/decide":
                ok = desk.decide(int(b.get("id", 0)), str(b.get("decision", "")))
                return self._json(200 if ok else 409, {"ok": ok})
            if u.path == "/board/clear":
                desk.clear()
                return self._json(200, {"ok": True})
            if u.path == "/fleet":
                desk.fleet(str(b.get("name", "agent")), bool(b.get("ok", False)), str(b.get("note", "")))
                return self._json(200, {"ok": True})
            if u.path == "/metric":
                desk.set_metric(str(b.get("label", "")), str(b.get("value", "")))
                return self._json(200, {"ok": True})
            return self._json(404, {"error": "not found"})

    return H


def load_token(path: Path = STATE_FILE.parent / "token") -> str:
    """Shared secret for the boards. Made once, kept in ~/.deskd/token (mode 600)."""
    if os.environ.get("DESKD_TOKEN"):
        return os.environ["DESKD_TOKEN"]
    try:
        return path.read_text().strip()
    except OSError:
        tok = secrets.token_hex(12)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(tok + "\n")
        path.chmod(0o600)
        return tok


def serve(host: str, port: int, desk: Desk | None = None, approve_wait: float = APPROVE_WAIT_S, token: str = ""):
    desk = desk or Desk()
    srv = ThreadingHTTPServer((host, port), make_handler(desk, approve_wait, token))
    srv.daemon_threads = True
    return srv, desk


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--host", default=os.environ.get("DESKD_BIND", "0.0.0.0"))
    ap.add_argument("--port", type=int, default=int(os.environ.get("DESKD_PORT", 8787)))
    ap.add_argument("--approve-wait", type=float, default=float(os.environ.get("DESKD_APPROVE_WAIT", APPROVE_WAIT_S)))
    a = ap.parse_args()
    srv, _ = serve(a.host, a.port, approve_wait=a.approve_wait, token=load_token())
    print(f"deskd listening on {a.host}:{a.port} (board token in {STATE_FILE.parent / 'token'})", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
