#!/usr/bin/env python3
"""Measure the real Parallax VST3 against FFmpeg and independent M/S and crossover transfer references."""
import argparse
import cmath
import csv
import hashlib
import json
import math
import platform
import random
import re
import subprocess
import tempfile
from array import array
from pathlib import Path

NAMES=('Low','Low mid','High mid','Air')
RATE=48000
FREQUENCIES=(46.875,351.5625,1875.,11250.)
def get(f):
    out=array('f')
    out.frombytes(f.read_bytes())
    return out
def put(path,a):
    with path.open('wb') as stream:a.tofile(stream)
def sha(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def digest(path):
    h=hashlib.sha256()
    for f in sorted(p for p in path.rglob('*') if p.is_file()):h.update(f.relative_to(path).as_posix().encode()+b'\0');h.update(f.read_bytes())
    return h.hexdigest()
def db(x):return 20*math.log10(max(x,1e-15))
def rms(a):return math.sqrt(sum(x*x for x in a)/len(a))
def tone(a,channel,hz,begin=6000,count=32768):
    osc=1.+0j;step=cmath.exp(-2j*math.pi*hz/RATE);val=0j
    for t in range(count):
        val+=osc*a[(t+begin)*2+channel]*(.5-.5*math.cos(2*math.pi*t/(count-1)));osc*=step
    return abs(val)*4/(count-1)
def error(a,b):
    if len(a)!=len(b):raise ValueError('Length mismatch')
    return max(abs(x-y) for x,y in zip(a,b))
def field(key,val):return {name+' '+key:val for name in NAMES}
def main():
    ap=argparse.ArgumentParser(description=__doc__)
    for key in ['host','vst','music','output']:ap.add_argument(key,type=Path)
    args=ap.parse_args();host=args.host.resolve();vst=args.vst.resolve();music=args.music.resolve();out=args.output.resolve()
    out.mkdir(parents=True,exist_ok=True)
    if any(out.iterdir()):raise ValueError('Use a new output directory')
    checksum=digest(vst);summaries={};logs=[]
    with tempfile.TemporaryDirectory(dir=out) as scratch:
        tmp=Path(scratch)
        def render(tag,source,settings=None,rate=RATE,program=0,mono=False,events=None,bypass=False,blocks=None,recall=False):
            config=dict(rate=rate,program=program,settings=settings or {},blocks=blocks or [17,64,191,511,32,128],monoInput=mono,bypass=bypass,events=events or [],recall=recall)
            cj=tmp/'config.json';cj.write_text(json.dumps(config));put(tmp/'in.f32',source)
            r=subprocess.run([host,vst,cj,tmp/'in.f32',tmp/'out.f32'],capture_output=True,text=True)
            if r.returncode:raise RuntimeError(tag+' '+r.stdout+' '+r.stderr)
            m=re.search(r'input=(\d+) latency=(\d+) output=(\d+)',r.stdout)
            if not m:raise ValueError('Missing actual latency report')
            frames,delay,total=map(int,m.groups());assert frames*2==len(source) and delay==(2048 if rate<=48000 else 4096 if rate<=96000 else 8192) and total==frames+delay
            full=get(tmp/'out.f32');assert len(full)==2*total
            logs.append(dict(case=tag,config=config,latencyFrames=delay,report=r.stdout.strip()))
            return full[2*delay:],full[:2*delay]
        random_source=random.Random(140301)
        neutral={}
        for rate in (44100,48000,96000,192000):
            source=array('f',(random_source.uniform(-.88,.88) for _ in range(2*(rate//3))))
            value,lead=render('neutral '+str(rate),source,rate=rate)
            bypassed,pre=render('host bypass '+str(rate),source,rate=rate,program=6,bypass=True)
            neutral[rate]=dict(unityBitIdentical=source.tobytes()==value.tobytes(),bypassBitIdentical=source.tobytes()==bypassed.tobytes(),silentInitialLatency=max(map(abs,lead+pre))==0)
            if not all(neutral[rate].values()):raise RuntimeError('Neutral/bypass failed '+str(neutral[rate]))
        summaries['rates']=neutral
        high_rate={}
        for rate in (176400,192000):
            broad=array('f',(random_source.uniform(-.35,.35) for _ in range(2*(rate//2))))
            imaged,_=render('High-rate spectral matrix '+str(rate),broad,field('width',-170),rate=rate,blocks=[32,49,17,255,511])
            max_error=0.
            for i in range(0,len(broad),2):
                mid=(broad[i]+broad[i+1])*.5;side=(broad[i]-broad[i+1])*(-.85)
                max_error=max(max_error,abs(imaged[i]-mid-side),abs(imaged[i+1]-mid+side))
            if max_error>2e-6:raise ValueError('High-rate scheduled transform lost phase or normalization')
            high_rate[rate]=max_error
        summaries['highRateSignedMatrixMaxFS']=high_rate

        subprocess.run(['ffmpeg','-v','error','-y','-i',music,'-af','atrim=start_sample=144000:end_sample=528000','-ac','2','-ar','48000','-f','f32le',tmp/'music.f32'],check=True)
        material=get(tmp/'music.f32');assert len(material)==8*RATE*2
        music_results={}
        for width in (-100,0,65,100,145,200):
            result,_=render('Tidal width '+str(width),material,field('width',width))
            subprocess.run(['ffmpeg','-v','error','-y','-f','f32le','-ar','48000','-ac','2','-i',tmp/'music.f32','-af',f'extrastereo=m={width/100}:c=0','-f','f32le',tmp/'reference.f32'],check=True)
            ref=get(tmp/'reference.f32');res=error(result,ref)
            fold=max(abs((result[i]+result[i+1]-material[i]-material[i+1])*.5) for i in range(0,len(result),2))
            music_results[width]=dict(maxDifferenceFS=res,maxMonoFoldErrorFS=fold,frames=len(result)//2)
            if res>2e-6 or fold>3e-7:raise ValueError('Uniform stereo width disagrees with independent reference')
        summaries['musicExtrastereo']=music_results
        # Four simultaneous isolated components make leakage at nonselected frequencies measurable.
        anti=array('f');centre=array('f')
        for i in range(RATE):
            n=.085*sum(math.sin(2*math.pi*f*i/RATE) for f in FREQUENCIES)
            anti.extend((n,-n));centre.extend((n,n))
        measured=[];weights={}
        for i,f in enumerate(FREQUENCIES):
            lo=[1/(1+(f/hz)**4) for hz in (140.,850.,4200.)]
            weights[f]=(lo[0],lo[1]-lo[0],lo[2]-lo[1],1-lo[2])
        ref=[tone(anti,0,f) for f in FREQUENCIES]
        for b,band in enumerate(NAMES):
            narrow,_=render('Narrow '+band,anti,{band+' width':0})
            solo,_=render('Solo '+band,anti,{band+' solo':1})
            recover,_=render('Recover '+band,anti,{band+' width':0,band+' signed side recovery':100})
            mid=array('f')
            for i in range(0,len(recover),2):v=.5*(recover[i]+recover[i+1]);mid.extend((v,v))
            for k,f in enumerate(FREQUENCIES):
                expected=weights[f][b];a=tone(narrow,0,f)/ref[k];s=tone(solo,0,f)/ref[k];rec=tone(mid,0,f)/ref[k]
                measured.append(dict(band=band,hz=f,predictedWeight=expected,soloGain=s,narrowSideGain=a,recoveredMidGain=rec,requestedBand=k==b))
                if abs(s-expected)>.045 or abs(rec-s)>2e-5 or abs(1-s-a)>2e-5:raise ValueError('Per-band transfer error')
        with (out/'Band transfer.csv').open('w') as file:
            w=csv.DictWriter(file,measured[0]);w.writeheader();w.writerows(measured)
        summaries['minSelectedBandAttenuationDb']=-max(db(row['narrowSideGain']) for row in measured if row['requestedBand'])
        summaries['maxBandWeightError']=max(abs(d['soloGain']-d['predictedWeight']) for d in measured)
        polarity={}
        for amount in (-100,0,100):
            signal,_=render('Polarity recovery '+str(amount),anti,{**field('width',0),**field('signed side recovery',amount)})
            peak=max(abs(signal[i]-anti[(i//2)*2]*amount/100) for i in range(len(signal)))
            if peak>2e-6:raise ValueError('Signed low-correlation recovery')
            polarity[amount]=peak
        summaries['signedRecoveryMaxFS']=polarity
        settings=field('generated side',75);gen,_=render('Generate side from mono',centre,settings,mono=True)
        fold=max(abs((gen[i]+gen[i+1])*.5-centre[i]) for i in range(0,len(gen),2))
        side=array('f',((gen[i]-gen[i+1])*.5 for i in range(0,len(gen),2)));sideRms=rms(side)
        # Monitor choices are native VST3 normalized values. Generated side is auditioned as dual mono.
        output,_=render('Generated side monitor',centre,{**settings,'Monitor':2},mono=True)
        errorGen=max(abs(output[i]-side[i//2]) for i in range(len(output)))
        if fold>3e-7 or sideRms<.04 or errorGen>2e-6:raise ValueError('Mono generation/audition')
        summaries['monoGenerator']=dict(monoFoldErrorFS=fold,actualSideRmsFS=sideRms,auditionErrorFS=errorGen)
        events=[dict(frame=f,settings={'Crossover 1':50+(i%2)*1280,'Crossover 2':200+(i%3)*930,'Crossover 3':950+i*550,'Low width':20-i*10,'Air pan':i*7-20,'High mid generated side':i*9}) for i,f in enumerate((0,601,1973,4319,9921,17213,29512,36500))]
        regular,_=render('Automated regular',anti,events=events,blocks=[128])
        variable,_=render('Automated irregular',anti,events=events)
        if regular!=variable:raise ValueError('Host block segmentation changed an automated render')
        neutralEvents=[dict(frame=e['frame'],settings={k:v for k,v in e['settings'].items() if k.startswith('Crossover')}) for e in events]
        swept,_=render('Neutral crossover automation',anti,events=neutralEvents)
        if swept!=anti:raise ValueError('Neutral crossover automation changed source')
        fixed={'Low width':17,'Low signed side recovery':44,'Low mid pan':-22,'High mid generated side':35,'Air width':124,'Output trim':-2.3}
        wet,_=render('Working field',material,fixed)
        recalled,_=render('Reloaded working field',material,fixed,recall=True)
        delta,_=render('Difference signal',material,{**fixed,'Monitor':3})
        residual=max(abs((a-b)-c) for a,b,c in zip(wet,material,delta))
        if wet!=recalled or residual>2e-6:raise ValueError(f'State recall max {error(wet,recalled)}, difference tap error {residual}')
        summaries['automation']=dict(variableBlockBitIdentical=True,neutralSweepBitIdentical=True,opaqueStateBitIdentical=True,differenceMonitorErrorFS=residual)
    if checksum!=digest(vst):raise ValueError('VST3 package changed while running')
    summaries.update(bundleSHA256=checksum,version=logs[0]['report'].splitlines()[0],hostSHA256=sha(host),actualMusic=music.name,musicSHA256=sha(music),
                     musicSelectionFrames=[144000,528000],platform=platform.platform(),ffmpeg=subprocess.check_output(['ffmpeg','-version'],text=True).splitlines()[0])
    (out/'results.json').write_text(json.dumps(summaries,indent=2)+'\n');(out/'host-receipts.json').write_text(json.dumps(logs,indent=2)+'\n')
    text=['# Parallax stereo image calibration','',f"A real external VST3 host latency-aligned each 48 kHz output to eight seconds of {music.name}. FFmpeg extrastereo used the same uniform Side multiplier and float output with clipping disabled.",'','| Width | Maximum sample difference (FS) | Maximum mono-fold difference (FS) |','|---:|---:|---:|']
    for w,m in music_results.items():text.append(f"| {w}% | {m['maxDifferenceFS']:.3g} | {m['maxMonoFoldErrorFS']:.3g} |")
    text+=['',f"With four simultaneous anti-phase tones at 46.875, 351.5625, 1,875 and 11,250 Hz, narrowing only the associated band attenuated its Side by at least {summaries['minSelectedBandAttenuationDb']:.2f} dB. The largest absolute solo-band gain difference from the analytic crossover weights was {summaries['maxBandWeightError']:.5f}. The finite analysis window accounts for small frequency offsets from the ideal bin-center curve. Band transfer.csv records all 16 combinations, including unintended-band leakage.",'',
           f"At mono width, signed recovery reconstructed the left channel at +100% and the right at −100%, or canceled the anti-phase input at zero. The greatest error across those three cases was {max(polarity.values()):.2g} FS. Generated stereo Side reached {sideRms:.4f} RMS on the mono fixture, while its original fold changed by at most {fold:.2g} FS.",'',
           'Neutral program and compensated host bypass retained every input sample at 44.1, 48, 96 and 192 kHz. Crossover automation in neutral retained every sample. Macro and crossover edits produced identical output for regular and irregular callback sizes when the host supplied changes at the same absolute sample. The opaque working-program recall matched its reference byte-for-byte.']
    (out/'Comparison.md').write_text('\n'.join(text)+'\n');print(f"{len(logs)} external renders passed, six FFmpeg comparisons and full per-band transfer: {out}")
if __name__=='__main__':main()
