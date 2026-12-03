"""Render and measure the factory Platform edit through the packaged host."""
import argparse
from array import array
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import wave


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def pcm(path):
    with wave.open(str(path)) as f:
        assert f.getsampwidth() == 3 and f.getnchannels() == 2
        data = f.readframes(f.getnframes())
        packed = bytearray(len(data) // 3 * 4)
        for i in range(3):
            packed[i+1::4] = data[i::3]
        values = array("i")
        values.frombytes(packed)
        if sys.byteorder != "little":
            values.byteswap()
        return f.getframerate(), values


def verify(app, project, proof):
    proof.mkdir(parents=True, exist_ok=False)
    results = {}
    docs = {}
    stems = project / "Stems"
    for edition, version in [("Original", "Original stereo"), ("Narrowed", "Narrowed bass"), ("Recovered", "Session")]:
        manifest = project / (version + ".undercut")
        for index, name in [(3, "bass"), (7, "bell")]:
            if edition == "Narrowed" and name == "bell":
                continue
            target = stems / (edition + " " + name + ".wav")
            report = proof / (edition + " " + name + ".json")
            subprocess.run([app, "--render-project", manifest, "--stem", str(index), "--output", target, "--stereo-report", report], check=True)
            docs[edition, name] = load(report)
    assert docs["Original", "bass"]["passageCount"] > 0
    assert any(p["bass"] for p in docs["Original", "bass"]["passages"])
    assert docs["Original", "bell"]["fullRange"]["monoLossDb"] < .00001
    raw_rate, dry_bell = pcm(stems / "Original bell.wav")
    rate, wide_bell = pcm(stems / "Recovered bell.wav")
    assert raw_rate == rate and len(dry_bell) == len(wide_bell)
    error = side = 0
    for i in range(0,len(dry_bell),2):
        error = max(error, abs((wide_bell[i]+wide_bell[i+1])-(dry_bell[i]+dry_bell[i+1])))
        side = max(side, abs(wide_bell[i]-wide_bell[i+1]))
    results["bell_generated_side_peak_FS"] = side / 2**32
    results["bell_mono_difference_peak_FS"] = error / 2**32
    assert side / 2**32 > .001 and error / 2**32 < 2.e-6

    rate, raw = pcm(stems / "Original bass.wav")
    _, narrow = pcm(stems / "Narrowed bass.wav")
    _, repaired = pcm(stems / "Recovered bass.wav")
    assert len(raw) == len(narrow) == len(repaired)
    # Use only the anti-polarity portion of the actual source performance.
    left = raw_fold = narrow_fold = recovered_fold = 0.
    n = 0
    for i in range(0,len(raw),2):
        l,r = raw[i]/2**31,raw[i+1]/2**31
        if abs(l)>.002 and abs(l+r)<1.e-6:
            left += l*l
            raw_fold += ((l+r)*.5)**2
            narrow_fold += ((narrow[i]+narrow[i+1])/2**32)**2
            recovered_fold += ((repaired[i]+repaired[i+1])/2**32)**2
            n += 1
    assert n>rate
    results["inverted_bass_frames_above_gate"] = n
    results["original_fold_RMS_relative_to_left"] = (raw_fold/left)**.5
    results["width_only_fold_RMS_relative_to_left"] = (narrow_fold/left)**.5
    results["recovered_fold_RMS_relative_to_left"] = (recovered_fold/left)**.5
    assert results["width_only_fold_RMS_relative_to_left"]<.001 and results["recovered_fold_RMS_relative_to_left"]>.4
    for key in ("Original","Recovered"):
        report=docs[key, "bass"]
        results[key.lower()+"_bass_loss_dB"]=report["bassUnder120Hz"]["monoLossDb"]
    assert results["original_bass_loss_dB"] > results["recovered_bass_loss_dB"] + .35
    mix=project/"Mixdowns/Chromatic Transit - Platform edit.wav"
    results["master_file_sha256"] = hashlib.sha256(mix.read_bytes()).hexdigest()
    subprocess.run([app,"--analyze-audio",mix,"--stereo-report",proof/"Master image.json"],check=True)
    (proof/"Results.json").write_text(json.dumps(results, indent=2)+"\n")
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    for arg in ["executable","project","new_evidence_dir"]:
        parser.add_argument(arg,type=Path)
    args=parser.parse_args()
    verify(args.executable.resolve(),args.project.resolve(),args.new_evidence_dir.resolve())
