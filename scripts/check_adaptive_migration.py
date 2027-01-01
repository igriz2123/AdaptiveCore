"""Run finite TLC checks and retain raw evidence and negative controls."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import time


ROOT = Path(__file__).resolve().parents[1]
FAULTS = {
    "early-publish": "PublicationProof",
    "skip-replay": "CandidateValues",
    "early-reclaim": "LeaseSafety",
    "late-cancel": "CancellationSafe",
}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def run(java, jar, output, cases, heap, timeout):
    output.mkdir(parents=True, exist_ok=False)
    evidence = []
    module = ROOT / "formal" / "AdaptiveMigration.tla"
    for case in cases:
        folder = output / case
        folder.mkdir()
        shutil.copyfile(module, folder / module.name)
        config = ROOT / "formal" / "configs" / ("small.cfg" if case in FAULTS else f"{case}.cfg")
        contents = config.read_text(encoding="utf-8")
        if case in FAULTS:
            # Keep the property under test first so the named witness remains stable.
            contents = contents.replace('Fault = "none"', f'Fault = "{case}"')
            contents = re.sub(r"SPECIFICATION FairSpec", "SPECIFICATION Spec", contents)
            contents = re.sub(r"INVARIANTS .+", f"INVARIANT {FAULTS[case]}", contents)
            contents = re.sub(r"PROPERTIES .+\n", "", contents)
        (folder / "model.cfg").write_text(contents, encoding="utf-8")
        command = [java, f"-Xmx{heap}m", "-XX:+UseParallelGC", "-XX:+PrintGCDetails",
                   "-cp", str(jar), "tlc2.TLC", "-workers", "1", "-fp", "0", "-lncheck", "final",
                   "-metadir", "states", "-config", "model.cfg", module.name]
        start = time.monotonic()
        with (folder / "tlc.log").open("w", encoding="utf-8") as log:
            try:
                result = subprocess.run(command, cwd=folder, stdout=log, stderr=subprocess.STDOUT, timeout=timeout)
                status = result.returncode
            except subprocess.TimeoutExpired:
                status = 124
        body = (folder / "tlc.log").read_text(encoding="utf-8", errors="replace")
        counts = re.findall(r"([\d,]+) states generated, ([\d,]+) distinct states found, ([\d,]+) states left", body)
        counterexample = re.search(r"Invariant (\w+) is violated", body)
        depth = re.search(r"depth of the complete state graph search is (\d+)", body)
        heap_used = re.findall(r"([\d,]+)M->[\d,]+M\([\d,]+M\)", body)
        record = {"case": case, "exit_code": status, "wall_seconds": time.monotonic() - start,
                  "command": command, "java_heap_limit_mib": heap, "timeout_seconds": timeout,
                  "largest_gc_observed_occupancy_mib": max((int(v.replace(",", "")) for v in heap_used), default=None),
                  "counts": [int(n.replace(",", "")) for n in counts[-1]] if counts else None,
                  "complete_depth": int(depth[1]) if depth else None,
                  "counterexample_depth": max((int(v) for v in re.findall(r"State (\d+):", body)), default=None),
                  "violated_invariant": counterexample[1] if counterexample else None}
        record["passed_expectation"] = (status != 0 and record["violated_invariant"] == FAULTS[case]
                                        if case in FAULTS else status == 0 and "No error has been found" in body)
        evidence.append(record)
        print(json.dumps(record), flush=True)
    receipt = {"jar_sha256": digest(jar), "module_sha256": digest(module), "runs": evidence}
    (output / "results.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    with (output / "SHA256SUMS.txt").open("x", encoding="utf-8") as index:
        for path in sorted(output.rglob("*")):
            if path.is_file() and path.name != "SHA256SUMS.txt":
                index.write(f"{digest(path)}  {path.relative_to(output).as_posix()}\n")
    return all(r["passed_expectation"] for r in evidence)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--java", default="java")
    p.add_argument("--jar", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--heap-mib", type=int, default=384, choices=(128, 256, 384, 512, 768))
    p.add_argument("--timeout", type=int, default=120, choices=range(5, 601), metavar="SECONDS")
    cases = ["small", "restart", "two_clients", "two_clients_reduced", "no_cancellation", *FAULTS]
    p.add_argument("--case", choices=cases, action="append")
    args = p.parse_args()
    raise SystemExit(0 if run(args.java, args.jar.resolve(), args.output.resolve(), args.case or cases,
                              args.heap_mib, args.timeout) else 1)
