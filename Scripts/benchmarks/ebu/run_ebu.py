#!/usr/bin/env python3
"""Check a separately supplied EBU Loudness Test Set v05. No audio is copied or played."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys


METRICS = [
    "true_peak", "max_M", "max_S", "min_M_from_1s", "min_S_from_3s", "final_M",
    "final_S", "final_I", "min_M", "min_S", "min_I", "max_I", "max_M_from_1s", "max_S_from_3s",
    "live_LRA", "file_LRA", "file_P10", "file_P95",
]


def read_manifest(folder):
    files = {}
    for path in sorted(folder.glob("seq-3341-*.wav")):
        match = re.match(r"seq-3341-(?:2011-)?(\d+)(?:-(\d+)-)?", path.name)
        if not match:
            continue
        case = int(match[1])
        part = int(match[2]) if case in (10, 13) else 0
        if case == 6:
            channel_variant = re.search(r"-(5|6)channels-", path.name)
            if channel_variant is None:
                raise ValueError(f"Unidentified multichannel fixture: {path.name}")
            part = int(channel_variant[1])
        if (case, part) in files:
            raise ValueError(f"Duplicate test case {case}, part {part}")
        files[case, part] = path

    expected = {(case, part) for case in range(1, 24) if case != 6
                for part in (range(1, 21) if case in (10, 13) else [0])}
    expected.update({(6, 5), (6, 6)})
    # Use 101..106 internally to distinguish 3342 from the 3341 case numbers.
    # 3342:5 and :6 share their original programme inputs with 3341:7 and :8.
    for case in range(1, 5):
        matches = list(folder.glob(f"seq-3342-{case}-*.wav"))
        if len(matches) == 1:
            files[100 + case, 0] = matches[0]
    for case_3341, case_3342 in [(7, 5), (8, 6)]:
        if (case_3341, 0) in files:
            files[100 + case_3342, 0] = files[case_3341, 0]
    expected.update((100 + n, 0) for n in range(1, 7))
    if set(files) != expected:
        raise ValueError(f"Incomplete v05 set. Missing {sorted(expected - set(files))}; "
                         f"unexpected {sorted(set(files) - expected)}")
    return sorted(files.items())


def evaluate(row):
    cells = row.split("\t")
    case, file = int(cells[0]), cells[1]
    fields = dict(zip(METRICS, map(float, cells[6:6 + len(METRICS)])))
    checks = []

    def check(name, actual, target, lower=-.1, upper=.1):
        checks.append({"metric": name, "measured": round(actual, 6), "target": target,
                       "lower": target + lower, "upper": target + upper,
                       "passed": target + lower <= actual <= target + upper})

    if case in (1, 2):
        for metric in ("min_M", "max_M", "min_S", "max_S", "min_I", "max_I"):
            check(metric, fields[metric], -23 if case == 1 else -33)
    elif case in (3, 4, 5, 6, 7, 8):
        check("final_I", fields["final_I"], -23)
    elif case == 9:
        for metric in ("min_S_from_3s", "max_S_from_3s"):
            check(metric, fields[metric], -23)
    elif case == 12:
        for metric in ("min_M_from_1s", "max_M_from_1s"):
            check(metric, fields[metric], -23)
    elif case in (10, 13):
        metric = "max_S" if case == 10 else "max_M"
        check(metric, fields[metric], -23)
    elif case in (11, 14):
        segments = cells[6 + len(METRICS):]
        if len(segments) != 20:
            raise ValueError(f"Expected 20 successive program levels in {file}")
        for index, value in enumerate(segments, 1):
            check(f"max {'S' if case == 11 else 'M'} / period {index}", float(value), -39 + index)
    elif case > 100:
        targets = [10, 5, 20, 15, 5, 15]
        check("file_LRA (LU; 1.5 s tail)", fields["file_LRA"], targets[case - 101], -1, 1)
    else:
        target = -6 if case <= 18 else 3 if case == 19 else 0
        check("maximum output true peak (dBTP, both channels)", fields["true_peak"], target, -.4, .2)
    outcome = {"standard": "3342" if case > 100 else "3341", "case": case - 100 if case > 100 else case,
               "file": file, "channels": cells[2].split(","), "speaker_layout_source": cells[3],
               "frames": int(cells[4]), "sample_rate": float(cells[5]),
               "checks": checks, "passed": all(test["passed"] for test in checks)}
    if case > 100:
        outcome["range_measurements"] = {metric: round(fields[metric], 6)
                                         for metric in ("live_LRA", "file_LRA", "file_P10", "file_P95")}
    return outcome


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixtures", type=Path)
    parser.add_argument("meter", type=Path)
    parser.add_argument("reports", type=Path)
    args = parser.parse_args()
    try:
        files = read_manifest(args.fixtures.resolve())
    except ValueError as error:
        parser.error(str(error))
    command = [str(args.meter.resolve())]
    for (case, part), path in files:
        layout = "L,R,C,Ls,Rs" if case == 6 and part == 5 else "auto"
        command.extend([str(case), str(path), layout])
    data = subprocess.check_output(command, text=True)
    report = args.reports.resolve()
    report.mkdir(exist_ok=True, parents=True)
    header = ["case", "file", "channels", "speaker_layout_source", "frames", "sample_rate", *METRICS, "period_maxima_11_or_14"]
    (report / "measurements.tsv").write_text("\t".join(header) + "\n" + data, encoding="utf-8")
    results = [evaluate(line) for line in data.splitlines()]
    passed = sum(test["passed"] for test in results)
    summary = {
        "audio_set": "EBU Loudness Test Set v05, 30 March 2016; original audio for technical testing, not redistributed",
        "targets": ["EBU Tech 3341, November 2023, Table 1, https://tech.ebu.ch/docs/tech/tech3341.pdf",
                    "EBU Tech 3342, November 2023, Table 1, https://tech.ebu.ch/docs/tech/tech3342.pdf"],
        "scope": "Numerical comparisons of program loudness (including both surround case 6 files), stereo true peak and loudness range. No product certification or display/color-scale qualification.",
        "method": "Undercut LoudnessMeter consumed the original PCM planes in 240-frame blocks. Readings and held maxima "
                  "were sampled after each block. Beacon used latency-aligned dry bypass; actual post-output "
                  "oversampled levels were tracked over both channels and the delay plus 256 additional zero frames. "
                  "For 3342, file LRA uses 3 s windows sampled at 10 Hz, -70 LUFS and relative -20 LU gates, "
                  "10th/95th percentiles, and 1.5 s of trailing digital silence for LRA only.",
        "excluded": [{"files": "Listening/alignment-only signals", "reason": "Outside these Table 1 numerical cases."}],
        "passed_file_checks": passed, "total_file_checks": len(results),
        "distinct_input_files": len({entry[1] for entry in files}), "outcomes": results,
    }
    (report / "results.json").write_text(json.dumps(summary, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    for standard, case in [(3341, i) for i in range(1, 24)] + [(3342, i) for i in range(1, 7)]:
        group = [test for test in results if test["standard"] == str(standard) and test["case"] == case]
        checks = [check for test in group for check in test["checks"]]
        error = max(abs(check["target"] - check["measured"]) for check in checks)
        print(standard, "case", case, "PASS" if all(check["passed"] for check in checks) else "FAIL", f"{len(group)} file(s), "
              f"maximum absolute error {error:.5f} {'dBTP' if case >= 15 else 'LU'}")
        for test in group:
            for check in test["checks"]:
                if not check["passed"]:
                    print(f"  {test['file']} {check['metric']}: {check['measured']} outside "
                          f"[{check['lower']}, {check['upper']}]")
    print(f"Passed {passed}/{len(results)} file checks across {summary['distinct_input_files']} distinct original WAV inputs")
    return int(passed != len(results))


if __name__ == "__main__":
    sys.exit(main())
