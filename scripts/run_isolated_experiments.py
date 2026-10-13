"""One configuration/trace/result set per fresh process; Python standard library only."""
import argparse
import csv
import json
from pathlib import Path
import subprocess
import sys


class ChildRunError(RuntimeError):
    def __init__(self, code, command):
        self.code = code
        super().__init__(f"Child failed with exit status {code}: {command}")


def rotating_order(items, repetition):
    if not items or repetition < 0 or len(set(items)) != len(items):
        raise ValueError("Order requires distinct items and a nonnegative repetition")
    shift = repetition % len(items)
    return list(items[shift:]) + list(items[:shift])


def execute_child(command, output_directory, timeout_seconds=None):
    """Never use a shell. Preserve the failed child's diagnostics and exit status."""
    output_directory = Path(output_directory)
    if output_directory.exists():
        raise FileExistsError(output_directory)
    flags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    try:
        completed = subprocess.run(command, capture_output=True, text=True, shell=False, creationflags=flags, timeout=timeout_seconds)
    except subprocess.TimeoutExpired as error:
        output_directory.mkdir(exist_ok=True)
        (output_directory / "child_timeout.json").write_text(json.dumps({"timeout_seconds": timeout_seconds, "command": command}), encoding="utf-8")
        raise ChildRunError(124, command) from error
    # Child creates its own result directory; a failure can occur before it does.
    output_directory.mkdir(exist_ok=True)
    (output_directory / "child_stdout.txt").write_text(completed.stdout, encoding="utf-8")
    (output_directory / "child_stderr.txt").write_text(completed.stderr, encoding="utf-8")
    if completed.returncode:
        raise ChildRunError(completed.returncode, command)
    if not (output_directory / "run_summary.csv").is_file():
        raise ChildRunError(1, "Child returned success without results")
    with (output_directory / "run_summary.csv").open(newline="", encoding="utf-8") as stream:
        rows = list(csv.DictReader(stream))
    if len(rows) != 1 or rows[0]["FreshProcess"] != "true":
        raise ChildRunError(1, "Expected exactly one isolated run")


def run_batch(executable, output, configurations, tiers, repetitions, arguments, timeout_seconds=None):
    if repetitions < 1:
        raise ValueError("At least one repetition is required")
    items = tuple((config, tier) for config in configurations for tier in tiers)
    rotating_order(items, 0)  # Validate before creating any outputs.
    root = Path(output)
    root.mkdir(parents=True, exist_ok=False)
    manifest = {"schema_version": 1, "strategy": "cyclic rotation of configuration/tier pairs", "runs": []}
    for repetition in range(repetitions):
        for position, (config, tier) in enumerate(rotating_order(items, repetition)):
            run_id = f"rep-{repetition + 1:03d}-order-{position + 1:02d}-{config}-{tier}"
            directory = root / run_id
            command = [str(Path(executable).resolve()), *arguments, "--configuration", config,
                       "--tier", tier, "--repetition", str(repetition + 1), "--execution-order", str(position + 1),
                       "--run-id", run_id, "--output", str(directory.resolve())]
            entry = {"run_id": run_id, "repetition": repetition + 1, "execution_order": position + 1,
                     "configuration": config, "tier": tier, "command": command, "exit_status": None}
            manifest["runs"].append(entry)
            manifest_path = root / "execution_manifest.json"
            manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
            try:
                execute_child(command, directory, timeout_seconds)
                entry["exit_status"] = 0
            except ChildRunError as error:
                entry["exit_status"] = error.code
                raise
            finally:
                manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
            print(run_id, "PASS", flush=True)
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--configurations", default="bplus,pgm,historical,online")
    parser.add_argument("--tiers", default="instrumented")
    parser.add_argument("--repetitions", type=int, default=1)
    parser.add_argument("--child-timeout-seconds", type=float)
    args, child_arguments = parser.parse_known_args()
    try:
        run_batch(args.executable, args.output, tuple(args.configurations.split(",")), tuple(args.tiers.split(",")),
                  args.repetitions, child_arguments, args.child_timeout_seconds)
    except ChildRunError as error:
        print(error, file=sys.stderr)
        return error.code if 0 < error.code < 256 else 1
    except (ValueError, OSError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
