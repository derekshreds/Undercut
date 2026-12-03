#!/usr/bin/env python3
"""Run Tracktion pluginval on packaged VST3s, serially, with reproducible settings.

Example:
    python3 Scripts/validate_pluginval.py /path/to/pluginval /path/to/VST3 build/quality-qa/pluginval
Tagged Mac binary: https://github.com/Tracktion/pluginval/releases/tag/v1.0.4
"""

import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import time
import uuid


def digest(path):
    h = hashlib.sha256()
    files = sorted(p for p in path.rglob("*") if p.is_file()) if path.is_dir() else [path]
    for entry in files:
        if path.is_dir():
            h.update(entry.relative_to(path).as_posix().encode() + b"\0")
        with entry.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                h.update(chunk)
    return h.hexdigest()


def run_one(command, log, deadline):
    with log.open("w", encoding="utf-8") as out:
        proc = subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT, start_new_session=os.name == "posix")
        try:
            return proc.wait(timeout=deadline)
        except subprocess.TimeoutExpired:
            if os.name == "posix":
                os.killpg(proc.pid, signal.SIGTERM)
                try:
                    proc.wait(timeout=4)
                except subprocess.TimeoutExpired:
                    os.killpg(proc.pid, signal.SIGKILL)
            else:
                subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], stdout=out, stderr=out)
            proc.wait()
            print(f"Runner deadline exceeded ({deadline}s).", file=out)
            return 124


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("validator", type=Path, help="pluginval binary or its macOS .app")
    parser.add_argument("plugins", type=Path, help="packaged VST3 directory")
    parser.add_argument("reports", type=Path, help="parent directory for timestamped validation logs")
    parser.add_argument("--strictness", type=int, choices=range(1, 11), default=8)
    parser.add_argument("--seed", type=lambda value: int(value, 0), default=20261117, help="recorded pluginval random seed")
    parser.add_argument("--module", action="append", default=[], help="validate a particular packaged module name; repeatable")
    parser.add_argument("--compare", type=Path, help="reuse prior passes only for identical bundle hashes and test settings")
    args = parser.parse_args()
    validator = args.validator.resolve()
    if validator.suffix.lower() == ".app":
        validator = validator / "Contents/MacOS/pluginval"
    modules = sorted(args.plugins.resolve().glob("*.vst3"))
    if args.module:
        wanted = {Path(name).stem if name.lower().endswith(".vst3") else name for name in args.module}
        missing = wanted - {module.stem for module in modules}
        if missing:
            parser.error("Unknown packaged modules: " + ", ".join(sorted(missing)))
        modules = [module for module in modules if module.stem in wanted]
    if not validator.is_file() or not modules:
        parser.error("Select a pluginval executable and a directory containing .vst3 packages.")
    version = subprocess.check_output([str(validator), "--version"], text=True, stderr=subprocess.STDOUT, timeout=15).strip()
    timestamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    run = args.reports.resolve() / f"{timestamp}-{uuid.uuid4().hex[:6]}"
    run.mkdir(parents=True)
    print(f"{version}\nReports: {run}", flush=True)
    summary = {"validator": version, "validator_sha256": digest(validator), "strictness": args.strictness,
               "sample_rates": [44100, 48000, 96000], "block_sizes": [64, 128, 256, 512, 1024], "seed": args.seed,
               "gui_tests": True, "modules": []}
    previous = {}
    if args.compare:
        old = json.loads(args.compare.read_text(encoding="utf-8"))
        settings = ("validator_sha256", "strictness", "sample_rates", "block_sizes", "seed", "gui_tests")
        if all(old.get(key) == summary[key] for key in settings):
            previous = {item["name"]: item.get("bundle_sha256") for item in old["modules"] if item["exit"] == 0}
        else:
            print("Settings or validator changed; validating all modules.", flush=True)
    summary["comparison"] = str(args.compare.resolve()) if args.compare else None
    for module in modules:
        folder = run / module.stem
        folder.mkdir()
        command = [str(validator), "--strictness-level", str(args.strictness), "--random-seed", str(summary["seed"]),
                   "--timeout-ms", "45000", "--sample-rates", ",".join(map(str,summary["sample_rates"])),
                   "--block-sizes", ",".join(map(str,summary["block_sizes"])), "--output-dir", str(folder),
                   "--output-filename", "validation.txt", "--validate", str(module)]
        start = time.monotonic()
        before = digest(module)
        reused = previous.get(module.name) == before
        if reused:
            print(f"Identical previously validated bundle: {module.name}", flush=True)
            code = 0
        else:
            print(f"Checking {module.name}", flush=True)
            code = run_one(command, folder / "console.txt", 300)
            if digest(module) != before:
                print(f"Bundle changed during validation: {module.name}", file=sys.stderr)
                code = 2
        record = {"name": module.name, "bundle_sha256": before, "exit": code,
                  "reused_previous_pass": reused, "seconds": round(time.monotonic()-start, 2)}
        summary["modules"].append(record)
        (run / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
        print(f"  {'PASS' if code == 0 else 'FAIL'} ({record['seconds']} s, exit {code})", flush=True)
    return int(any(m["exit"] != 0 for m in summary["modules"]))


if __name__ == "__main__":
    sys.exit(main())
