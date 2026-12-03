"""Qualify visible clip audio, gain laws, loudness targets and portable retained previews through Studio."""
from array import array
import argparse
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import wave


def read(f):
    return json.loads(f.read_text(encoding="utf-8-sig"))


def sha(f):
    h=hashlib.sha256()
    with f.open("rb") as stream:
        for b in iter(lambda:stream.read(1048576),b""):h.update(b)
    return h.hexdigest()


def f32(path):
    data=path.read_bytes()
    assert data[:4]==b"RIFF" and data[8:12]==b"WAVE"
    rate=channels=0;p=12
    while p+8<=len(data):
        name=data[p:p+4];n=int.from_bytes(data[p+4:p+8],"little");p+=8
        if name==b"fmt ":
            fmt,channels,rate=struct.unpack("<HHI",data[p:p+8]);assert fmt in (3,65534)
            assert int.from_bytes(data[p+14:p+16],"little")==32
        if name==b"data":
            samples=array("f");samples.frombytes(data[p:p+n]);assert len(samples)*4==n and channels==2
            if sys.byteorder!="little":samples.byteswap()
            return rate,samples
        p+=n+(n%2)
    raise ValueError("Missing float PCM")


def pcm(path):
    with wave.open(str(path)) as r:return r.getframerate(),r.getnframes(),r.readframes(r.getnframes())


def proof(app, companion, proj, evidence):
    evidence.mkdir(parents=True,exist_ok=False)
    def run(*args,reject=False):
        r=subprocess.run([str(app),*map(str,args)],capture_output=True,text=True)
        if (r.returncode==0)==reject:raise RuntimeError(f"{args}\n{r.stdout}\n{r.stderr}")
    def cmd(op,manifest,ci,*args):run(op,manifest,"--track",1,"--clip",ci,*args)
    master=proj/"Session.undercut";manual=proj/"Fades and manual gain.undercut";raw=proj/"Recorded levels.undercut"
    doc=read(master);lead=doc["tracks"][0];assert doc["version"]==13 and lead["name"]=="Lantern lead"
    original_sources={p.relative_to(proj).as_posix():sha(p) for p in (proj/"Sources").rglob("*") if p.is_file()}
    original_session=sha(master)
    receipt=proj/"Comparisons/Clip levels/Room pass ride/Levels.json";plan=read(receipt)
    assert plan["method"]=="ride" and plan["ridePoints"]>4
    assert sha(receipt.parent/"Before.wav")==plan["beforeSHA256"] and sha(receipt.parent/"After.wav")==plan["afterSHA256"]
    pair=lead["clips"][0]["gainStage"]["fadeOut"];other=lead["clips"][1]["gainStage"]["fadeIn"]
    assert pair["pairId"]==other["pairId"] and pair["law"]==other["law"]==1
    info={}
    details=evidence/"Room gain.json";cmd("--describe-clip-gain",master,2,"--output",details)
    measured=read(details);assert len(measured["manual"])==5 and len(measured["ride"])==plan["ridePoints"]
    rated=proj/"Stems/Room pass - measured ride.wav";cmd("--print-clip",master,2,"--output",rated)
    rate,actual=f32(rated);assert (rate,actual)==f32(receipt.parent/"After.wav")
    current=evidence/"Room manual.wav";cmd("--print-clip",manual,2,"--output",current)
    assert f32(current)==f32(receipt.parent/"Before.wav")
    retained=proj/"Restored room ride.undercut";cmd("--restore-clip-levels",manual,2,"--receipt",receipt,"--output",retained)
    bounce=evidence/"Restored master.wav";run("--render-project",retained,"--output",bounce)
    album=proj/"Mixdowns/Porcelain Room - Lantern edit.wav";assert pcm(album)==pcm(bounce)
    # Static trim, polarity and a dB-linear ramp against independent frame-domain arithmetic.
    edit1=evidence/"ramp start.wav";cmd("--print-clip",raw,3,"--dry","--output",edit1)
    r,source=f32(edit1);assert r==rate
    part=proj/"Inverted lead.undercut";cmd("--edit-clip-gain",raw,3,"--trim-db",-3,"--invert","on","--node-beat",0,"--db",0,"--output",part)
    shaped=proj/"Inverted lead ramp.undercut";cmd("--edit-clip-gain",part,3,"--node-beat",12,"--db",6,"--output",shaped)
    ramp=evidence/"Linear ramp.wav";cmd("--print-clip",shaped,3,"--output",ramp);_,out=f32(ramp)
    assert len(out)==len(source)
    beat=doc["tracks"][0]["clips"][2]["beat"];sr0=round(rate*60*beat/doc["bpm"])
    largest=0
    for j,(a,b) in enumerate(zip(source,out)):
        fraction=min(1.,max(0.,((j//2+sr0)*doc["bpm"]/rate/60.-beat)/12.))
        largest=max(largest,abs(b+a*10**((-3.+6.*fraction)/20.)))
    assert largest<1.e-5,largest;info["signed_linear_ramp_max_error_FS"]=largest
    matched=proj/"Matched to close pass.undercut";save=proj/"Comparisons/Clip levels/Match to close pass"
    cmd("--match-clip-levels",manual,2,"--reference-track",1,"--reference-clip",1,"--ceiling",-1,"--output",matched,"--preview-folder",save)
    ref=read(save/"Levels.json");assert abs(ref["targetLUFS"]-ref["reference"]["integratedLUFS"])<.0001
    if not ref["peakConstrained"]:assert abs(ref["targetLUFS"]-ref["after"]["integratedLUFS"])<.13
    limit=proj/"Peak-limited room.undercut";limited=proj/"Comparisons/Clip levels/Peak-limited room"
    cmd("--match-clip-levels",manual,2,"--target-lufs",-8,"--ceiling",-15,"--output",limit,"--preview-folder",limited)
    blocked=read(limited/"Levels.json");assert blocked["peakConstrained"] and abs(blocked["after"]["truePeakDBTP"]+15)<.02
    peak_file=proj/"Peak matched.undercut";pk=proj/"Comparisons/Clip levels/Peak target"
    cmd("--match-clip-levels",manual,3,"--method","peak","--ceiling",-9,"--output",peak_file,"--preview-folder",pk)
    assert abs(read(pk/"Levels.json")["after"]["truePeakDBTP"]+9)<.02
    # Compare the editable ride with the same causal leveler, including any additional measured peak trim.
    live=evidence/"Live room ride.wav";p=plan["rider"]
    delta=plan["proposedGain"]["trimDb"]-read(manual)["tracks"][0]["clips"][1]["gainStage"]["trimDb"]
    base_cmd=[str(companion),"--input",str(current),"--output",str(live),"--target",str(plan["targetLUFS"]),"--boost",str(p["boost"]),"--cut",str(p["cut"]),"--response",str(p["responseMs"]),"--hold",str(p["holdMs"]),"--gate",str(p["gateLUFS"]),"--amount",str(p["amount"])]
    subprocess.run(base_cmd,check=True);_,live_audio=f32(live)
    err=power=0.;max_db=0.;trim=10**(delta/20.)
    for baked,realtime in zip(actual,live_audio):
        ref_sample=realtime*trim;err+=(baked-ref_sample)**2;power+=ref_sample**2
        if abs(ref_sample)>.001:max_db=max(max_db,abs(20*math.log10(abs(baked/ref_sample))))
    assert max_db<.12,max_db
    info.update(editable_ride_max_deviation_db=max_db,editable_ride_relative_RMS_db=10*math.log10(max(err/power,1e-30)),
                manual_nodes=len(measured["manual"]),ride_nodes=len(measured["ride"]),peak_ceiling_verified_dbtp=blocked["after"]["truePeakDBTP"],
                reference_lufs=ref["targetLUFS"],reference_reached_lufs=ref["after"]["integratedLUFS"])
    # Reopen only source, original manifest and one retained proposal. Then damage a private copy.
    moved=evidence/"Moved project";moved.mkdir();shutil.copytree(proj/"Sources",moved/"Sources");shutil.copyfile(manual,moved/manual.name)
    folder=moved/receipt.parent.relative_to(proj);folder.parent.mkdir(parents=True);shutil.copytree(receipt.parent,folder)
    saved=moved/"Restored.undercut";cmd("--restore-clip-levels",moved/manual.name,2,"--receipt",folder/receipt.name,"--output",saved)
    again=moved/"Moved.wav";run("--render-project",saved,"--output",again);assert pcm(again)==pcm(album)
    damaged=read(folder/"Levels.json");damaged["proposedGain"]["trimDb"]-=2
    (folder/"Levels.json").write_text(json.dumps(damaged));bad=moved/"Invalid restore.undercut"
    run("--restore-clip-levels",moved/manual.name,"--track",1,"--clip",2,"--receipt",folder/"Levels.json","--output",bad,reject=True);assert not bad.exists()
    assert sha(master)==original_session and {p:sha(proj/p) for p in original_sources}==original_sources
    sr,frames,song=pcm(album);info.update(stereo_frames=frames,sample_rate=sr,mix_pcm_sha256=hashlib.sha256(song).hexdigest(),
        source_sha256=original_sources,restore_and_source_only_move_pcm_identical=True,altered_proposed_gain_rejected=True)
    (evidence/"Results.json").write_text(json.dumps(info,indent=2)+"\n");print(json.dumps(info,indent=2))


if __name__=="__main__":
    ap=argparse.ArgumentParser(description=__doc__)
    for name in ["app","companion","project","new_evidence"]:ap.add_argument(name,type=Path)
    a=ap.parse_args();proof(a.app.resolve(),a.companion.resolve(),a.project.resolve(),a.new_evidence.resolve())
