"""Prepare the two probes and compare their checked, sample-aligned float renders."""
import argparse
import array
import csv
import hashlib
import json
import math
from pathlib import Path
import shutil
import subprocess
import sys

RATES = (44100, 48000, 96000, 192000)
SHIFTS = (0, 7, -5)
SOURCE = (0., .39073, .95519, 1.45283, 2.)
TARGET = (0., .54731, 1.07543, 1.63617, 2.28473)
HERE = Path(__file__).resolve().parent
IMAGE = "undercut-qa-frequency-wine:x64-trixie"


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def save(path, obj):
    path.write_text(json.dumps(obj, indent=2) + "\n")


def invoke(command, log):
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log.write("$ " + subprocess.list2cmdline(list(map(str, command))) + "\n")
    log.write(result.stdout.decode(errors="replace"))
    log.flush()
    result.check_returncode()


def fixture(rate, filename):
    result = array.array("f")
    for i in range(rate * 2):
        t = i / rate
        solo = min(1., max(0., (t - .012) / .018), max(0., (.48 - t) / .024))
        chord = min(1., max(0., (t - .47) / .04), max(0., (1.995 - t) / .04))
        a = .19 * solo * math.sin(math.tau * 329.628 * t)
        common = chord * .09 * math.sin(math.tau * 220 * t)
        a += common + chord * .155 * math.sin(math.tau * 440 * t)
        b = .6 * common + chord * .145 * math.sin(math.tau * 659.255 * t + .43)
        for event in SOURCE[1:-1]:
            delta = t - round(event * rate) / rate
            if abs(delta) < .050:
                # A short, high-register mallet partial and its wooden lower overtone.
                env = math.exp(-.5 * (delta / .0065) ** 2)
                pulse = env * (.34 * math.cos(math.tau * 5600 * delta)
                               + .10 * math.sin(math.tau * 2833 * delta))
                a += pulse
                b += .74 * pulse
        result.extend((a, b))
    if sys.byteorder != "little":
        result.byteswap()
    filename.write_bytes(result.tobytes())


def prepare(args):
    root, out, tc = args.source.resolve(), args.output.resolve(), args.toolchain.resolve()
    out.mkdir(exist_ok=False, parents=True)
    for child in ("inputs", "mac-output", "windows-output"):
        (out / child).mkdir()
    for rate in RATES:
        fixture(rate, out / "inputs" / f"{rate}.f32")
    engine = root / "Source/Engine"
    pffft = root / "Plugins/third_party/pffft"
    suite = HERE / "probe.cpp"
    cc = tc / "bin/x86_64-w64-mingw32-clang"
    cxx = tc / "bin/x86_64-w64-mingw32-clang++"
    native = shutil.which("clang++")
    if not native:
        raise RuntimeError("Apple clang++ required for the Accelerate reference")
    exe = out / "inputs/elastic_probe.exe"
    mac = out / "elastic_probe"
    with (out / "build.log").open("w") as log:
        invoke([native, "--version"], log)
        invoke([cxx, "--version"], log)
        objects = []
        for name in ("pffft.c", "pffft_common.c"):
            obj = out / (name + ".o")
            invoke([cc, "-std=c11", "-O3", "-msse2", "-DPFFFT_STATIC_DEFINE", "-I", pffft / "include",
                    "-c", pffft / "src" / name, "-o", obj], log)
            objects.append(obj)
        invoke([cxx, "-std=c++17", "-O3", "-static", "-DPFFFT_STATIC_DEFINE", "-DSIGNALSMITH_USE_PFFFT=1",
                "-I", pffft / "include", "-I", engine, suite, engine / "ResamplingKernel.cpp", *objects,
                "-o", exe], log)
        invoke([native, "-std=c++17", "-O3", "-DSIGNALSMITH_USE_ACCELERATE=1", "-I", engine, suite,
                engine / "ResamplingKernel.cpp", "-framework", "Accelerate", "-o", mac], log)
    with (out / "pe-imports.txt").open("w") as log:
        invoke([tc / "bin/llvm-readobj", "--file-headers", "--coff-imports", exe], log)
    core_files = [engine / name for name in ("ElasticStretch.h", "ResamplingKernel.cpp", "ResamplingKernel.h")]
    core_files += [p for d in (engine / "third_party/signalsmith", pffft)
                   for p in sorted(d.rglob("*")) if p.suffix in (".c", ".h", ".txt")]
    receipt = {
        "input_format": "stereo float32 little-endian, identical files on both platforms",
        "source_seconds": SOURCE, "target_seconds": TARGET, "semitones": SHIFTS,
        "root_source_sha256": {str(p.relative_to(root)): sha(p) for p in core_files},
        "probe_sources_sha256": {p.name: sha(p) for p in (suite, Path(__file__).resolve())},
        "tools_sha256": {str(p): sha(p.resolve()) for p in (Path(native), cc, cxx, tc / "bin/llvm-readobj")},
        "windows_exe_sha256": sha(exe), "mac_binary_sha256": sha(mac),
        "source_fixture_sha256": {p.name: sha(p) for p in sorted((out / "inputs").glob("*.f32"))},
        "expected_wine_image": IMAGE,
    }
    save(out / "build-receipt.json", receipt)
    with (out / "mac-run.log").open("w") as log:
        invoke([mac, out / "inputs", out / "mac-output"], log)
    print(f"Native run passed; x64 PE and four identical inputs are ready in {out / 'inputs'}.", flush=True)


def read_float(path):
    data = array.array("f")
    data.frombytes(path.read_bytes())
    if sys.byteorder != "little":
        data.byteswap()
    return data


def compare(args):
    out = args.output.resolve()
    tables = {}
    for platform in ("mac", "windows"):
        with (out / (platform + "-output/measurements.csv")).open() as f:
            rows = list(csv.DictReader(f))
        tables[platform] = {(int(r["rate"]), int(r["shift"])): r for r in rows}
        if len(rows) != len(RATES) * len(SHIFTS):
            raise ValueError(f"Incomplete {platform} results")
    records = []
    wave_hashes = {}
    for rate in RATES:
        for shift in SHIFTS:
            left, right = (out / (s + "-output") / f"{rate}_{shift}.f32" for s in ("mac", "windows"))
            mac, windows = read_float(left), read_float(right)
            frame_count = math.floor(rate * TARGET[-1] + .5)
            if len(mac) != frame_count * 2 or len(windows) != len(mac):
                raise ValueError("Output dimensions differ")
            a, b = tables["mac"][rate, shift], tables["windows"][rate, shift]
            reference = sum(x*x for x in mac)
            square = sum((x-y)**2 for x, y in zip(mac, windows))
            norm = math.sqrt(reference * sum(y*y for y in windows))
            records.append({
                "rate": rate, "shift": shift, "frames": frame_count,
                "peak_sample_difference": max(abs(x-y) for x, y in zip(mac, windows)),
                "rms_difference_db_relative_to_mac": 10*math.log10(max(1e-30, square/reference)),
                "waveform_correlation": sum(x*y for x, y in zip(mac, windows))/norm,
                "max_platform_pitch_difference_cents": max(abs(float(a[k])-float(b[k])) for k in ("left_cents","right_cents")),
                "max_platform_marker_difference_ms": max(abs(float(a[k])-float(b[k])) for k in ("marker1_ms","marker2_ms","marker3_ms")),
            })
            wave_hashes[left.relative_to(out).as_posix()] = sha(left)
            wave_hashes[right.relative_to(out).as_posix()] = sha(right)
    with (out / "platform-comparison.csv").open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(records[0]))
        writer.writeheader()
        writer.writerows(records)
    summary = {}
    for platform, table in tables.items():
        rows = list(table.values())
        summary[platform] = {
            "renders":len(rows), "onset_measurements": 3*len(rows),
            "largest_abs_pitch_cents":max(abs(float(r[k])) for r in rows for k in ("left_cents","right_cents")),
            "largest_abs_marker_residual_ms":max(abs(float(r[k])) for r in rows for k in ("marker1_ms","marker2_ms","marker3_ms")),
            "largest_abs_common_stereo_error_db":max(abs(float(r["common_stereo_error_db"])) for r in rows),
            "loudest_isolated_right_rms_dbfs":max(float(r["silent_right_dbfs"]) for r in rows),
            "all_frame_counts_exact":all(int(r["frames"])==math.floor(int(r["rate"])*TARGET[-1]+.5) for r in rows),
        }
    summary["across_platform"] = {
        "max_pitch_difference_cents": max(r["max_platform_pitch_difference_cents"] for r in records),
        "max_marker_difference_ms": max(r["max_platform_marker_difference_ms"] for r in records),
        "loudest_difference_db_relative_to_mac": max(r["rms_difference_db_relative_to_mac"] for r in records),
        "minimum_correlation": min(r["waveform_correlation"] for r in records),
        "max_sample_difference": max(r["peak_sample_difference"] for r in records),
    }
    if not all(v["all_frame_counts_exact"] for v in (summary["mac"],summary["windows"])):
        raise ValueError("Incorrect returned sample length")
    save(out / "summary.json", summary)
    save(out / "render-sha256.json",wave_hashes)
    print(json.dumps(summary,indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    p = sub.add_parser("prepare")
    p.add_argument("source", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("toolchain", type=Path)
    p = sub.add_parser("compare")
    p.add_argument("output", type=Path)
    args = parser.parse_args()
    (prepare if args.action == "prepare" else compare)(args)


if __name__ == "__main__":
    main()
