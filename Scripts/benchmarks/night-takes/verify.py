"""Check authored MIDI take splices, recall, guide, source MIDI and audible performance renders."""
import argparse
from collections import Counter, defaultdict, deque
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import wave


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def sha(path):
    h=hashlib.sha256()
    with path.open("rb") as stream:
        for b in iter(lambda:stream.read(1048576),b""):h.update(b)
    return h.hexdigest()


def notes(path):
    """Read SMF events independently, retaining physical note-off velocity and channel."""
    raw=path.read_bytes()
    assert raw[:4]==b"MThd"
    _,tracks,ppq=struct.unpack(">HHH",raw[8:14]);assert 0<ppq<0x8000
    cursor=8+int.from_bytes(raw[4:8],"big");result=[]
    for _ in range(tracks):
        assert raw[cursor:cursor+4]==b"MTrk"
        size=int.from_bytes(raw[cursor+4:cursor+8],"big");p=cursor+8;cursor=p+size
        held=defaultdict(deque);running=0;tick=0
        def number():
            nonlocal p
            value=0
            for _ in range(4):
                byte=raw[p];p+=1;value=(value<<7)|(byte&127)
                if byte<128:return value
            raise ValueError("Bad MIDI variable-length integer")
        while p<cursor:
            tick+=number();status=raw[p]
            if status>=128:p+=1
            else:status=running
            if status==255:
                p+=1;n=number();p+=n;running=0;continue
            if status in (240,247):
                n=number();p+=n;running=0;continue
            running=status;kind=status>>4;ch=1+(status&15);key=raw[p];p+=1
            if kind in (12,13):continue
            val=raw[p];p+=1
            if kind==9 and val:held[ch,key].append((tick,val))
            elif kind==8 or (kind==9 and not val):
                if held[ch,key]:
                    start,vel=held[ch,key].popleft()
                    result.append((start/ppq,tick/ppq,ch,key,vel,val))
        assert p==cursor
    return result


def pcm(path):
    with wave.open(str(path)) as f:return f.getframerate(),f.readframes(f.getnframes())


def run(app,project,evidence):
    evidence.mkdir(parents=True,exist_ok=False)
    live=project/"Session.undercut";session=read(live);tr=session["tracks"][0];clip=tr["clips"][1];folder=clip["midiComp"]
    assert session["version"]==12 and clip["beat"]==8 and clip["length"]==16
    all_takes=folder["takes"];ids=[t["id"] for t in all_takes]
    assert [t["name"] for t in all_takes]==["Long line","Open hand","Glass answer","Pickup"]
    before={t["file"]:sha(project/t["file"]) for t in all_takes}
    manifest_hash=sha(live)
    def invoke(*args,reject=False):
        result=subprocess.run([str(app),*map(str,args)],capture_output=True,text=True)
        if (result.returncode==0)==reject:raise RuntimeError(str(args)+"\n"+result.stdout+"\n"+result.stderr)
        return result
    def takes(verb,source,*args):
        return invoke(verb,source,"--track",1,"--clip",2,*args)
    report=evidence/"Folder.json";takes("--describe-midi-takes",live,"--output",report)
    ranges=read(report)["ranges"];assert [p["take"] for p in ranges]==ids
    assert [(a["start"],a["end"]) for a in ranges]==[(0,4),(4,8),(8,14),(14,16)]
    comp=project/"Stems/Night takes - selected phrases.mid"
    invoke("--render-project",live,"--midi-track",1,"--loop-range","--output",comp)
    compiled=notes(comp);checked=0
    def normalized(n):
        return (round(n[0]*960),round(n[1]*960),*n[2:])
    for t,span in zip(all_takes,ranges):
        exported=project/"Stems"/(t["name"]+" - performance.mid")
        takes("--export-midi-take",live,"--take",t["id"],"--output",exported)
        original=notes(project/t["file"]);actual=notes(exported)
        assert Counter(map(normalized,actual))==Counter(map(normalized,original)),t["name"]+" changed its notes on export"
        candidates=[(a+t["start"],b+t["start"],*v) for a,b,*v in original if a+t["start"]>span["start"]+.01 and b+t["start"]<span["end"]-.01]
        selected=[n for n in compiled if n[0]>span["start"]+.01 and n[1]<span["end"]-.01]
        assert Counter(map(normalized,candidates))==Counter(map(normalized,selected)),t["name"]+" disagrees with the printed splice"
        checked+=len(candidates)
    assert checked>=15
    guide=project/"Guides/Pickup - selected source.txt"
    takes("--midi-take-guide",live,"--take",4,"--output",guide)
    guide_text=guide.read_text(encoding="utf-8-sig");assert "Pickup" in guide_text and "Key release velocity" in guide_text
    def stem(source,target):
        invoke("--render-project",source,"--stem",1,"--loop-range","--tail-seconds","1.5","--output",target)
        return pcm(target)
    base=stem(live,project/"Stems/Night takes - comp.wav")
    single=stem(project/"Long line.undercut",project/"Stems/Night takes - long line.wav")
    flat=stem(project/"Fixed release.undercut",project/"Stems/Night takes - fixed release.wav")
    assert base[0]==single[0]==flat[0] and len(base[1])==len(single[1])==len(flat[1])
    first=round(3.9*60/session["bpm"]*base[0])*6
    assert base[1][:first]==single[1][:first] and base[1][first:]!=single[1][first:]
    def difference(a,b):
        peak=energy=0;ref=0
        for i in range(0,len(a),3):
            x=int.from_bytes(a[i:i+3],"little",signed=True);y=int.from_bytes(b[i:i+3],"little",signed=True)
            delta=x-y;peak=max(peak,abs(delta));energy+=delta*delta;ref+=x*x
        return {"peak_FS":peak/8388608,"relative_RMS_dB":10*math.log10(energy/ref)}
    lift=difference(base[1],flat[1]);assert lift["peak_FS"]>.01
    alt=project/"Pickup variation.undercut"
    takes("--swipe-midi-take",live,"--take",4,"--from",12,"--to",16,"--output",alt)
    assert read(alt)["tracks"][0]["clips"][1]["midiComp"]["takes"]==all_takes
    altpcm=stem(alt,evidence/"Selected pickup.wav");assert altpcm[1]!=base[1]
    duplicate=project/"Collected alternate.undercut"
    takes("--add-midi-take",live,"--source",project/all_takes[1]["file"],"--source-track",2,"--name","Collected alternate","--output",duplicate)
    add=read(duplicate)["tracks"][0]["clips"][1]
    assert len(add["midiComp"]["takes"])==5 and len(add["notes"])==len(clip["notes"])
    assert stem(duplicate,evidence/"Unselected alternate.wav")==base
    new=add["midiComp"]["takes"][-1];assert sha(project/new["file"])==before[all_takes[1]["file"]]
    comparison=project/"Comparisons/MIDI performances/Long line and Open hand"
    takes("--compare-midi-takes",live,"--take-a",1,"--take-b",2,"--output",comparison)
    receipt=read(comparison/"Comparison.json");assert [receipt["A"]["takeId"],receipt["B"]["takeId"]]==ids[:2]
    assert receipt["startBeat"]==8 and receipt["endBeat"]==24
    for slot in ["A","B"]:
        assert sha(comparison/receipt[slot]["file"])==receipt[slot]["sha256"]
        assert sha(comparison/receipt[slot]["session"])==receipt[slot]["sessionSha256"]
    invoke("--swipe-midi-take",live,"--track",1,"--clip",2,"--take",4,"--from",0,"--to",1,"--output",project/"Invalid.undercut",reject=True)
    invoke("--export-midi-take",live,"--track",1,"--clip",2,"--take",1,"--output",project/all_takes[0]["file"],reject=True)
    assert not (project/"Invalid.undercut").exists() and sha(live)==manifest_hash
    assert before=={n:sha(project/n) for n in before}
    moved=evidence/"Moved source";moved.mkdir();shutil.copytree(project/"Sources",moved/"Sources");shutil.copyfile(live,moved/live.name)
    assert stem(moved/live.name,moved/"Moved.wav")==base
    data={"source_files_sha256":before,"takes":len(all_takes),"splices":len(ranges),"interior_notes_independently_matched":checked,
          "full_export_notes":len(compiled),"source_note_exports_match":True,"release_velocity_audio_difference":lift,
          "stereo_frames":len(base[1])//6,"pcm_sha256":hashlib.sha256(base[1]).hexdigest(),"relocated_stem_identical":True,
          "first_phrase_identical_to_source":True,"retained_comparison":str(comparison.relative_to(project))}
    (evidence/"Results.json").write_text(json.dumps(data,indent=2)+"\n")
    print(json.dumps(data,indent=2))


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    for key in ["executable","project","new_evidence_dir"]:p.add_argument(key,type=Path)
    args=p.parse_args();run(args.executable.resolve(),args.project.resolve(),args.new_evidence_dir.resolve())
