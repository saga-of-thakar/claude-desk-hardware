"""Run: python3 -m unittest discover -s tests -v"""
import json, os, subprocess, sys, threading, time, unittest, urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "bridge"))
import deskd  # noqa: E402


class Server:
    def __init__(self, wait=2.0):
        self.srv, self.desk = deskd.serve("127.0.0.1", 0, deskd.Desk(state_file=None), approve_wait=wait, token="t0k")
        self.url = f"http://127.0.0.1:{self.srv.server_address[1]}"
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def call(self, path, body=None, token="t0k"):
        data = None if body is None else json.dumps(body).encode()
        req = urllib.request.Request(self.url + path, data=data, headers={"Content-Type": "application/json", **({"X-Desk-Token": token} if token else {})})
        try:
            with urllib.request.urlopen(req, timeout=10) as r:
                return json.load(r)
        except urllib.error.HTTPError as e:
            return json.load(e)

    def hook(self, script, event):
        env = {**os.environ, "DESKD_URL": self.url, "DESKD_APPROVE_WAIT": "2", "DESKD_TOKEN": "t0k"}
        p = subprocess.run([sys.executable, str(ROOT / "hooks" / script)], input=json.dumps(event),
                           capture_output=True, text=True, env=env, timeout=15)
        return p.returncode, p.stdout.strip()

    def close(self):
        self.srv.shutdown(); self.srv.server_close()


PERM = {"hook_event_name": "PermissionRequest", "session_id": "s1", "cwd": "/x/countout",
        "tool_name": "Bash", "tool_input": {"command": "git push origin main"}}


class StatusTests(unittest.TestCase):
    def setUp(self): self.s = Server()
    def tearDown(self): self.s.close()

    def test_priority(self):
        h = lambda sid, name: self.s.call("/hook/status", {"session_id": sid, "hook_event_name": name})
        h("a", "UserPromptSubmit")
        self.assertEqual(self.s.call("/board/light")["pattern"], "glow")
        h("b", "Stop")
        self.assertEqual(self.s.call("/board/light")["state"], "done")
        h("a", "Notification")
        self.assertEqual(self.s.call("/board/light")["pattern"], "blink2")
        h("a", "SessionEnd")
        self.assertEqual(self.s.call("/board/light")["state"], "done")
        self.s.call("/board/clear", {})
        self.assertEqual(self.s.call("/board/light")["pattern"], "off")

    def test_status_hook_script(self):
        rc, out = self.s.hook("status.py", {"hook_event_name": "UserPromptSubmit", "session_id": "z"})
        self.assertEqual((rc, out), (0, ""))
        self.assertEqual(self.s.desk.counts["prompts"], 1)

    def test_status_hook_when_deskd_down(self):
        env = {**os.environ, "DESKD_URL": "http://127.0.0.1:9"}
        t = time.time()
        p = subprocess.run([sys.executable, str(ROOT / "hooks/status.py")], input="{}", text=True,
                           capture_output=True, env=env)
        self.assertEqual(p.returncode, 0)
        self.assertLess(time.time() - t, 3)

    def test_fleet_and_metric(self):
        self.s.call("/fleet", {"name": "gst-recon", "ok": True})
        self.s.call("/fleet", {"name": "inbox-agent", "ok": False, "note": "timeout"})
        light = self.s.call("/board/light")
        self.assertEqual((light["state"], light["history"]), ("fleet_fail", "gr"))
        self.s.call("/metric", {"label": "Invoices", "value": "1,204"})
        c = self.s.call("/board/console")
        self.assertEqual(c["fleet_fail"], "inbox-agent")
        self.assertEqual(c["metric"]["value"], "1,204")
        self.s.call("/board/clear", {})
        self.assertEqual(self.s.call("/board/light")["state"], "idle")


class GuardTests(unittest.TestCase):
    def setUp(self): self.s = Server()
    def tearDown(self): self.s.close()

    def _remote(self, path, token=None, body=None):
        class FakeReq:  # drive the handler's check directly with a non-local address
            pass
        H = self.s.srv.RequestHandlerClass
        h = H.__new__(H)
        h.client_address = ("192.168.1.77", 5000)
        h.headers = {"X-Desk-Token": token} if token else {}
        return h._allowed(path)

    def test_remote_needs_token_for_boards(self):
        self.assertFalse(self._remote("/board/decide"))
        self.assertFalse(self._remote("/board/decide", token="wrong"))
        self.assertTrue(self._remote("/board/decide", token="t0k"))

    def test_remote_needs_token_for_everything(self):
        for p in ("/hook/approve", "/hook/status", "/fleet", "/metric", "/status"):
            self.assertFalse(self._remote(p), p)
            self.assertFalse(self._remote(p, token="nope"), p)
            self.assertTrue(self._remote(p, token="t0k"), p)

    def test_no_token_configured_blocks_network(self):
        H = self.s.srv.RequestHandlerClass
        import deskd as d
        H2 = d.make_handler(self.s.desk, 1.0, "")
        h = H2.__new__(H2); h.client_address = ("10.0.0.2", 1); h.headers = {"X-Desk-Token": ""}
        self.assertFalse(h._allowed("/board/decide"))

    def test_this_mac_needs_the_token_too(self):
        for path, body in (("/hook/approve", PERM), ("/board/decide", {"id": 1, "decision": "allow"}), ("/status", None)):
            self.assertEqual(self.s.call(path, body, token=None), {"error": "forbidden"}, path)

    def test_idle_prompt_is_not_needs_you(self):
        self.s.call("/hook/status", {"session_id": "a", "hook_event_name": "Stop"})
        self.s.call("/hook/status", {"session_id": "a", "hook_event_name": "Notification", "notification_type": "idle_prompt"})
        self.assertEqual(self.s.call("/board/light")["state"], "done")

    def test_clear_resets_stuck_needs_input(self):
        self.s.call("/hook/status", {"session_id": "a", "hook_event_name": "Notification", "notification_type": "permission_prompt"})
        self.s.call("/board/clear", {})
        self.assertEqual(self.s.call("/board/light")["state"], "idle")


class ApprovalTests(unittest.TestCase):
    def setUp(self): self.s = Server(wait=2.0)
    def tearDown(self): self.s.close()

    def test_no_board_falls_through_at_once(self):
        t = time.time()
        rc, out = self.s.hook("approve.py", PERM)
        self.assertEqual((rc, out), (0, ""))
        self.assertLess(time.time() - t, 1.5)
        self.assertEqual(self.s.desk.counts["fallback"], 1)

    def test_nobody_present_falls_through(self):
        self.s.call("/board/console?present=0")
        self.assertEqual(self.s.hook("approve.py", PERM), (0, ""))

    def _press(self, decision):
        def run():
            for _ in range(50):
                c = self.s.call("/board/console?present=1")
                if c["mode"] == "approve":
                    self.assertEqual(c["approval"]["summary"], "git push origin main")
                    self.assertEqual(c["approval"]["project"], "countout")
                    self.s.call("/board/decide", {"id": c["approval"]["id"], "decision": decision})
                    return
                time.sleep(0.05)
        self.s.call("/board/console?present=1")
        t = threading.Thread(target=run); t.start()
        return t

    def test_allow(self):
        t = self._press("allow")
        rc, out = self.s.hook("approve.py", PERM); t.join()
        self.assertEqual(json.loads(out)["hookSpecificOutput"]["decision"]["behavior"], "allow")
        self.assertEqual(self.s.desk.counts["approved"], 1)

    def test_deny(self):
        t = self._press("deny")
        rc, out = self.s.hook("approve.py", PERM); t.join()
        d = json.loads(out)["hookSpecificOutput"]["decision"]
        self.assertEqual(d["behavior"], "deny")
        self.assertIn("message", d)

    def test_timeout_falls_through_never_allows(self):
        self.s.call("/board/console?present=1")
        t = time.time()
        self.assertEqual(self.s.hook("approve.py", PERM), (0, ""))
        self.assertGreaterEqual(time.time() - t, 1.9)
        self.assertEqual(self.s.call("/board/console")["mode"], "idle")

    def test_long_command_goes_to_terminal(self):
        self.s.call("/board/console?present=1")
        long = dict(PERM, tool_input={"command": "x" * 120})
        t = time.time()
        self.assertEqual(self.s.hook("approve.py", long), (0, ""))
        self.assertLess(time.time() - t, 1.5)

    def test_only_fully_shown_requests_reach_the_board(self):
        ok = lambda tool, **ti: deskd.summarize_tool(tool, ti)
        self.assertEqual(ok("Bash", command="git push", description="Push"), "git push")
        self.assertEqual(ok("Read", file_path="/a", limit=5), "/a")
        self.assertIsNone(ok("Edit", file_path="/a", old_string="x", new_string="y"))
        self.assertIsNone(ok("Write", file_path="/a", content="x"))
        self.assertIsNone(ok("WebFetch", url="https://a.b", prompt="x"))
        self.assertIsNone(ok("mcp__mail__send", to="a", body="b"))
        self.assertIsNone(ok("Bash", command="ls", dangerouslyDisableSandbox=True))
        self.assertIsNone(ok("Bash", command="echo ok # safe\nrm -rf x"))
        self.assertIsNone(ok("Bash", command="echo \u202e hidden"))

    def test_edit_goes_to_terminal(self):
        self.s.call("/board/console?present=1")
        ev = dict(PERM, tool_name="Edit", tool_input={"file_path": "/a", "old_string": "x", "new_string": "y"})
        self.assertEqual(self.s.hook("approve.py", ev), (0, ""))
        self.assertEqual(self.s.desk.counts["fallback"], 1)

    def test_stale_decision_rejected(self):
        self.assertFalse(self.s.call("/board/decide", {"id": 99, "decision": "allow"})["ok"])
        self.assertFalse(self.s.desk.decide(1, "yes"))

    def test_deskd_down_falls_through(self):
        env = {**os.environ, "DESKD_URL": "http://127.0.0.1:9"}
        p = subprocess.run([sys.executable, str(ROOT / "hooks/approve.py")], input=json.dumps(PERM),
                           text=True, capture_output=True, env=env)
        self.assertEqual((p.returncode, p.stdout), (0, ""))


if __name__ == "__main__":
    unittest.main()
