"""Make level-matched blind PCM prints of the same frozen Surge performance."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import wave

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("project", type=Path)
p.add_argument("output", type=Path)
args = p.parse_args()
project = args.project.resolve()
out = args.output.resolve()
out.mkdir(parents=True, exist_ok=False)
blind = out / "Blind"
blind.mkdir()
manifest = json.loads((project / "Session.undercut").read_text(encoding="utf-8-sig"))
stage = manifest["tracks"][0]["freeze"]
originals = {"Dry source": project / stage["keyFile"], "Frozen spectral EQ": project / stage["mainFile"]}

def checksum(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def loudness(file):
    result = subprocess.run(["ffmpeg", "-nostdin", "-hide_banner", "-nostats", "-i", file, "-af",
                             "loudnorm=I=-23:TP=-1:LRA=11:print_format=json",
                             "-f", "null", "-"], capture_output=True, text=True, check=True)
    raw = json.loads(re.search(r'\{\s*"input_i".*?\}', result.stderr, re.S).group())
    return {"LUFS": float(raw["input_i"]), "dBTP": float(raw["input_tp"])}

assert checksum(originals["Dry source"]) == stage["keySha256"]
assert checksum(originals["Frozen spectral EQ"]) == stage["mainSha256"]
metrics = {key:loudness(file) for key,file in originals.items()}
target = min(min(stats["LUFS"], stats["LUFS"] - stats["dBTP"] - 1.) for stats in metrics.values())
order = list(originals)
if int(stage["keySha256"][-8:],16) % 2:
    order.reverse()
key = {}
for label, name in zip(("A","B"),order):
    gain = target-metrics[name]["LUFS"]
    output = blind / (label+".wav")
    subprocess.run(["ffmpeg", "-hide_banner", "-nostdin", "-loglevel", "error", "-i", originals[name],
                    "-af", f"volume={gain:.8f}dB", "-map_metadata", "-1", "-c:a", "pcm_s24le", output],check=True)
    info = json.loads(subprocess.check_output(["ffprobe","-v","error","-select_streams","a:0","-show_entries",
        "stream=sample_rate,channels,codec_name,duration_ts,time_base","-of","json",output]))["streams"][0]
    assert (int(info["sample_rate"]),info["channels"],info["codec_name"],int(info["duration_ts"]),info["time_base"]) == (
        stage["sampleRate"],2,"pcm_s24le",stage["frames"],f"1/{stage['sampleRate']}")
    key[label] = {"source":name,"constant_gain_db":gain,"measured":loudness(output),"sha256":checksum(output)}
assert abs(key["A"]["measured"]["LUFS"]-key["B"]["measured"]["LUFS"]) <= .11
(out/"Listening key.json").write_text(json.dumps(key,indent=2)+"\n")
(out/"Listening measurements.json").write_text(json.dumps({"original":metrics,"matched_target_LUFS":target,
    "duration_frames":stage["frames"],"sample_rate":stage["sampleRate"],"source_performance_SHA256":stage["keySha256"],
    "processed_performance_SHA256":stage["mainSha256"]},indent=2)+"\n")
print(json.dumps(key,indent=2))
