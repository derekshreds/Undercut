"""Make loudness-matched stereo comparison files from a completed retained clip-level proposal."""
from pathlib import Path
import argparse,hashlib,json,re,subprocess

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for arg in ("ffmpeg","receipt","new_folder"):p.add_argument(arg,type=Path)
    args=p.parse_args();out=args.new_folder;out.mkdir(parents=True,exist_ok=False)
    doc=json.loads(args.receipt.read_text(encoding="utf-8-sig"));assert doc["format"]=="Undercut clip level proposal"
    def level(path):
        r=subprocess.run([args.ffmpeg,"-nostdin","-hide_banner","-i",path,"-af","ebur128=peak=true","-f","null","-"],capture_output=True,text=True,check=True)
        s=r.stderr.rsplit("Summary:",1)[-1]
        return float(re.search(r"I:\s*([-\d.]+) LUFS",s)[1]),float(re.search(r"Peak:\s*([-\d.]+) dBFS",s)[1])
    files=[args.receipt.parent/"Before.wav",args.receipt.parent/"After.wav"]
    levels=list(map(level,files));goal=min(-22.,*(lu-1.-peak for lu,peak in levels));key={}
    for label,path,(lu,_) in zip(["B","A"],files,levels):
        dest=out/(label+".wav");gain=goal-lu
        subprocess.run([args.ffmpeg,"-nostdin","-hide_banner","-loglevel","error","-n","-i",path,"-af",f"volume={gain:.6f}dB","-c:a","pcm_s24le",dest],check=True)
        loud,peak=level(dest);assert abs(loud-goal)<=.16 and peak<-.8
        key[label]={"source":path.name,"trim_db":round(gain,4),"LUFS":loud,"dBTP":peak,"sha256":hashlib.sha256(dest.read_bytes()).hexdigest()}
    (out/"Listening key.json").write_text(json.dumps(key,indent=2)+"\n")
    (out/"Listening notes.txt").write_text("Both files contain the same stereo Room pass in Porcelain Room - Lantern edit. One uses the manual edit; the other adds an automatic ride and its measured true-peak correction. Use Compare for a blind audition. Each file has one fixed trim. The original before and after float WAVs are in the project’s retained level preview.\n")
    print(json.dumps(key,indent=2))
if __name__=="__main__":main()
