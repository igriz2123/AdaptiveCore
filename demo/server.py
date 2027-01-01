"""Serve bounded AdaptiveCore demonstrations on loopback."""
import argparse
from collections import deque
import ctypes
import csv
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import secrets
import subprocess
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
ASSETS = Path(__file__).resolve().parent
HISTORY = {
    "Primary (720 jobs)": ("build/primary_sweep_fe6e238/analysis_20261026/g2_paired_statistics.csv",
        "fe6e2386e1338d3f932d4ed6c88878e156a5baf1", "G2 direction also changes construction strategy. G5 trajectory coverage was partial."),
    "Five baselines (240 jobs)": ("build/matched_followup_eval/analysis/primary_paired.csv",
        "06d6db700ada47111b5f8aacafc542454ffadb4d", "Matched scheduled and checked tiers use different timing protocols."),
    "G5 pressure (320 jobs)": ("build/g5_eval/analysis/exploratory_paired.csv",
        "build/g5_eval/prelaunch.json", "Finite-load rate contrasts do not establish intrinsic replay capacity."),
    "Natural forward cancellation": ("build/matched_followup_eval/analysis/cancellation_secondary_paired.csv",
        "06d6db700ada47111b5f8aacafc542454ffadb4d", "Cancellation safety and foreground benefit are separate findings."),
    "Natural reverse cancellation (80 jobs)": ("build/optional_studies_20261209/reverse_analysis_final/paired_effects.csv",
        "build/optional_studies_20261209/reverse_final/launch.json", "One selected starting size and offered rate."),
    "Official Dynamic PGM (672 jobs)": ("build/optional_studies_20261209/official_analysis/paired_effects.csv",
        "build/optional_studies_20261209/official_final/launch.json", "Compared at the implemented settings."),
    "Real-world keys (1,232 jobs)": ("build/real_scalability_20261209/real_analysis/paired_effects.csv",
        "build/real_scalability_20261209/real_final/launch.json", "Real keys with synthetic requests."),
    "Dataset and client scaling (530 jobs)": ("build/real_scalability_20261209/scale_analysis/paired_effects.csv",
        "build/real_scalability_20261209/scale_final/launch.json", "Measured at discrete sizes and offered schedules."),
    "Binary cost-aware (480 jobs)": ("build/intelligent_adaptation_20261210/binary_analysis/paired.csv",
        "build/intelligent_adaptation_20261210/binary_final/launch.json", "The cost controller selected no migrations."),
    "Three-backend (720 jobs)": ("build/intelligent_adaptation_20261210/three_analysis/paired.csv",
        "build/intelligent_adaptation_20261210/three_final/launch.json", "Both cost controllers held B+Tree."),
    "Workload drift (1,078 jobs)": ("build/drift_demo_20261210/final_analysis/paired.csv",
        "build/drift_demo_20261210/final/launch.json", "Natural migration occurred under sustained reads. Benefit over holding was unresolved."),
}

PRESETS = {
    "operations": ["bplus", "pgm", 768, 1, 25, 10, "manual", "manual"],
    "forward": ["bplus", "pgm", 768, 1, 20, 5, "migrate", "manual"],
    "reverse": ["pgm", "bplus", 768, 1, 25, 5, "migrate", "manual"],
    "cancel": ["bplus", "pgm", 1024, 1, 10, 5, "cancel", "manual"],
    "official": ["bplus", "official", 1024, 1, 20, 5, "migrate", "manual"],
    "cost": ["bplus", "pgm", 768, 1, 40, 15, "manual", "cost"],
    "drift": ["bplus", "pgm", 768, 1, 40, 15, "manual", "drift"],
    "concurrent": ["bplus", "pgm", 1024, 4, 25, 10, "migrate", "manual"],
}
FIELDS = ("initial", "target", "size", "clients", "writes", "ranges", "mode", "controller")
MEMORY_LIMIT = 384 * 2**20


def working_set_guard(process):
    """Query OS peak working set on Windows, with explicit unavailability elsewhere."""
    if os.name != "nt":
        return lambda: None

    class Counters(ctypes.Structure):
        _fields_ = [("size", ctypes.c_ulong), ("faults", ctypes.c_ulong)] + [
            (field, ctypes.c_size_t) for field in ("peak", "current", "peak_paged", "paged",
                                                  "peak_nonpaged", "nonpaged", "pagefile", "peak_pagefile")]

    query = ctypes.WinDLL("psapi").GetProcessMemoryInfo
    query.argtypes = [ctypes.c_void_p, ctypes.POINTER(Counters), ctypes.c_ulong]
    query.restype = ctypes.c_int

    def check():
        values = Counters()
        values.size = ctypes.sizeof(values)
        return values.peak if query(int(process._handle), ctypes.byref(values), values.size) else None
    return check


def configuration(data, official):
    if not isinstance(data, dict) or not set(FIELDS) <= set(data) <= set(FIELDS) | {"compression", "latency_target_us"}:
        raise ValueError("Expected all demo controls")
    data = {"compression": False, "latency_target_us": 0, **data}
    if type(data["compression"]) is not bool or type(data["latency_target_us"]) is not int or not 0 <= data["latency_target_us"] <= 100000:
        raise ValueError("Use boolean compression and a latency target from 0 to 100000 microseconds")
    families = {"bplus", "pgm", "official"} if official else {"bplus", "pgm"}
    for k in ("initial", "target"):
        if not isinstance(data[k], str) or data[k] not in families:
            raise ValueError("Backend unavailable")
    for k, lo, hi in (("size", 256, 4096), ("clients", 1, 4), ("writes", 0, 100), ("ranges", 0, 100)):
        if type(data[k]) is not int or not lo <= data[k] <= hi:
            raise ValueError(f"{k} must be an integer from {lo} to {hi}")
    if data["clients"] not in (1, 4) or data["size"] % data["clients"] or data["writes"] + data["ranges"] > 100:
        raise ValueError("Use 1 or 4 clients, even key ownership and percentages totaling at most 100")
    if data["controller"] not in ("manual", "legacy", "cost", "cost-three", "drift", "admission") or data["mode"] not in ("manual", "migrate", "cancel"):
        raise ValueError("Unsupported controller or demonstration mode")
    if data["mode"] != "manual" and (data["initial"] == data["target"] or data["controller"] != "manual"):
        raise ValueError("Scheduled manual demonstrations need distinct backends and manual control")
    if data["controller"] != "manual" and (data["clients"] != 1 or
        (data["initial"] == "official" and data["controller"] in ("legacy", "cost"))):
        raise ValueError("Controller traces use one client and require a supported initial backend")
    return data


def table(path, maximum=3000):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream)
        return ([name for name in reader.fieldnames or []], list(row for _, row in zip(range(maximum), reader)))


def history(index):
    title, (name, provenance, caveat) = list(HISTORY.items())[index]
    result = {"title": title, "caveat": caveat, "source": None, "columns": [], "rows": [], "available": False}
    if len(provenance) == 40 and set(provenance) <= set("0123456789abcdef"):
        result["source"] = provenance
    elif (ROOT / provenance).is_file():
        data = json.loads((ROOT / provenance).read_text(encoding="utf-8"))
        if isinstance(data, dict):
            result["source"] = next((data[k] for k in ("source_commit", "source_head", "commit", "git_head", "head")
                                     if isinstance(data.get(k), str)), None)
    if (ROOT / name).is_file():
        result["columns"], result["rows"] = table(ROOT / name)
        result["available"] = True
    return result


def post_run(path, append):
    for filename, kind in (("performance_run.csv", "run"), ("performance_latency.csv", "latency"),
                           ("performance_migrations.csv", "migration"), ("decision_costs.csv", "decision"),
                           ("drift_windows.csv", "drift"), ("research_workload.csv", "workload"),
                           ("migration_scheduler.csv", "scheduler-post"), ("migration_admission.csv", "admission"),
                           ("event_migration_memory.csv", "event-memory")):
        file = path / filename
        if file.is_file():
            _, records = table(file, 4096)
            if kind == "decision":
                records = [r for r in records if r.get("Action") == "1" and r.get("Selected") == "true"] + records[-4:]
            if kind == "scheduler-post":
                records = records[-8:]
            if kind == "admission":
                records = records[-12:]
            for record in records:
                append({"type": kind, "post_run": True, "data": record})


class Demo:
    def __init__(self, executable, pilot, deadline=14):
        self.executable = executable
        self.pilot = pilot
        self.official = json.loads(subprocess.check_output([str(executable), "--availability"], timeout=5))["official"]
        self.deadline = deadline
        self.lock = threading.Lock()
        self.events = deque(maxlen=2048)
        self.proc = None
        self.commands = None
        self.last_config = None
        self.command_count = 0
        self.running = False
        self.stop_requested = False

    def add(self, event):
        with self.lock:
            self.events.append(event)

    def status(self):
        with self.lock:
            return {"running": self.running, "config": self.last_config, "events": list(self.events)}

    def start(self, data):
        config = configuration(data, self.official)
        with self.lock:
            if self.running:
                raise ValueError("A demonstration is already running")
            self.running, self.stop_requested = True, False
            self.last_config = config
            self.command_count = 0
            self.events.clear()
        threading.Thread(target=self.work, args=(config,), daemon=True).start()

    def action(self, verb):
        with self.lock:
            if verb not in ("migrate", "reverse", "cancel", "stop") or not self.running:
                raise ValueError("Action unavailable")
            if verb == "stop":
                self.stop_requested = True
                if not self.commands and self.proc and self.proc.poll() is None:
                    self.proc.terminate()
            if not self.commands:
                if verb != "stop":
                    raise ValueError("Live actions require a ready manual demonstration")
                return
            if self.command_count >= 32 and verb != "stop":
                raise ValueError("Demo command limit reached")
            with self.commands.open("a", encoding="ascii") as stream:
                stream.write(verb + "\n")
            self.command_count += 1

    def work(self, config):
        process = None
        timed_out = False
        try:
            with tempfile.TemporaryDirectory(prefix="adaptivecore-demo-") as name:
                root = Path(name)
                manual = config["controller"] == "manual"
                output = root / "run"
                if manual:
                    commands = root / "commands.txt"
                    commands.touch()
                    with self.lock:
                        self.commands = commands
                    command = [str(self.executable), *[str(config[k]) for k in FIELDS[:-1]], str(commands),
                               str(int(config["compression"])), str(config["latency_target_us"])]
                else:
                    writes, ranges = config["writes"] * 100, config["ranges"] * 100
                    ops = 2048
                    profiles = f"512:{10000-writes-ranges}:{ranges}:{writes};1536:10000:0:0"
                    command = [str(self.pilot), "--output", str(output), "--initial", config["initial"],
                               "--operations", str(ops), "--initial-size", str(config["size"]), "--rate", "8000",
                               "--phases", profiles, "--profile", "full", "--compact-operations", "true",
                               "--backend-comparison", "true", "--checked-replies", "true", "--deadline-ms", "5000",
                               "--control", config["controller"]]
                    if config["controller"] != "legacy":
                        command += ["--cost-table", str(ROOT / "configs/three_cost_calibration.txt")]
                    if config["controller"] == "admission":
                        command += ["--admission-table", str(ROOT / "configs/admission_calibration.txt"),
                                    "--memory-observations", "true", "--event-memory", "true"]
                    if config["compression"]:
                        command += ["--compress-replay", "true"]
                    if config["latency_target_us"]:
                        command += ["--adaptive-schedule", "true", "--latency-target-us", str(config["latency_target_us"])]
                with subprocess.Popen(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                      text=True, encoding="utf-8", errors="replace",
                                      creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)) as process:
                    with self.lock:
                        self.proc = process
                        if self.stop_requested:
                            process.terminate()
                    def collect():
                        for line in process.stdout:
                            try:
                                event = json.loads(line)
                                if isinstance(event, dict):
                                    self.add(event)
                            except ValueError:
                                self.add({"type": "message", "text": line.rstrip()[:300]})
                    reader = threading.Thread(target=collect, daemon=True)
                    reader.start()
                    deadline = time.monotonic() + self.deadline
                    sample = working_set_guard(process)
                    while process.poll() is None:
                        peak = sample()
                        timed_out = time.monotonic() >= deadline
                        over_memory = peak is not None and peak > MEMORY_LIMIT
                        if timed_out or over_memory:
                            process.kill()
                            process.wait()
                            if over_memory:
                                self.add({"type": "error", "text": "Child exceeded the 384 MiB working-set cap"})
                            break
                        time.sleep(.04)
                    reader.join(timeout=2)
                    if not manual and process.returncode == 0:
                        post_run(output, self.add)
                with self.lock:
                    self.commands = None
                    stopped = self.stop_requested
                self.add({"type": "exit", "code": process.returncode, "timeout": timed_out, "stopped": stopped})
        except (OSError, ValueError, RuntimeError) as error:
            self.add({"type": "error", "text": str(error)})
        finally:
            with self.lock:
                self.proc = self.commands = None
                self.running = False


def handler(demo, token):
    class Handler(BaseHTTPRequestHandler):
        def packet(self, value, status=200, kind="application/json; charset=utf-8"):
            content = json.dumps(value).encode() if isinstance(value, (list, dict)) else value
            self.send_response(status)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(content)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Content-Security-Policy", "default-src 'self'; frame-ancestors 'none'")
            self.end_headers()
            self.wfile.write(content)

        def legal_host(self):
            return self.headers.get("Host") in {f"127.0.0.1:{self.server.server_port}", f"localhost:{self.server.server_port}"}

        def do_GET(self):
            if not self.legal_host():
                self.packet({"error": "Invalid Host"}, 403)
                return
            assets = {"/": ("index.html", "text/html"), "/ui.js": ("ui.js", "application/javascript"),
                      "/ui.css": ("ui.css", "text/css")}
            if self.path in assets:
                name, kind = assets[self.path]
                self.packet((ASSETS / name).read_bytes(), kind=kind + "; charset=utf-8")
            elif self.path == "/api/config":
                self.packet({"token": token, "official": demo.official,
                             "presets": {k: dict(zip(FIELDS, v)) for k, v in PRESETS.items()}, "studies": list(HISTORY)})
            elif self.path == "/api/status":
                self.packet(demo.status())
            elif self.path.startswith("/api/history/"):
                index = self.path.removeprefix("/api/history/")
                if index.isdecimal() and len(index) <= 2 and int(index) < len(HISTORY):
                    self.packet(history(int(index)))
                else:
                    self.packet({"error": "Unknown study"}, 404)
            else:
                self.packet({"error": "Unknown route"}, 404)

        def do_POST(self):
            if not self.legal_host() or self.headers.get("X-AdaptiveCore-Token") != token:
                self.packet({"error": "Invalid request origin or token"}, 403)
                return
            try:
                length = int(self.headers.get("Content-Length", "0"))
                if not 0 < length <= 2048 or self.headers.get_content_type() != "application/json":
                    raise ValueError("Expected a bounded JSON request")
                data = json.loads(self.rfile.read(length))
                if self.path == "/api/start":
                    demo.start(data)
                elif self.path == "/api/action" and isinstance(data, dict):
                    demo.action(data.get("action"))
                else:
                    raise ValueError("Unknown action")
                self.packet({"accepted": True})
            except (ValueError, OSError, TypeError) as error:
                self.packet({"error": str(error)}, 400)

        def log_message(self, *args):
            pass
    return Handler


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    suffix = ".exe" if os.name == "nt" else ""
    demo = Demo((args.build / f"AdaptiveCoreDemo{suffix}").resolve(),
                (args.build / f"AdaptiveCoreResearchPilot{suffix}").resolve())
    with ThreadingHTTPServer(("127.0.0.1", args.port), handler(demo, secrets.token_urlsafe(24))) as server:
        print(f"AdaptiveCore dashboard at http://127.0.0.1:{server.server_port}", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            if demo.status()["running"]:
                demo.action("stop")
                until = time.monotonic() + demo.deadline + 2
                while demo.status()["running"] and time.monotonic() < until:
                    time.sleep(.05)


if __name__ == "__main__":
    main()
