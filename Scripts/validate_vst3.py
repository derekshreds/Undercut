"""Run Steinberg's validator against the plug-ins in a staged Undercut release."""

import argparse
import hashlib
import json
import platform
from validate_pluginval import digest
from pathlib import Path
import re
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("validator", type=Path)
    parser.add_argument("bundles", type=Path)
    parser.add_argument("reports", type=Path)
    parser.add_argument("--extensive", action="store_true")
    args = parser.parse_args()
    modules = sorted(args.bundles.glob("*.vst3"))
    if not modules:
        parser.error("No VST3 modules in the supplied directory")
    args.reports.mkdir(parents=True, exist_ok=True)
    if any(args.reports.iterdir()):
        parser.error("Choose a new or empty report directory; previous measurements are retained")
    records = []
    lines = []
    success = True
    for module in modules:
        command = [str(args.validator.resolve())]
        if args.extensive:
            command.append("-e")
        command.append(str(module.resolve()))
        with (args.reports / f"{module.stem}.log").open("w", encoding="utf-8") as log:
            try:
                result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, timeout=600)
                code = result.returncode
            except subprocess.TimeoutExpired:
                code = "timeout"
        report = (args.reports / f"{module.stem}.log").read_text(encoding="utf-8", errors="replace")
        counts = re.search(r"(\d+) tests passed, (\d+) tests failed", report, re.IGNORECASE)
        if counts:
            passed, failed = map(int, counts.groups())
        else:
            passed = failed = None
        ok = code == 0 and passed is not None and passed > 0 and failed == 0
        line = f"{'PASS' if ok else 'FAIL'}  {module.stem}  passed={passed} failed={failed} exit={code}"
        lines.append(line)
        print(line, flush=True)
        records.append(dict(name=module.name, bundle_sha256=digest(module), passed=passed, failed=failed, exit=code))
        success &= ok
    (args.reports / "summary.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    metadata = dict(validator_sha256=hashlib.sha256(args.validator.read_bytes()).hexdigest(),
                    platform=platform.platform(), machine=platform.machine(), extensive=args.extensive, modules=records)
    (args.reports / "summary.json").write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
    return 0 if success else 1


if __name__ == "__main__":
    sys.exit(main())
