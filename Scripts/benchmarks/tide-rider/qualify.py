#!/usr/bin/env python3
"""Black-box validation of the packaged Tide Rider VST3 against physical K-weighted measurements."""
import argparse
from array import array
import csv
import hashlib
import json
import math
from pathlib import Path
import platform
import random
import re
import statistics
import subprocess
import tempfile

BASE={'Target level':-20,'Maximum boost':12,'Maximum cut':12,'Response time':100,'Activity threshold':-60,
      'Pause hold':300,'Ride amount':100,'Output trim':0}
def digest(p):
    h=hashlib.sha256()
    if p.is_dir():
        for f in sorted(f for f in p.rglob('*') if f.is_file()):h.update(f.relative_to(p).as_posix().encode()+b'\0');h.update(f.read_bytes())
    else:h.update(p.read_bytes())
    return h.hexdigest()

def put(path,signal):
    with path.open('wb') as f:signal.tofile(f)
def get(path):
    a=array('f');a.frombytes(path.read_bytes());return a

def fmt(hz,n):return ['-f','f32le','-ar',str(hz),'-ac',str(n)]
def command(*args):return subprocess.run(list(map(str,args)),check=True,capture_output=True,text=True)

def trace(path,hz,n):
    log=command('ffmpeg','-v','error',*fmt(hz,n),'-i',path,'-af','ebur128=metadata=1,ametadata=mode=print:key=lavfi.r128.M:file=-','-f','null','-').stdout
    times=[float(x)+.1 for x in re.findall(r'pts_time:([^\s]+)',log)]
    levels=[max(-120.691,float(x)) for x in re.findall(r'lavfi.r128.M=(\S+)',log)]
    if len(times)!=len(levels) or not levels:raise ValueError('No FFmpeg momentary LUFS metadata')
    return list(zip(times,levels))
def median(series,a,b):
    rows=[v for t,v in series if a<t<=b+.00001]
    return statistics.median(rows)
def gain(a,b,n,hz,start,end):
    lo=round(start*hz)*n;hi=round(end*hz)*n
    ea=sum(x*x for x in a[lo:hi]);eb=sum(x*x for x in b[lo:hi])
    return 10*math.log10(max(eb,1e-40)/max(ea,1e-40))
def source(hz,n,seconds,segments,f=997):
    result=array('f')
    for i in range(round(hz*seconds)):
        t=i/hz;amp=next(v for end,v in segments if t<end)
        sig=math.sin(2*math.pi*f*t)*amp;result.append(sig)
        if n==2:result.append(.72*sig)
    return result
def combine(main,bed,n,k):
    if not k:return main
    result=array('f')
    for i in range(len(main)//n):result.extend(main[n*i:n*i+n]);result.extend(bed[k*i:k*i+k])
    return result
def ff_levels(path):
    run=command('ffmpeg','-nostdin','-hide_banner','-nostats','-i',path,'-af','loudnorm=I=-20:TP=-1:LRA=11:print_format=json','-f','null','-')
    data,_=json.JSONDecoder().raw_decode(run.stderr[run.stderr.rfind('{'):]);return float(data['input_i']),float(data['input_tp'])
def music_pair(tmp,out,tracks):
    blind=out/'Blind';blind.mkdir();names=list(tracks);random.Random(160718).shuffle(names)
    waves={};levels={}
    for name,f in tracks.items():
        p=tmp/(name+'.wav');command('ffmpeg','-nostdin','-v','error','-y',*fmt(48000,2),'-i',f,'-c:a','pcm_f32le',p);waves[name]=p;levels[name]=ff_levels(p)
    target=min([-20.]+[lu-1.-peak for lu,peak in levels.values()]);key={}
    for letter,name in zip('AB',names):
        dst=blind/('Mallet level '+letter+'.wav');delta=target-levels[name][0]
        command('ffmpeg','-nostdin','-v','error','-y','-i',waves[name],'-map_metadata','-1','-af',f'volume={delta:.9f}dB','-c:a','pcm_s24le','-bitexact',dst)
        loud,peak=ff_levels(dst);key[letter]=dict(processor=name,constantGainDb=delta,inputLUFS=levels[name][0],outputLUFS=loud,outputDbTP=peak,sha256=digest(dst))
    if abs(key['A']['outputLUFS']-key['B']['outputLUFS'])>.1:raise ValueError('Listening match exceeded 0.1 LU')
    (out/'Listening key.json').write_text(json.dumps(key,indent=2)+'\n');return key

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for key in ['host','vst','original_mallets','output']:parser.add_argument(key,type=Path)
    args=parser.parse_args();host,vst,original,out=[x.resolve() for x in (args.host,args.vst,args.original_mallets,args.output)]
    out.mkdir(parents=True,exist_ok=True)
    if any(out.iterdir()):raise ValueError('Choose a fresh qualification folder')
    binary=digest(vst);records=[];steps=[];trial={}
    with tempfile.TemporaryDirectory(dir=out) as work:
        tmp=Path(work);scratch=tmp/'input.f32';printed=tmp/'output.f32';meter=tmp/'meter.f32'
        def render(name,main,n=2,hz=48000,bed=None,k=0,program=0,settings=None,events=None,blocks=None,recall=False,bypass=False):
            cfg=dict(rate=hz,main=n,bed=k,program=program,settings=settings or {},events=events or [],blocks=blocks or [19,255,64,127,512,31,96],recall=recall,bypass=bypass)
            fp=tmp/'config.json';fp.write_text(json.dumps(cfg));put(scratch,combine(main,bed,n,k))
            r=command(host,vst,fp,scratch,printed);v=get(printed)
            if len(main)!=len(v):raise ValueError(name+' output length')
            records.append(dict(name=name,config=cfg,hostReadback=r.stdout.strip(),frames=len(v)//n))
            return v
        def levels(signal,hz,n):put(meter,signal);return trace(meter,hz,n)
        for hz in (44100,48000,96000,192000):
            for n in (1,2):
                signal=source(hz,n,1.1,[(1.2,.08)],997);a=render('Unity meter',signal,n,hz,program=5)
                b=render('Host bypass',signal,n,hz,program=3,bypass=True)
                if a!=signal or b!=signal:raise ValueError(f'{hz}/{n} neutral or host bypass altered samples')
            # Calibrate K weighting independently at LF, 1 kHz, and high-frequency shelf.
            for f in (63,997,8000):
                signal=source(hz,2,1.8,[(2.,.065)],f)
                in_l=median(levels(signal,hz,2),1.3,1.8)
                output=render('Steady K-weighting '+str(f),signal,2,hz,settings={**BASE,'Maximum boost':24,'Maximum cut':24})
                actual=median(levels(output,hz,2),1.3,1.8)
                row=dict(rate=hz,frequency=f,programmeChannels=2,inputLUFS=in_l,expectedGainDb=-20-in_l,measuredGainDb=gain(signal,output,2,hz,1.3,1.8),outputLUFS=actual)
                steps.append(row)
                if abs(actual+20)>.13:raise ValueError(f'K weighting disagrees with FFmpeg: {row}')
        hz=48000;duration=12;levels_db=(-38.,-26.,-14.,-4.)
        unscaled=source(hz,2,1.,[(2.,.1)]);cal=median(levels(unscaled,hz,2),.5,1.)
        amps=[.1*10**((v-cal)/20) for v in levels_db]
        signal=source(hz,2,duration,list(zip((3.,6.,9.,12.1),amps)));output=render('Capped fixed target steps',signal,settings=BASE)
        before=levels(signal,hz,2);after=levels(output,hz,2);stepRows=[]
        for i in range(4):
            a=3*i+2.1;b=3*i+3.;observed=median(after,a,b);initial=median(before,a,b)
            desired=max(-12.,min(12.,-20-initial));change=gain(signal,output,2,hz,a,b)
            stepRows.append(dict(initialLUFS=initial,outLUFS=observed,requestedGainDb=desired,measuredGainDb=change,errorDb=change-desired))
            if abs(change-desired)>.13:raise ValueError('Gain cap/target failed '+str(stepRows[-1]))
        trial['fixedSteps']=stepRows
        # Measure real trajectories after a quiet -> loud -> quiet level step. Target detection
        # and gain smoothing both contribute, so these are whole-processor settling times.
        transient=source(hz,2,9.,[(3.,amps[0]),(6.,amps[3]),(9.1,amps[0])])
        matchedPrefix=source(hz,2,3.,[(4.,amps[0])])
        stepConfig={**BASE,'Response time':450}
        changed=render('Causal two-way response',transient,settings=stepConfig)
        prefix=render('Unchanged prefix control',matchedPrefix,settings=stepConfig)
        if changed[:len(prefix)]!=prefix:raise ValueError('A later source step altered earlier output samples')
        envelope=[]
        for j in range(900):
            begin=j*.01;envelope.append(gain(transient,changed,2,hz,begin,begin+.01))
        measuredTimes=[]
        for onset,target in [(3.,-12.),(6.,12.)]:
            beforeGain=envelope[int(onset*100)-1]
            row={'stepSeconds':onset,'beforeGainDb':beforeGain,'targetGainDb':target}
            for percent in (63,95):
                threshold=beforeGain+(target-beforeGain)*percent/100
                index=next(j for j in range(int(onset*100),min(900,int((onset+3)*100))) if (envelope[j]-threshold)*(target-beforeGain)>=0)
                row['timeTo'+str(percent)+'PercentMs']=(index-int(onset*100)+.5)*10
            measuredTimes.append(row)
        trial['stepResponse']=dict(prefixBitIdentical=True,responseMs=450,rows=measuredTimes)
        # Actual independent bus widths, including stereo main + mono key and mono main + stereo key.
        bedRows=[]
        for n,k in ((1,1),(1,2),(2,1),(2,2)):
            mainSignal=source(hz,n,9.,[(10.,.025)],631)
            bedSignal=source(hz,k,9.,[(3.,.08),(6.,.14),(9.1,0.)],239)
            setting={**BASE,'Target source':1,'Level above bed':3,'Target level':-27,'Maximum boost':24}
            outAudio=render('Relative key layout',mainSignal,n,hz,bedSignal,k,settings=setting)
            bedLevels=levels(bedSignal,hz,k);read=levels(outAudio,hz,n)
            for i in range(3):
                lo=i*3+2.1;hi=i*3+3.;music=median(bedLevels,lo,hi);expected=-27 if i==2 else music+3.
                actual=median(read,lo,hi)
                bedRows.append(dict(main=n,key=k,bedLUFS=music,expectedLUFS=expected,measuredLUFS=actual,usingFallback=i==2))
                if abs(expected-actual)>.16:raise ValueError('Auxiliary/fallback target '+str(bedRows[-1]))
            silent=array('f',[0.])*len(mainSignal)
            if any(render('Key must not leak',silent,n,hz,bedSignal,k,settings=setting)):raise ValueError('Bed leaked into program')
            fixed=render('Disconnected relative bus',mainSignal,n,hz,settings=setting)
            if abs(median(levels(fixed,hz,n),8.1,9.)+27.)>.13:raise ValueError('Missing-key fallback failed')
        trial['musicBed']=bedRows
        quiet=source(hz,2,5.5,[(2.,.021),(4.9,.00011),(6.,.021)])
        quietOut=render('Pause hold and recovery',quiet,settings={**BASE,'Pause hold':600,'Response time':150})
        qrows=[gain(quiet,quietOut,2,hz,a,b) for a,b in ((1.70,1.95),(2.16,2.45),(4.37,4.69))]
        if qrows[0]<8 or abs(qrows[0]-qrows[1])>.8 or abs(qrows[2])>.08:raise ValueError('Quiet segment was amplified indefinitely '+str(qrows))
        trial['quietGainDb']={'beforePause':qrows[0],'duringHold':qrows[1],'afterHold':qrows[2]}
        events=[{'frame':t,'settings':{'Target level':v,'Response time':w}} for t,v,w in [(0,-20,200),(13211,-26,143),(51963,-15,411),(87911,-23,225),(198133,-31,800)]]
        a=render('Fixed block automation',signal,settings=BASE,events=events,blocks=[128]);b=render('Irregular block automation',signal,settings=BASE,events=events)
        trial['segmentationMaxFS']=max(abs(x-y) for x,y in zip(a,b));trial['segmentationExact']=a==b
        if a!=b:raise ValueError('Host block boundaries changed the ride')
        settings={**BASE,'Target level':-21.3,'Maximum boost':8.3,'Maximum cut':13.1,'Response time':433.,'Pause hold':630,'Ride amount':72.3,'Output trim':-1.7}
        a=render('Working settings',signal,settings=settings);b=render('Restored opaque settings',signal,settings=settings,recall=True)
        trial['stateMaxFS']=max(abs(x-y) for x,y in zip(a,b))
        if trial['stateMaxFS']>1e-6:raise ValueError('VST3 state recall changed the ride')
        raw=tmp/'original.f32';command('ffmpeg','-nostdin','-v','error','-y','-i',original,'-t','18','-ar','48000','-ac','2','-f','f32le',raw)
        music=get(raw)
        # A common, deterministic performance edit introduces phrase differences and a low-level gap.
        for i in range(len(music)//2):
            t=i/hz;db=-5. if t<4 else 4. if t<8 else -42. if t<9.5 else -8. if t<14 else 1.;g=10**(db/20)
            music[i*2]*=g;music[i*2+1]*=g
        put(raw,music)
        musicSettings={**BASE,'Response time':700,'Maximum boost':9.5,'Maximum cut':12,'Activity threshold':-50,'Pause hold':350}
        rider=render('Musical mallet calibration',music,settings=musicSettings)
        dyna=tmp/'dyna.f32';filt='dynaudnorm=f=200:g=7:p=0.90:m=3:r=0.1:n=1'
        command('ffmpeg','-nostdin','-v','error','-y',*fmt(hz,2),'-i',raw,'-af',filt,*fmt(hz,2),dyna)
        norm=get(dyna)
        if len(norm)!=len(music):raise ValueError('Independent program length mismatch')
        result=tmp/'rider.f32';put(result,rider);programme=[]
        for name,data in [('Input',music),('Tide Rider',rider),('FFmpeg dynaudnorm',norm)]:
            momentary=levels(data,hz,2)
            for section,lo,hi in [('Opening',1.1,3.7),('Strong',4.8,7.8),('Quiet gap',8.7,9.4),('Soft',10.1,13.8),('Closing',15.,17.8)]:
                programme.append(dict(processor=name,section=section,start=lo,end=hi,momentaryLUFS=median(momentary,lo,hi),relativeGainDb=gain(music,data,2,hz,lo,hi)))
        key=music_pair(tmp,out,{'Tide Rider':result,'FFmpeg dynaudnorm':dyna})
        trial['musicReference']=dict(ffmpegFilter=filt,form='18 s stereo, phrase gains −5/+4/−42/−8/+1 dB at 0/4/8/9.5/14 s, same source on both',frames=len(music)//2,rows=programme)
    if digest(vst)!=binary:raise ValueError('VST3 changed during validation')
    trial.update(bundleSHA256=binary,hostSHA256=digest(host),sourceSHA256=digest(original),platform=platform.platform(),model=records[0]['hostReadback'].splitlines()[0],ffmpeg=subprocess.check_output(['ffmpeg','-version'],text=True).splitlines()[0],maximumOutputTargetErrorLU=max(abs(r['outputLUFS']+20) for r in steps),renders=len(records))
    (out/'Receipt.json').write_text(json.dumps(trial,indent=2)+'\n');(out/'Host settings.json').write_text(json.dumps(records,indent=2)+'\n')
    for file,table in [('K-weighted levels.csv',steps),('Music bed.csv',bedRows),('Musical sections.csv',programme)]:
        with (out/file).open('w') as f:w=csv.DictWriter(f,table[0]);w.writeheader();w.writerows(table)
    text=['# Tide Rider external qualification','',
        f"The installed VST3 rendered {len(records)} stereo/mono test cases. FFmpeg’s independent EBU R128 momentary meter measured the captured audio after the response settled. At 63 Hz, 997 Hz and 8 kHz across 44.1, 48, 96 and 192 kHz, the largest output deviation from −20 LUFS was {trial['maximumOutputTargetErrorLU']:.3f} LU.",'',
        '| Input (LUFS) | Requested bounded gain (dB) | Measured gain (dB) | Output (LUFS) |','|---:|---:|---:|---:|']
    for row in stepRows:text.append(f"| {row['initialLUFS']:.2f} | {row['requestedGainDb']:+.2f} | {row['measuredGainDb']:+.2f} | {row['outLUFS']:.2f} |")
    text+=['',f"With a connected bed, all four combinations of mono/stereo program and key followed the measured bed level plus 3 LU. The worst deviation was {max(abs(r['expectedLUFS']-r['measuredLUFS']) for r in bedRows):.3f} LU. A silent or disconnected bed recalled the −27 LUFS fixed target; the key alone produced digital silence on the output.",'',
        f"The gated quiet fixture held {qrows[1]:.2f} dB through the initial pause and recovered to {qrows[2]:.3f} dB late in the quiet passage. Output was sample-identical across regular/irregular block sizes with the same absolute automation frames. Maximum opaque-state recall difference was {trial['stateMaxFS']:.3g} FS.",'',
        '## Listen','',
        f"Both blind files contain the same 18 seconds of original Porcelain Room mallets with the documented phrase-gain edits. Tide Rider used a −20 LUFS fixed target, +9.5/−12 dB movement limits, 700 ms response and a 350 ms pause hold. FFmpeg dynaudnorm used 200 ms RMS frames, a seven-frame Gaussian neighbourhood and maximum 3× boost. These are different detector and timing laws. After one constant gain per file the pair measured {key['A']['outputLUFS']:.2f}/{key['B']['outputLUFS']:.2f} LUFS.",'',
        '| Section | Input M (LUFS) | Tide Rider M | FFmpeg M |','|---|---:|---:|---:|']
    for section in ['Opening','Strong','Quiet gap','Soft','Closing']:
        vals=[r['momentaryLUFS'] for r in programme if r['section']==section];text.append('| '+section+' | '+' | '.join(f'{v:.2f}' for v in vals)+' |')
    text+=['', '## Response time', '',
           'For a separate quiet-to-loud-to-quiet test at a 450 ms response setting, the whole-process gain cut crossed 63% of its final change after '+f"{measuredTimes[0]['timeTo63PercentMs']:.0f} ms and the rising gain crossed after {measuredTimes[1]['timeTo63PercentMs']:.0f} ms. "+'These estimates include the loudness detector and use 10 ms gain windows. The common audio before the first input step was bit-identical in both runs.']
    (out/'Comparison.md').write_text('\n'.join(text)+'\n');print(f"{len(records)} external DSP cases, independent EBU metering and an 18-second matched pair passed.")
if __name__=='__main__':main()
