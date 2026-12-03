"""Print musical stereo and folded comparisons from the Platform edit's verified stems."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import subprocess


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("ffmpeg",type=Path)
    p.add_argument("project",type=Path)
    p.add_argument("new_directory",type=Path)
    args=p.parse_args()
    ff=str(args.ffmpeg.resolve());out=args.new_directory;out.mkdir(parents=True,exist_ok=False)
    stems=args.project/"Stems";pairs=out/"Stereo bell - blind";pairs.mkdir()
    def print_audio(source, target, filters):
        subprocess.run([ff,"-hide_banner","-loglevel","error","-nostdin","-n","-i",str(source),"-af",filters,
                        "-c:a","pcm_s24le",str(target)],check=True)
    def levels(source,filters=None):
        af=((filters+",") if filters else "")+"ebur128=peak=true"
        proc=subprocess.run([ff,"-hide_banner","-nostdin","-i",str(source),"-af",af,"-f","null","-"],capture_output=True,text=True,check=True)
        end=proc.stderr.rsplit("Summary:",1)[-1]
        return float(re.search(r"I:\s*([-\d.]+) LUFS",end).group(1)),float(re.search(r"Peak:\s*([-\d.]+) dBFS",end).group(1))
    # An identical fixed trim preserves the change in mono audibility across the bar-5 transition.
    interval="atrim=start=6:end=15,asetpts=PTS-STARTPTS,afade=t=in:d=0.012,afade=t=out:st=8.98:d=0.02"
    for edition in ["Original","Narrowed","Recovered"]:
        f=stems/(edition+" bass.wav")
        print_audio(f,out/(edition+" bass - mono.wav"),interval+",pan=mono|c0=0.5*c0+0.5*c1")
    interval="atrim=start=6:end=18,asetpts=PTS-STARTPTS,afade=t=in:d=0.012,afade=t=out:st=11.98:d=0.02"
    renders=[("A","Recovered"),("B","Original")]
    original=[levels(stems/(name+" bell.wav"),interval) for _,name in renders]
    target=min(-22.,*(lu-1.-tp for lu,tp in original))
    key={}
    for (label,name),(lu,tp) in zip(renders,original):
        src=stems/(name+" bell.wav");gain=target-lu;dest=pairs/(label+".wav")
        print_audio(src,dest,interval+f",volume={gain:.4f}dB")
        actual,peak=levels(dest)
        assert math.isfinite(actual) and abs(actual-target)<=.16 and peak<-.8
        key[label]={"source":name+" bell","lufs":actual,"true_peak_dbtp":peak,"gain_db":round(gain,4),"sha256":hashlib.sha256(dest.read_bytes()).hexdigest()}
    (out/"Listening key.json").write_text(json.dumps(key,indent=2)+"\n")
    (out/"Listening notes.txt").write_text("Bass: three mono folds of the same nine seconds, with identical gain. The low bass inverts between channels as the music reaches the middle section. Compare Original, Narrowed and Recovered.\n\nBell: two loudness-matched stereo renders of the same twelve seconds. Open A and B in Compare, or listen in stereo then switch Monitors to Mono. Listening key.json identifies the treatments and levels.\n")
    print(json.dumps(key,indent=2))


if __name__=="__main__":
    main()
