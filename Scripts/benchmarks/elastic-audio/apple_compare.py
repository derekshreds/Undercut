#!/usr/bin/env python3
"""Replay the finite-file, stereo Apple AUNewTimePitch vs Undercut comparison on macOS."""
import argparse
from array import array
import cmath
import csv
import hashlib
import json
import math
from pathlib import Path
import platform
import random
import statistics
import subprocess
import tempfile

HZ = 48000
CASES = [('regular',1.,0.), ('slow',.8,0.), ('fast',1.25,0.), ('transpose-up',1.,3.),
         ('transpose-down',1.,-5.), ('slow-up',.8,3.), ('fast-down',1.25,-5.), ('fractional',1.,.37)]
ATTACKS = [.0035,.23,.51,.76,1.07,1.41,1.7,2.04,2.3935]
TAU = 2*math.pi

def command(args, **kw):
    return subprocess.run(list(map(str,args)),check=True,**kw)

def jsonfile(file,value):
    file.write_text(json.dumps(value,indent=2,allow_nan=False)+'\n')

def checksum(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def pcm(path):
    a=array('f')
    a.frombytes(path.read_bytes())
    return a

def raw(path, data):
    with path.open('wb') as f:
        data.tofile(f)

def ffmpeg(*args):
    command(['ffmpeg','-nostdin','-v','error','-y',*args])

def fmt():
    return ['-f','f32le','-ar',HZ,'-ac',2]

def make_inputs(folder,source):
    files=folder/'Sources'/'Audio'
    files.mkdir(parents=True,exist_ok=True)
    tones=array('f')
    for i in range(3*HZ):
        t=i/HZ
        w=lambda lo,hi: max(0.,min(1.,(t-lo)/.02,(hi-t)/.02))
        a=w(.05,1.43); b=w(1.55,2.97)
        tones.extend([.35*(a*math.sin(TAU*330*t)+b*math.sin(TAU*440*t)),
                      .28*(a*math.sin(TAU*330*t+.47)+b*math.sin(TAU*659.25511382574*t))])
    attacks=array('f',[0.])*(round(2.4*HZ)*2)
    rng=random.Random(48221)
    for n,t in enumerate(ATTACKS):
        # A short, tapered noise strike centred at the labelled time.
        width=240; first=round(t*HZ)-width//2
        for j in range(width):
            sample=.72*math.sin(math.pi*(j+.5)/width)**2*rng.uniform(-1,1)
            attacks[(first+j)*2]=sample
            attacks[(first+j)*2+1]=sample*.71
    for name,data in [('tones',tones),('attacks',attacks)]:
        path=files/(name+'.f32')
        raw(path,data)
        ffmpeg(*fmt(),'-i',path,'-c:a','pcm_f32le',files/(name+'.wav'))
    music=files/'mallets.f32'
    ffmpeg('-i',source,'-af','atrim=start_sample=144000:end_sample=528000,asetpts=PTS-STARTPTS',*fmt(),music)
    if music.stat().st_size!=8*8*HZ:raise ValueError('Expected an eight-second stereo excerpt at 48 kHz')
    ffmpeg(*fmt(),'-i',music,'-c:a','pcm_f32le',files/'mallets.wav')
    return files

def host_manifest(folder,material,frames,out_frames,pitch):
    beats=out_frames/HZ*2
    warp=frames!=out_frames
    clip={'id':'0bcbd10b4d054099a7c1fd916d27231e','name':material,'file':'Sources/Audio/'+material+'.wav',
          'beat':0.,'length':beats,'offset':0.}
    active=warp or pitch!=0
    if active:
        clip['elastic']={'warp':warp,'pitchSemitones':pitch,'viewStart':0.,'markers':
                         [{'beat':0.,'sourceSeconds':0.},{'beat':beats,'sourceSeconds':frames/HZ}] if warp else []}
    data={'format':'Undercut Session','version':10 if active else 9,'name':'Time and pitch measurement',
          'bpm':120.,'bars':math.ceil(beats/4),'songStart':0.,'songEnd':beats,'renderRate':HZ,
          'renderBits':32,'exportTailSeconds':0.,'master':1.,'tracks':[{'type':'audio','name':material,
          'id':'de1a0d0412864618864f3bd48b669dd8','gain':1.,'pan':0.,'clips':[clip]}]}
    path=folder/'Measurement.undercut';jsonfile(path,data);return path

def mono(data,ch,begin,end):
    return data[2*round(begin*HZ)+ch:2*round(end*HZ):2]

def freq(values):
    points=[i-p/(v-p) for i,(p,v) in enumerate(zip(values,values[1:])) if p<=0<v]
    if len(points)<8:raise ValueError("Too few positive crossings in tone")
    n=len(points); x=(n-1)/2; y=sum(points)/n
    period=sum((i-x)*(t-y) for i,t in enumerate(points))/sum((i-x)**2 for i in range(n))
    return HZ/period

def db(a):
    return 20*math.log10(max(abs(a),1.e-15))

def projection(a,hz):
    # A Hann-weighted complex coefficient, independent of either synthesis FFT.
    osc=1.+0j; step=cmath.exp(-1j*TAU*hz/HZ); s=0j
    for i,v in enumerate(a):
        s+=v*osc*(.5-.5*math.cos(TAU*i/(len(a)-1)))
        osc*=step
    return s*4/(len(a)-1)

def rms(values):
    return math.sqrt(sum(x*x for x in values)/max(1,len(values)))

def spectral_freq(samples, expected):
    # Independent Hann-windowed DTFT maximum. Downsample the nearly pure < 1 kHz tone
    # to 6 kHz for the projection; the time-domain zero-crossing fit uses every sample.
    reduced=samples[::8]
    weight=[v*(.5-.5*math.cos(TAU*i/(len(reduced)-1))) for i,v in enumerate(reduced)]
    def magnitude(f):
        oscillator=1.+0j
        step=cmath.exp(-1j*TAU*f*8/HZ)
        total=0j
        for value in weight:
            total+=value*oscillator
            oscillator*=step
        return abs(total)
    span=expected*(2**(35/1200)-1)
    # A coarse sweep distinguishes the main lobe from adjacent local maxima.
    points=[expected-span+2*span*i/40 for i in range(41)]
    winner=max(range(len(points)),key=lambda i:magnitude(points[i]))
    lo=points[max(0,winner-1)];hi=points[min(len(points)-1,winner+1)]
    for _ in range(18):
        l=(2*lo+hi)/3;r=(lo+2*hi)/3
        if magnitude(l)<magnitude(r):lo=l
        else:hi=r
    return (lo+hi)*.5

def measure_tones(a,speed,pitch):
    factor=2**(pitch/12)
    common=[mono(a,i,.38/speed,1.15/speed) for i in range(2)]
    distinct=[mono(a,i,1.87/speed,2.65/speed) for i in range(2)]
    frequencies=list(map(freq,common+distinct))
    expected=[330,330,440,659.25511382574]
    cents=[1200*math.log2(f/(e*factor)) for f,e in zip(frequencies,expected)]
    peaks=[spectral_freq(a,e*factor) for a,e in zip(common+distinct,expected)]
    peakCents=[1200*math.log2(f/(e*factor)) for f,e in zip(peaks,expected)]
    x=[projection(row,330.*factor) for row in common]
    ratio=x[1]/x[0]
    dominant=[abs(projection(distinct[i],expected[2+i]*factor)) for i in range(2)]
    other=[abs(projection(distinct[i],expected[3-i]*factor)) for i in range(2)]
    return {'maxPitchErrorCents':max(map(abs,cents)),'frequenciesHz':frequencies,'pitchErrorsCents':cents,
            'spectralPeaksHz':peaks,'spectralPitchErrorsCents':peakCents,'maxSpectralPitchErrorCents':max(map(abs,peakCents)),
            'stereoLevelRatioErrorDb':db(abs(ratio)/.8),
            'stereoPhaseDifferenceErrorDeg':math.degrees(cmath.phase(ratio*cmath.exp(-.47j))),
            'distinctToneRejectionLDb':db(other[0]/dominant[0]),'distinctToneRejectionRDb':db(other[1]/dominant[1])}

def measure_attacks(a,speed):
    result=[]
    for sec in ATTACKS:
        expected=round(sec*HZ/speed); lo=max(0,expected-round(.085*HZ)); hi=min(len(a)//2,expected+round(.085*HZ))
        values=[(a[2*n]**2+a[2*n+1]**2) for n in range(lo,hi)]
        energy=sum(values)
        if energy<=1e-12:raise ValueError('Missing transient')
        com=lo+sum(i*v for i,v in enumerate(values))/energy
        accum=0.;a10=None;a90=None
        for i,v in enumerate(values):
            accum+=v
            if a10 is None and accum>=.1*energy:a10=i
            if accum>=.9*energy:a90=i;break
        result.append({'sourceSeconds':sec,'centroidErrorMs':(com-expected)*1000/HZ,'energyWidth10to90Ms':(a90-a10)*1000/HZ,
                       'energyDb':10*math.log10(energy),'peakDbFS':db(max(abs(v) for v in a[2*lo:2*hi]))})
    return result

def event_speed(events, target):
    times=[row['sourceSeconds'] for row in events[1:-1]]
    observed=[row['sourceSeconds']/target+row['centroidErrorMs']*.001 for row in events[1:-1]]
    x=statistics.mean(times);y=statistics.mean(observed)
    slope=sum((i-x)*(j-y) for i,j in zip(times,observed))/sum((i-x)**2 for i in times)
    return 1/slope

def stereo_image(a):
    l,r=a[::2],a[1::2]
    el=sum(v*v for v in l);er=sum(v*v for v in r);cross=sum(x*y for x,y in zip(l,r))
    return {'rightOverLeftDb':10*math.log10(er/el),'correlation':cross/math.sqrt(el*er),
            'sideOverMidDb':10*math.log10(max(el+er-2*cross,1e-25)/(el+er+2*cross))}

def levels(file):
    r=command(['ffmpeg','-nostdin','-hide_banner','-nostats','-i',file,'-af','loudnorm=I=-20:TP=-1:LRA=11:print_format=json','-f','null','-'],
              capture_output=True,text=True)
    d,_=json.JSONDecoder().raw_decode(r.stderr[r.stderr.rfind('{'):]);return float(d['input_i']),float(d['input_tp'])

def blind(out,wavs):
    location=out/'Blind';location.mkdir(exist_ok=True)
    names=list(wavs); random.Random(1208301).shuffle(names)
    measurements={n:levels(wavs[n]) for n in names}
    target=min([-20.]+[l-1.-pk for l,pk in measurements.values()])
    answer={}
    for letter,n in zip('AB',names):
        path=location/('Mallets '+letter+'.wav');gain=target-measurements[n][0]
        ffmpeg('-i',wavs[n],'-map_metadata','-1','-af',f'volume={gain:.8f}dB','-c:a','pcm_s24le','-bitexact',path)
        loud,tp=levels(path);answer[letter]=dict(processor=n,sha256=checksum(path),sourceLUFS=measurements[n][0],gainDb=gain,integratedLUFS=loud,truePeakDbTP=tp)
    if abs(answer['A']['integratedLUFS']-answer['B']['integratedLUFS'])>.1:raise ValueError('Listening loudness mismatch exceeds 0.1 LU')
    jsonfile(out/'Listening key.json',{'method':'One constant stereo gain for each file. Original excerpt 3–11 seconds, duration 9.6 seconds, +3 semitones.','files':answer})

def render_case(probe,backend,src,rawout,speed,pitch):
    r=command([probe,backend,src,rawout,HZ,speed,pitch],capture_output=True,text=True)
    return json.loads(r.stdout)

def report(destination, rows, meta, shipping):
    comparison='Undercut’s installed renderer' if shipping else 'Undercut’s production stretch adapter'
    text=['# Elastic audio and Apple Time Pitch','',
          f'{comparison} and Apple AUNewTimePitch {meta["tones/regular"]["apple"]["version"]} processed identical stereo files at 48 kHz. The table reports the worst observed value across eight rate/pitch configurations. Measured frequency is the dominant Hann-windowed spectral peak.','',
          '| Measurement | Undercut | Apple |','|---|---:|---:|']
    def line(title,stat):
        values=[stat([r for r in rows if r['backend']==b]) for b in ['undercut','apple']]
        text.append('| '+title+' | '+values[0]+' | '+values[1]+' |')
    line('Transposed tone error (cents)',lambda rs:f"{max(r['maxSpectralPitchErrorCents'] for r in rs if r['fixture']=='tones' and r['semitones']):.4f}")
    line('Untransposed tone error (cents)',lambda rs:f"{max(r['maxSpectralPitchErrorCents'] for r in rs if r['fixture']=='tones' and not r['semitones']):.4f}")
    line('Playback rate error from interior attack times (%)',lambda rs:f"{max(abs(r['rateErrorPercent']) for r in rs if r['fixture']=='attacks'):.4f}")
    line('Interior attack centroid offset (ms)',lambda rs:f"{max(r['maxInteriorAbsMs'] for r in rs if r['fixture']=='attacks'):.3f}")
    line('First/last attack centroid offset (ms)',lambda rs:f"{max(max(abs(r['firstMs']),abs(r['lastMs'])) for r in rs if r['fixture']=='attacks'):.3f}")
    line('Shared-tone L/R phase error (degrees)',lambda rs:f"{max(abs(r['stereoPhaseDifferenceErrorDeg']) for r in rs if r['fixture']=='tones'):.4f}")
    line('Shared-tone L/R level error (dB)',lambda rs:f"{max(abs(r['stereoLevelRatioErrorDb']) for r in rs if r['fixture']=='tones'):.4f}")
    line('Other-channel tone relative to wanted tone (dB)',lambda rs:f"{max(max(r['distinctToneRejectionLDb'],r['distinctToneRejectionRDb']) for r in rs if r['fixture']=='tones'):.1f}")
    delays=sorted({m['apple']['reportedLatencyFrames'] for m in meta.values()})
    text+=['',f'The Apple unit reported between {min(delays):,} and {max(delays):,} frames of latency, depending on playback rate. Its host removed the reported delay, retained the intended musical duration and inspected the extra output. Undercut compensates lookahead while preparing its clip. Both produced the requested frame counts. The independent timing estimate uses seven interior event centroids.','',
           '## Listen','',
           'The files in Blind contain the same eight-second Porcelain Room mallet performance, slowed to 5/6 rate and raised three semitones. Each file lasts 9.600 seconds and uses one constant stereo gain. The separate listening key gives the processor names and loudness measurements.','',
           '| Mallets stereo image | Source | Undercut | Apple |','|---|---:|---:|---:|']
    mallets={r['backend']:r for r in rows if r['fixture']=='mallets'};source=mallets['undercut']['sourceImage']
    for title,k in [('Right/left energy (dB)','rightOverLeftDb'),('Channel correlation','correlation'),('Side/mid energy (dB)','sideOverMidDb')]:
        text.append(f"| {title} | {source[k]:.3f} | {mallets['undercut'][k]:.3f} | {mallets['apple'][k]:.3f} |")
    if shipping:
        error=max(r['appVsAdapterMaxFS'] for r in rows if r['backend']=='undercut')
        text+=['',f'The maximum absolute difference between the installed app’s mixdown and its source adapter was {error:.8g} FS across all tested files.']
    text+=['','Results apply to these fixtures and settings. Detailed per-note pitch, strike energy widths, cropped output levels, exact AU settings and input hashes are included in the adjacent JSON files.']
    (destination/'Comparison.md').write_text('\n'.join(text)+'\n')

def main():
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument('source',type=Path,help='Original 48 kHz Porcelain mallets - room take.wav')
    cli.add_argument('destination',type=Path)
    cli.add_argument('--app',type=Path,help='Actual installed Undercut executable, for a full session mixdown')
    cli.add_argument('--probe',type=Path)
    cli.add_argument('--adapter',type=Path,help='Optional candidate header for an isolated before/after measurement')
    args=cli.parse_args()
    out=args.destination.resolve();out.mkdir(parents=True,exist_ok=True)
    src=args.source.resolve(); script=Path(__file__).resolve().parent
    probe=(args.probe or (out/'probe')).resolve()
    engine=(script/'../../../Source/Engine').resolve()
    adapterHeader=(args.adapter or engine/'ElasticStretch.h').resolve()
    if not args.probe:command(['xcrun','clang++','-std=c++17','-O3','-DSIGNALSMITH_USE_ACCELERATE=1','-I'+str(engine),
                              '-DUNDERCUT_AUDIT_ADAPTER="'+str(adapterHeader)+'"',script/'apple_time_pitch.cpp',engine/'ResamplingKernel.cpp',
                              '-framework','AudioToolbox','-framework','Accelerate','-o',probe])
    results=[]; details={};app=args.app.resolve() if args.app else None
    with tempfile.TemporaryDirectory(prefix='Measurements-',dir=out) as tmp:
        work=Path(tmp);files=make_inputs(work,src)
        appleWav=work/'apple.wav'; undercutWav=work/'undercut.wav'
        for material in ['tones','attacks','mallets']:
            source=files/(material+'.f32');inputFrames=source.stat().st_size//8
            cases=CASES if material!='mallets' else [('mallets-listening',5/6,3.)]
            for name,speed,pitch in cases:
                wanted=round(inputFrames/speed)
                receipt={}
                for backend,wav in [('apple',appleWav),('undercut',undercutWav)]:
                    outpcm=work/(backend+'.f32')
                    if app and backend=='undercut':
                        session=host_manifest(work,material,inputFrames,wanted,pitch)
                        if wav.exists():wav.unlink()
                        command([app,'--render-project',session,'--output',wav],capture_output=True,text=True)
                        ffmpeg('-i',wav,*fmt(),outpcm)
                        meta={'backend':'Installed Undercut --render-project','reportedLatencyFrames':0,'requestedClipFrames':wanted,
                              'renderedFrames':outpcm.stat().st_size//8}
                        dryProbe=work/'adapter.f32'
                        render_case(probe,'undercut',source,dryProbe,inputFrames/wanted,pitch)
                        adapter=pcm(dryProbe)
                    else:meta=render_case(probe,backend,source,outpcm,speed,pitch)
                    data=pcm(outpcm);delay=meta['reportedLatencyFrames']
                    aligned=data[2*delay:2*(delay+wanted)]
                    if len(aligned)!=2*wanted:raise ValueError(f'{backend} duration mismatch')
                    m={'backend':backend,'fixture':material,'case':name,'speed':speed,'semitones':pitch,'sourceFrames':inputFrames,'outputFrames':wanted}
                    if backend=='undercut' and app:
                        if len(data)!=len(adapter):raise ValueError('App and adapter duration disagree')
                        m['appVsAdapterMaxFS']=max(abs(x-y) for x,y in zip(data,adapter))
                    if material=='tones':m.update(measure_tones(aligned,speed,pitch))
                    if material=='attacks':
                        event=measure_attacks(aligned,speed)
                        measured=event_speed(event,speed)
                        m.update({'measuredRateFromInteriorEvents':measured,'rateErrorPercent':100*(measured/speed-1)})
                        m.update({'events':event,'medianInteriorAbsMs':statistics.median(abs(d['centroidErrorMs']) for d in event[1:-1]),
                                  'maxInteriorAbsMs':max(abs(d['centroidErrorMs']) for d in event[1:-1]),'firstMs':event[0]['centroidErrorMs'],'lastMs':event[-1]['centroidErrorMs']})
                    if material=='mallets':
                        m.update(stereo_image(aligned)); raw(outpcm,aligned);ffmpeg(*fmt(),'-i',outpcm,'-c:a','pcm_f32le',wav)
                        m['sourceImage']=stereo_image(pcm(source))
                    m['croppedAwayBeforeDbRMS']=db(rms(data[:delay*2]))
                    m['croppedAwayAfterDbRMS']=db(rms(data[2*(wanted+delay):]))
                    receipt[backend]=meta;results.append(m)
                details[material+'/'+name]=receipt
                if material=='mallets':blind(out,{'Apple AUNewTimePitch':appleWav,'Undercut':undercutWav})
    jsonfile(out/'results.json',results);jsonfile(out/'host-receipts.json',details)
    jsonfile(out/'provenance.json',dict(platform=platform.platform(),AU='aufc/nutp/appl',sourceName=src.name,sourceSHA256=checksum(src),
        sourceSelectionFrames=[144000,528000],appSHA256=checksum(app) if app else None,probeSHA256=checksum(probe),
        adapterSHA256=checksum(adapterHeader),resamplerSHA256=checksum(engine/'ResamplingKernel.cpp'),sampleRate=HZ,channels=2))
    with (out/'summary.csv').open('w') as f:
        keys=['fixture','case','backend','speed','semitones','sourceFrames','outputFrames','maxPitchErrorCents','maxSpectralPitchErrorCents','stereoPhaseDifferenceErrorDeg','stereoLevelRatioErrorDb',
              'distinctToneRejectionLDb','distinctToneRejectionRDb','measuredRateFromInteriorEvents','rateErrorPercent','medianInteriorAbsMs','maxInteriorAbsMs','firstMs','lastMs','rightOverLeftDb','correlation','sideOverMidDb','appVsAdapterMaxFS']
        w=csv.DictWriter(f,keys,extrasaction='ignore');w.writeheader();w.writerows(results)
    report(out,results,details,app is not None)
    print(f'{len(results)} offline renders; results and blind listening pair in {out}')
if __name__=='__main__': main()
