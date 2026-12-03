"""Prepare a blind, equal-loudness music pair from Studio's retained MIDI comparison."""
import argparse
from pathlib import Path
import hashlib
import json
import re
import subprocess


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for key in ["ffmpeg","project","new_output"]:p.add_argument(key,type=Path)
    args=p.parse_args();out=args.new_output;out.mkdir(parents=True,exist_ok=False)
    prints=args.project/"Comparisons/MIDI performances/Long line and Open hand";doc=json.loads((prints/"Comparison.json").read_text(encoding="utf-8-sig"))
    def measure(path):
        run=subprocess.run([args.ffmpeg,"-hide_banner","-nostdin","-i",path,"-af","ebur128=peak=true","-f","null","-"],capture_output=True,text=True,check=True)
        summary=run.stderr.rsplit("Summary:",1)[-1]
        return float(re.search(r"I:\s*([-\d.]+) LUFS",summary)[1]),float(re.search(r"Peak:\s*([-\d.]+) dBFS",summary)[1])
    rows=[("B",doc["A"]),("A",doc["B"])]
    readings=[measure(prints/r["file"]) for _,r in rows]
    target=min(-20.,*(lu-1.-tp for lu,tp in readings))
    key={}
    for (label,r),(lu,tp) in zip(rows,readings):
        file=out/(label+".wav");trim=target-lu
        subprocess.run([args.ffmpeg,"-hide_banner","-loglevel","error","-nostdin","-n","-i",prints/r["file"],"-af",f"volume={trim:.4f}dB","-c:a","pcm_s24le",file],check=True)
        measured,peak=measure(file);assert abs(measured-target)<=.16 and peak<-.8
        key[label]=dict(take=r["name"],source_sha256=r["sha256"],gain_db=trim,integrated_lufs=measured,true_peak_dbtp=peak,
                        sha256=hashlib.sha256(file.read_bytes()).hexdigest())
    (out/"Answer key.json").write_text(json.dumps(key,indent=2)+"\n")
    (out/"Listening notes.txt").write_text("A and B are two performances of the same four bars from Glass Current - Night takes. Both run through the same Vector Poly instrument and track path. Each stereo file has one constant trim for matched program loudness. The answer key identifies the takes. Sources/MIDI/Performances contains the four immutable source performances; the project lets you swipe between them.\n")
    print(json.dumps(key,indent=2))
if __name__=="__main__":main()
