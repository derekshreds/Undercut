"""Verify the Elastic edit's conductor, marker positions, pitches and sample-aligned exports."""
import argparse
import array
import bisect
import csv
import hashlib
import json
import math
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import tempfile
import wave


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def pcm(path):
    with wave.open(str(path)) as f:
        assert (f.getframerate(),f.getnchannels(),f.getsampwidth())==(48000,2,3), path
        return f.readframes(f.getnframes())


def samples(raw):
    padded=bytearray(len(raw)//3*4)
    for i in range(3): padded[i+1::4]=raw[i::3]
    result=array.array('i');result.frombytes(padded)
    if sys.byteorder!='little':result.byteswap()
    return result


def elapsed(beat):
    # Independently integrate the published six tempo sections of the edit.
    knots=[(0.,106.,False),(6.,106.,True),(16.,122.,False),(21.,122.,True),(30.,92.,False),(33.,100.,False)]
    total=0.
    for i,(start,bpm,ramp) in enumerate(knots):
        if beat<=start:break
        end=knots[i+1][0] if i+1<len(knots) else beat
        span=min(end,beat)-start
        slope=(knots[i+1][1]-bpm)/(end-start) if ramp else 0.
        total+=60*math.log1p(span*slope/bpm)/slope if slope else span*60/bpm
    return total


source_beats=[0.,6.,12.,12.75,13.75,15.25,18.,24.,36.]
target_beats=[0.,6.,12.,12.625,13.875,15.33,18.,24.,36.]


def target_time(source_seconds):
    beat=source_seconds*92/60
    j=min(len(source_beats)-2,max(0,bisect.bisect_right(source_beats,beat)-1))
    f=(beat-source_beats[j])/(source_beats[j+1]-source_beats[j])
    return elapsed(target_beats[j]+f*(target_beats[j+1]-target_beats[j]))


def attack(signal, expected):
    # Positive changes in the short-time stereo envelope locate a mallet's onset.
    start=max(0,round((expected-.055)*48000));stop=min(len(signal)//2-48,round((expected+.065)*48000))
    prev=0.;env=[];coordinates=[]
    for pos in range(start,stop,48):
        energy=math.sqrt(sum((v/(1<<31))**2 for v in signal[2*pos:2*(pos+48)])/96)
        env.append(max(0.,energy-prev));prev=energy;coordinates.append((pos+24)/48000.)
    if len(env)<4:return expected
    # Ignore the first derivative at the left boundary, which may contain a preceding note's decay.
    if start>0:env[0]=0.
    peak=max(env);weights=[max(0.,v-.10*peak)**2 for v in env]
    return sum(t*w for t,w in zip(coordinates,weights))/sum(weights) if sum(weights)>0 else expected


def estimate(signal, start_time, end_time, nominal):
    first=max(0,round(start_time*48000));n=min(round((end_time-start_time)*48000),len(signal)//2-first)
    assert n>=1800
    # Frequency comes from phase advance between two Hann windows. Each window
    # demodulates only the selected partial; other notes and the other channel remain in the audio.
    hop=min(1000,n//3);width=n-hop
    def projection(offset):
        delta=2*math.pi*nominal/48000.;angle=2*math.pi/width
        rot=complex(math.cos(delta),-math.sin(delta));wrot=complex(math.cos(angle),math.sin(angle))
        phase=window=complex(1.);value=0j
        for k in range(width):
            value+=.5*(1-window.real)*signal[2*(first+offset+k)]*phase
            phase*=rot;window*=wrot
        return value
    a,b=projection(0),projection(hop)
    assert abs(a)>1e-8 and abs(b)>1e-8
    pair=b*a.conjugate()*complex(math.cos(2*math.pi*nominal*hop/48000.),-math.sin(2*math.pi*nominal*hop/48000.))
    return nominal+math.atan2(pair.imag,pair.real)*48000/(2*math.pi*hop)


def sha(data):return hashlib.sha256(data).hexdigest()


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for n in ['app','project','output']:p.add_argument(n,type=Path)
    args=p.parse_args();app,root,out=(x.resolve() for x in [args.app,args.project,args.output]);out.mkdir(parents=True,exist_ok=False)
    manifest=root/'Session.undercut';s=read(manifest);original=manifest.read_bytes()
    assert s['version']==10 and s['bpm']==106 and s['name']=='Porcelain Room - Elastic edit'
    key='Porcelain Room - Elastic edit'
    def run(*flags):subprocess.run([str(app),*[str(f) for f in flags]],check=True)
    def render(scene,name,*flags):
        path=out/(name+'.wav');run('--render-project',scene,'--output',path,*flags);return pcm(path)
    source_files={f.relative_to(root).as_posix():sha(f.read_bytes()) for f in (root/'Sources').rglob('*') if f.is_file()}
    transposed=render(manifest,'Mallets - new key','--stem',1)
    stretched=render(root/'Follow tempo - original key.undercut','Mallets - original key','--stem',1)
    straight=render(root/'Recorded timing.undercut','Mallets - recorded performance','--stem',1)
    natural=render(root/'Free running in new tempo.undercut','Mallets - free running','--stem',1)
    same_tail=round(s['exportTailSeconds']*48000)
    assert len(transposed)//6==len(stretched)//6==round(48000*elapsed(36))+same_tail
    loop=render(manifest,'Mallets - loop','--stem',1,'--loop-range','--tail-seconds',0)
    first,last=[round(elapsed(q)*48000) for q in (12,24)]
    assert loop==transposed[first*6:last*6],'Loop was not sample-aligned with the continuous print'
    mix=pcm(root/'Mixdowns'/(key+'.wav'));assert len(mix)==len(transposed)
    report={'rate':48000,'mix_frames':len(mix)//6,'loop_frames':len(loop)//6,'loop_matches_full_stem':True,'mix_pcm_sha256':sha(mix),'mallet_pcm_sha256':sha(transposed)}
    attacks=read(root/'Sources/References/Strike log.json')
    note_rows=[]
    old=samples(straight);kept=samples(stretched);shifted=samples(transposed)
    for i,hit in enumerate(attacks):
        src=hit['frame']/48000.;target=target_time(src);nominal=440*2**((hit['midi']-69)/12.)
        next_target=target_time(attacks[i+1]['frame']/48000.) if i+1<len(attacks) else elapsed(36)
        source_attack=attack(old,src);expected_attack=target_time(source_attack)
        window=min(.18,next_target-target-.11)
        if window<.065:continue
        row={'source_frame':hit['frame'],'target_seconds':target,'note':hit['midi']}
        for name,signal,factor in [('follow',kept,1.),('transpose',shifted,2**(.25))]:
            measured=estimate(signal,target+.09,target+.09+window,nominal*factor)
            onset=attack(signal,target)
            row[name+'_cents']=1200*math.log2(measured/(nominal*factor))
            row[name+'_onset_ms']=(onset-expected_attack)*1000
        note_rows.append(row)
    assert len(note_rows)>=30
    for stat in ['follow_cents','transpose_cents','follow_onset_ms','transpose_onset_ms']:
        values=sorted(abs(r[stat]) for r in note_rows)
        report[stat]={'median_absolute':statistics.median(values),'p95_absolute':values[math.ceil(.95*len(values))-1],'maximum_absolute':max(values)}
    report['counted_strikes']=len(note_rows)
    with (out/'Strike measurements.csv').open('w',newline='') as f:
        w=csv.DictWriter(f,fieldnames=list(note_rows[0]));w.writeheader();w.writerows(note_rows)
    with tempfile.TemporaryDirectory() as temp:
        fresh=Path(temp)/'Collected source-only copy';shutil.copytree(root,fresh,ignore=shutil.ignore_patterns('Cache','Stems','Mixdowns','Comparisons','Versions'))
        assert not (fresh/'Cache').exists()
        before=render(fresh/'Session.undercut','Relocated cold render','--stem',1)
        assert before==transposed,'The source-only relocated session did not reconstruct identical PCM'
        merged=read(fresh/'Session.undercut')
        full=merged['tracks'][0]['clips'][0].copy();full['length']=36.;merged['tracks'][0]['clips']=[full]
        uncut=fresh/'Unsplit.undercut';uncut.write_text(json.dumps(merged),encoding='utf-8')
        assert render(uncut,'Continuous parent','--stem',1)==before,'Audio changed at a non-destructive split'
        warp=out/'Editable warp.json';run('--describe-warp',fresh/'Session.undercut','--track',1,'--clip',2,'--output',warp)
        decoded=read(warp)
        assert decoded['pitchSemitones']==3 and decoded['enabled'] and decoded['durationBeats']==12 and len(decoded['markers'])>=4
        replay=fresh/'Imported anchors.undercut';run('--warp-clip',fresh/'Session.undercut','--track',1,'--clip',2,'--markers',warp,'--output',replay)
        assert render(replay,'Reimported visible anchors','--stem',1)==before,'Visible anchor reimport changed the source'
        reset=fresh/'Unpitched head.undercut';run('--warp-clip',fresh/'Session.undercut','--track',1,'--clip',2,'--transpose',0,'--output',reset)
        assert read(reset)['tracks'][0]['clips'][1]['elastic'].get('pitchSemitones',0)==0
        report['relocation_split_marker_reimport_pcm_identical']=True
        report['cold_cache_wav_bytes']=sum(x.stat().st_size for x in (fresh/'Cache').rglob('*.wav'))
    assert manifest.read_bytes()==original and source_files=={f.relative_to(root).as_posix():sha(f.read_bytes()) for f in (root/'Sources').rglob('*') if f.is_file()}
    report['source_files_sha256']=source_files
    text=json.dumps(report,indent=2)+'\n';(out/'Summary.json').write_text(text,encoding='utf-8');print(text,flush=True)
    assert report['follow_cents']['median_absolute']<3 and report['transpose_cents']['median_absolute']<3
    assert report['follow_onset_ms']['median_absolute']<18 and report['transpose_onset_ms']['median_absolute']<18


if __name__=='__main__':main()
