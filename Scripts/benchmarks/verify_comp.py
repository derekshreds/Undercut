#!/usr/bin/env python3
"""Verify an After Hours keys take project with the actual Undercut offline host.
Usage: python3 Scripts/benchmarks/verify_comp.py /path/to/Undercut-executable /path/to/project
"""
import array
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


def float_stereo(path):
    blob = path.read_bytes()
    assert blob[:4] == b"RIFF" and blob[8:12] == b"WAVE"
    at, fmt, data = 12, None, None
    while at + 8 <= len(blob):
        name, length = struct.unpack_from("<4sI", blob, at)
        payload = blob[at + 8:at + 8 + length]
        if name == b"fmt ":
            tag, channels, rate, _, _, bits = struct.unpack_from("<HHIIHH", payload)
            if tag == 65534:
                tag = struct.unpack_from("<H", payload, 24)[0]
            fmt = (tag, channels, rate, bits)
        if name == b"data":
            data = payload
        at += 8 + length + (length & 1)
    assert fmt == (3, 2, 48000, 32) and data and len(data) % 8 == 0, (path, fmt)
    return data


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def report(app, project):
    project = project.resolve()
    manifest = json.loads((project / "Session.undercut").read_text())
    keys = next(t for t in manifest["tracks"] if t["name"] == "Glass keys")
    clip, = keys["clips"]
    assert [x["name"] for x in clip["takes"]] == ["Lantern motif", "Offbeat replies", "Upper refrain"]
    assert keys["inserts"][0]["identifier"] == "spectral-eq" and keys["postFx"][0]["identifier"] == "compressor"
    room_id = next(t["id"] for t in manifest["tracks"] if t["name"] == "Chamber")
    assert next(send for send in keys["sends"] if send["targetId"] == room_id)["automation"]
    sketch = next(t for t in manifest["tracks"] if t["name"] == "Keys MIDI sketch")
    assert sketch["mute"] and sketch["instrument"] == "vector" and len(sketch["clips"]) == 3
    assert any(l["parameterId"] == "cutoff" for l in sketch["parameterLanes"])
    paths = {t["id"]: project / t["file"] for t in clip["takes"]}
    hashes = {i: digest(p) for i, p in paths.items()}
    sources = {i: float_stereo(p) for i, p in paths.items()}
    assert len(set(hashes.values())) == 3
    for path in sorted((project / "Sources/MIDI").glob("*.mid")):
        assert path.read_bytes().startswith(b"MThd")
    assert len(list((project / "Sources/MIDI").glob("*.mid"))) == 3
    print("48 kHz stereo float raw takes and SHA-256")
    for ident, path in paths.items():
        print(hashes[ident], path.name)
    master = manifest
    master["master"], master["masterInserts"], master["masterPostFx"] = 1, [], []
    master["masterParameterLanes"], master["exportTailSeconds"], master["renderBits"] = [], 0, 32
    master["tracks"] = [keys]
    keys.update(gain=1, pan=0, solo=False, mute=False, automation=[], parameterLanes=[],
                inserts=[], postFx=[], sends=[], outputId="")
    with tempfile.TemporaryDirectory(prefix="Undercut-keys-proof-") as directory:
        tmp = Path(directory)
        # Works across hosts without symlink permissions. The published project stays untouched.
        shutil.copytree(project / "Sources", tmp / "Sources")
        fixture = tmp / "Dry keys.undercut"
        fixture.write_text(json.dumps(master))
        out = tmp / "Selected performances.wav"
        subprocess.run([str(app), "--render-project", str(fixture), "--stem", "1", "--output", str(out)], check=True)
        actual = float_stereo(out)
    frames = len(actual) // 8
    assert frames == 853333 and all(len(samples) == len(actual) for samples in sources.values())
    expected = [(0,8,0),(8,16,1),(16,24,2),(24,28,1),(28,32,0)]
    for left, right, ordinal in expected:
        mid = (left + right) / 2 * 60 / master["bpm"]
        take = next((e["takeId"] for e in clip["compRanges"] if e["start"] <= mid < e["end"]), clip["takes"][0]["id"])
        assert take == clip["takes"][ordinal]["id"]
        # 16 ms inside each selection excludes both its equal-power transition and the file edges.
        a = round(left * 60 / master["bpm"] * 48000) + 768
        b = min(frames, round(right * 60 / master["bpm"] * 48000)) - 768
        actual_segment = actual[8 * a:8 * b]
        expected_segment = sources[take][8 * a:8 * b]
        assert actual_segment == expected_segment, (left, right, paths[take].name)
        sample = array.array("f")
        sample.frombytes(expected_segment)
        if sys.byteorder != "little":
            sample.byteswap()
        rms = math.sqrt(sum(x*x for x in sample) / len(sample))
        assert rms > .002 and math.isfinite(rms)
        print(f"beats {left:>2}–{right:>2}: {paths[take].stem}; {b-a:,} stereo frames bit-identical; RMS {20*math.log10(rms):.1f} dBFS")
    assert hashes == {i:digest(p) for i,p in paths.items()}
    print(f"{frames:,} aligned frames, {len(clip['takes'])} distinct MIDI performances, source hashes retained.")


if __name__ == "__main__":
    report(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
