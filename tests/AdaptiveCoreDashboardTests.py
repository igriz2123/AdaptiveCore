import json
from pathlib import Path
import sys
import threading
import time
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from demo.server import configuration, Demo, handler, HISTORY, PRESETS, FIELDS, ThreadingHTTPServer

EXE, PILOT = (Path(arg).resolve() for arg in sys.argv[1:])
TOKEN = "integration-test-local-token"


class Dashboard(unittest.TestCase):
    def setUp(self):
        self.demo = Demo(EXE, PILOT)
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), handler(self.demo, TOKEN))
        self.thread = threading.Thread(target=self.server.serve_forever)
        self.thread.start()
        self.url = f"http://127.0.0.1:{self.server.server_port}"

    def tearDown(self):
        if self.demo.status()["running"]:
            self.demo.action("stop")
            self.await_state(lambda s: not s["running"])
        self.server.shutdown()
        self.thread.join()
        self.server.server_close()

    def request(self, path, body=None, token=TOKEN):
        data = json.dumps(body).encode() if body is not None else None
        request = urllib.request.Request(self.url + path, data=data, headers={
            "Content-Type": "application/json", "X-AdaptiveCore-Token": token})
        with urllib.request.urlopen(request, timeout=4) as stream:
            content = stream.read()
            return json.loads(content) if stream.headers.get_content_type() == "application/json" else content

    def await_state(self, check, timeout=16):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            s = self.request("/api/status")
            if check(s):
                return s
            time.sleep(.08)
        self.fail("Demonstration state did not reach expected condition")

    def start(self, name):
        return self.request("/api/start", dict(zip(FIELDS, PRESETS[name])))

    def test_assets_validation_and_history(self):
        page = self.request("/")
        self.assertIn(b"Migration lifecycle", page)
        self.assertIn(b"render", self.request("/ui.js"))
        config = self.request("/api/config")
        self.assertEqual(config["official"], self.demo.official)
        self.assertEqual(len(config["studies"]), len(HISTORY))
        for i in range(len(HISTORY)):
            entry = self.request(f"/api/history/{i}")
            self.assertIn("caveat", entry)
            if entry["available"]:
                self.assertTrue(entry["columns"] and entry["rows"])
        with self.assertRaises(urllib.error.HTTPError):
            self.request("/api/history/../../src")
        with self.assertRaises(urllib.error.HTTPError):
            self.request("/api/action", {"action": "shutdown /s"})
        with self.assertRaises(urllib.error.HTTPError):
            self.request("/api/start", {}, "wrong-token")
        values = dict(zip(FIELDS, PRESETS["operations"]))
        for field, value in (("size", 100000), ("writes", True), ("target", ["bad"]), ("mode", "shell")):
            with self.assertRaises(ValueError):
                configuration({**values, field: value}, self.demo.official)
        if not self.demo.official:
            with self.assertRaises(urllib.error.HTTPError):
                self.start("official")

    def test_cancel_and_repeat(self):
        self.start("cancel")
        with self.assertRaises(urllib.error.HTTPError):
            self.start("operations")
        state = self.await_state(lambda s: any(e["type"] == "terminal" for e in s["events"]))
        event = next(e for e in state["events"] if e["type"] == "terminal")
        self.assertEqual((event["stage"], event["active"], event["log_entries"]), ("Cancelled", "BPlusTree", 0))
        self.assertFalse(event["published"])
        self.request("/api/action", {"action": "stop"})
        state = self.await_state(lambda s: not s["running"])
        self.assertTrue(next(e["valid"] for e in state["events"] if e["type"] == "result"))
        self.assertIsNone(self.demo.commands)
        self.start("official" if self.demo.official else "reverse")
        state = self.await_state(lambda s: any(e["type"] == "terminal" for e in s["events"]))
        event = next(e for e in state["events"] if e["type"] == "terminal")
        self.assertEqual(event["stage"], "Completed")
        self.assertTrue(event["reclaimed"])

    def test_manual_actions_and_concurrent_clients(self):
        self.start("concurrent")
        self.await_state(lambda s: any(e["type"] == "terminal" for e in s["events"]))
        self.request("/api/action", {"action": "reverse"})
        self.request("/api/action", {"action": "migrate"})
        state = self.await_state(lambda s: sum(e["type"] == "terminal" for e in s["events"]) == 2)
        self.assertTrue(any(e.get("name") == "reverse" and e["accepted"] for e in state["events"]))
        self.request("/api/action", {"action": "stop"})
        state = self.await_state(lambda s: not s["running"])
        self.assertEqual(next(e for e in state["events"] if e["type"] == "result")["completed"], 2)

    def test_migration_extensions(self):
        preset = dict(zip(FIELDS, PRESETS["forward"]))
        self.request("/api/start", {**preset, "compression": True, "latency_target_us": 20})
        state = self.await_state(lambda s: any(e["type"] == "terminal" for e in s["events"]))
        terminal = next(e for e in state["events"] if e["type"] == "terminal")
        self.assertEqual(terminal["stage"], "Completed")
        self.assertEqual(terminal["lag"], 0)
        self.assertLessEqual(terminal["physical_replay"], terminal["replayed"])
        self.assertTrue(any(e["type"] == "scheduler" and e["target_ns"] == 20000 for e in state["events"]))
        self.request("/api/action", {"action": "stop"})

    def test_post_run_and_watchdog(self):
        self.start("drift")
        state = self.await_state(lambda s: not s["running"])
        self.assertTrue(any(e["type"] == "drift" and e["post_run"] and e["data"]["Confirmed"] == "true"
                            for e in state["events"]))
        self.assertTrue(any(e["type"] == "decision" for e in state["events"]))
        self.demo.deadline = .05
        self.start("operations")
        state = self.await_state(lambda s: not s["running"])
        self.assertTrue(next(e["timeout"] for e in state["events"] if e["type"] == "exit"))
        self.assertIsNone(self.demo.proc)

    def test_admission_measurements(self):
        preset = dict(zip(FIELDS, PRESETS["cost"]))
        self.request("/api/start", {**preset, "controller": "admission"})
        state = self.await_state(lambda s: not s["running"])
        self.assertEqual(next(e for e in state["events"] if e["type"] == "exit")["code"], 0)
        records = [e["data"] for e in state["events"] if e["type"] == "admission"]
        self.assertTrue(records)
        self.assertTrue(all(int(r["BudgetBytes"]) > 0 and r["Outcome"] for r in records))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
