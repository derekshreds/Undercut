"""Verify Night Relay's recorded MIDI byte stream and recover it through Undercut's shipped CLI."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def source_events(path, capture):
    data=path.read_bytes()
    assert data[:8]==b"UNDCMCY1" and data[8:40].decode()==capture["id"]
    at=40; result=[]; end=0; packets=0
    while at<len(data):
        tag,count,end=struct.unpack_from("<IIq",data,at)
        assert tag==0x314b504d and count<=4096
        checksum=2166136261
        for b in data[at+4:at+16+11*count]:
            checksum=((checksum^b)*16777619)&0xffffffff
        for i in range(count):
            frame,status,a,b=struct.unpack_from("<qBBB",data,at+16+11*i)
            msg=bytes([status,a] if status>>4 in (12,13) else [status,a,b])
            result.append((frame,msg));assert 0<=frame<end
        got,footer=struct.unpack_from("<II",data,at+16+11*count)
        assert got==checksum and footer==0x444e454d
        at+=24+11*count;packets+=1
    assert at==len(data) and end==capture["frames"] and len(result)==capture["events"]
    return result,packets


def smf(path):
    data=path.read_bytes();assert data[:4]==b"MThd"
    n,fmt,tracks,division=struct.unpack_from(">IHHH",data,4)
    assert (fmt,tracks)==(0,1) and 0<division<32768
    at=8+n;assert data[at:at+4]==b"MTrk";length=struct.unpack_from(">I",data,at+4)[0]
    at+=8;stop=at+length;tick=0;second=0.;us=500000;running=0;channels=[];tempos=meters=0
    def vlq():
        nonlocal at
        value=0
        for _ in range(4):
            byte=data[at];at+=1;value=(value<<7)|(byte&127)
            if byte<128:return value
        raise ValueError("Invalid variable-length quantity")
    while at<stop:
        delta=vlq();tick+=delta;second+=delta*us/1e6/division
        status=data[at]
        if status>=128:at+=1
        else:status=running
        if status==255:
            kind=data[at];at+=1;k=vlq();payload=data[at:at+k];at+=k
            if kind==81:us=int.from_bytes(payload,"big");tempos+=1
            if kind==88:meters+=1
            running=0
        elif 128<=status<240:
            running=status;k=1 if status>>4 in (12,13) else 2
            channels.append((second,bytes([status])+data[at:at+k]));at+=k
        else:raise ValueError("Unexpected MIDI record")
    assert at==stop
    return channels,tempos,meters,division,second


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for arg in ("app","project","output"):parser.add_argument(arg,type=Path)
    args=parser.parse_args()
    app,original,out=(p.resolve() for p in (args.app,args.project,args.output))
    out.mkdir(parents=True,exist_ok=False)
    moved=out/"Relocated Night Relay";shutil.copytree(original,moved)
    capture_file=next((moved/"Sources/Recordings").glob("*.midcycle.json"))
    capture=json.loads(capture_file.read_text(encoding="utf-8-sig"))
    midi=capture_file.with_name(capture["midi"]);journal=midi.with_suffix(".midcycle.data")
    assert sha(midi)==capture["midiSha256"] and sha(journal)==capture["journalSha256"]
    raw,packets=source_events(journal,capture)
    events,tempos,meters,ppq,end=smf(midi)
    assert [m for _,m in raw]==[m for _,m in events[:len(raw)]]
    drift=max(abs(f/capture["sampleRate"]-t) for (f,_),(t,_) in zip(raw,events))
    assert drift<.001,"Standard MIDI time map differs from recorded sample positions"
    def call(*cmd):
        p=subprocess.run([app,*map(str,cmd)],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
        if p.returncode:raise RuntimeError(p.stdout)
        return p.stdout
    before=moved/"Before recording.undercut";restored=moved/"Verified recovery.undercut"
    call("--recover-midi-cycle",before,"--track",1,"--source",capture_file,"--output",restored)
    partial=moved/"Verified selection.undercut"
    call("--recover-midi-cycle",before,"--track",1,"--source",midi,"--first-pass",2,"--last-pass",3,"--output",partial)
    duplicate=moved/"Verified repeated recovery.undercut"
    call("--recover-midi-cycle",restored,"--track",1,"--source",midi,"--output",duplicate)
    def takes(f):
        j=json.loads(f.read_text(encoding="utf-8-sig"))
        folders=[c for c in j['tracks'][0]['clips'] if c.get('midiComp')]
        assert len(folders)==1
        return [t for t in folders[0]['midiComp']['takes'] if t.get('sourcePass',0)>0]
    complete=takes(restored);assert [t['sourcePass'] for t in complete]==[1,2,3,4]
    assert [t['sourcePass'] for t in takes(partial)]==[2,3]
    assert takes(duplicate)==complete and takes(moved/'Session.undercut')==complete
    audio=out/'Relocated recovery.wav';call("--render-project",restored,"--output",audio)
    original_audio=original/"Mixdowns/Night Relay.wav"
    # Read PCM bytes through FFmpeg so differing RIFF metadata is immaterial.
    def pcm(path):
        return subprocess.check_output(['ffmpeg','-v','error','-i',path,'-c:a','pcm_s24le','-f','s24le','-'])
    rendered,gold=pcm(audio),pcm(original_audio)
    assert rendered==gold and len(rendered)>6*48000
    result={'capture_frames':capture['frames'],'capture_seconds':capture['frames']/capture['sampleRate'],'raw_events':len(raw),
        'journal_packets':packets,'smf_ppq':ppq,'standard_tempo_events':tempos,'standard_meter_events':meters,
        'max_smf_timing_difference_ms':drift*1000,'smf_duration_seconds':end,'pass_counts':len(complete),
        'pass_coverage':[{'pass':t['sourcePass'],'start':t['start'],'length':t['length']} for t in complete],
        'sample_exact_recovery':True,'rendered_frames':len(gold)//6,'pcm24_sha256':hashlib.sha256(gold).hexdigest(),
        'partial_recovery_pass_numbers':[2,3],'repeated_recovery_idempotent':True,'app_sha256':sha(app),
        'original_hashes':{str(f.relative_to(original)):sha(f) for f in sorted(original.rglob('*')) if f.is_file()}}
    (out/'results.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps({k:v for k,v in result.items() if k!='original_hashes'},indent=2))
if __name__=='__main__':main()
