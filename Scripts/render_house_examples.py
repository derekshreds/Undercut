"""Create Undercut's featured song sessions, their full masters, additive stems and musician's handoffs."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import wave

SONGS = (("Counterweight", "--counterweight"), ("Heat Mirage", "--heat-mirage"), ("Night Transfer", "--night-transfer"),
         ("Off Axis", "--off-axis"),
         ("Heat Mirage - Club Mix", "--heat-mirage-club"), ("Night Transfer - Minimal Mix", "--night-transfer-minimal"),
         ("Back Pressure", "--back-pressure"), ("Back Pressure - Baixo Dub", "--baixo-dub"))


def read(path):
    return json.loads(path.read_bytes())


def guide(project, song):
    session = read(project / "Session.undercut")
    tour = read(project / "Guides/Production.json")
    channels = {t["id"]: t["name"] for t in session["tracks"]}
    lines = [f"# {song}", "", tour["summary"], "",
             "Click the project cover in Undercut to hear each chapter in context, isolate the featured tracks, or open its control.", "",
             "## Arrangement", "", "| Start bar | Section |", "| --- | --- |"]
    for s in session["sections"]:
        lines.append(f'| {int(s["beat"]/4)+1} | {s["name"]} |')
    for c in tour["chapters"]:
        start, end = int(c["startBeat"]/4)+1, round(c["endBeat"]/4)
        lines += ["", "## "+c["title"], "", f'Bars {start}–{end}. Listen to '+", ".join(channels[i] for i in c["tracks"])+".", "", c["body"]]
    feeds = ("Stems/Master feeds contains aligned mixer feeds and their pre-master reference."
             if (project / "Stems/Master feeds/Stems.json").is_file()
             else "Choose Master input stems in Export to print aligned mixer feeds and a pre-master reference.")
    lines += ["", "## Files", "", "Mixdowns contains the full stereo master. " + feeds +
              " Sources/MIDI contains the performances. The multitrack MIDI score carries the instrument parts, tempo, meter and section markers.", ""]
    output = project/"Guides/Production notes.md"
    if not output.exists():
        with output.open("x",encoding="utf-8") as f:
            f.write("\n".join(lines))


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app",type=Path)
    parser.add_argument("examples",type=Path)
    parser.add_argument("--song", choices=[name for name, _ in SONGS], action="append",
                        help="Render only the selected song. Repeat to select more than one.")
    parser.add_argument("--complete-existing", action="store_true", help="Add missing deliveries to existing factory project folders")
    parser.add_argument("--omit-stems", action="store_true", help="Deliver only the editable project, stereo master and MIDI score.")
    args=parser.parse_args()
    app=str(args.app.resolve())
    for name,flag in SONGS:
        if args.song and name not in args.song:
            continue
        project=args.examples.resolve()/name
        if not project.exists() or not args.complete_existing:
            subprocess.run([app,"--create-demo",project,flag],check=True)
        manifest=project/"Session.undercut"
        s=read(manifest)
        if s["name"]!=name or s["bars"]<80 or len(s["sections"])<6:
            raise ValueError(f"Unexpected source arrangement in {project}")
        master=project/"Mixdowns"/(name+".wav")
        stems=project/"Stems/Master feeds"
        score=project/"Sources/MIDI"/(name+" - complete score.mid")
        if not master.exists():
            subprocess.run([app,"--render-project",manifest,"--output",master,"--report",project/"Mixdowns/Master measurement.txt"],check=True)
        if not args.omit_stems and not stems.exists():
            subprocess.run([app,"--render-project",manifest,"--render-bits","32","--stem-set","master-feeds","--output",stems],check=True)
        if not score.exists():
            subprocess.run([app,"--export-midi-arrangement",manifest,"--output",score],check=True)
        guide(project,name)
        with wave.open(str(master)) as w:
            assert w.getnframes()/w.getframerate() >= 150 and w.getsampwidth()==3 and w.getnchannels()==2
        if not args.omit_stems:
            assert read(stems/"Stems.json")["sameRenderPass"]
        mp3=master.with_suffix(".mp3")
        if shutil.which("ffmpeg") and not mp3.exists():
            subprocess.run(["ffmpeg","-v","error","-nostdin","-n","-i",master,"-c:a","libmp3lame","-b:a","320k",
                            "-metadata","title="+name,"-metadata","artist=Undercut",mp3],check=True)
        print(f"Ready: {name}",flush=True)


if __name__=="__main__":
    main()
