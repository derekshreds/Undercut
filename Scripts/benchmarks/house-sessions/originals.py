#!/usr/bin/env python3
"""Verify the two original Back Pressure mixes and Counterweight with the delivered native DAW."""
import argparse
from array import array
from collections import Counter
import hashlib
import math
from pathlib import Path
import struct
import sys
import tempfile

from verify import (check_midi, db, envelope, guide, half, load, measured, pcm_hash, require,
                    riff, run, sha, song, write)

TARGETS = {
    'Counterweight': dict(bars=104,tempo=126,drop=288,breakdown=208,drums='Rhythm',bass='Low end',
                          chords='Saw bus',flag='--counterweight'),
    'Back Pressure': dict(bars=104,tempo=127,drop=256,breakdown=204,drums='Housings',bass='Manifold',
                          chords=None,measurePulse=True,flag='--back-pressure'),
    'Back Pressure - Baixo Dub': dict(bars=88,tempo=124,drop=208,breakdown=152,drums='Housings',
                          bass='Manifold',chords=None,measurePulse=True,flag='--baixo-dub'),
}

def notes(track):
    return [(c['beat']+n['beat'],n) for c in track['clips'] for n in c.get('notes',[])]

def original_timing(session):
    tracks={t['name']:t for t in session['tracks']}
    if session['name']=='Counterweight':
        lead=notes(tracks['Flywheel saw'])
        error=max(abs(beat-round(beat*4)/4) for beat,_ in lead)
        require(error<1e-8,'Saw question/answer left its sixteenth-note grid')
        kicks=[c['beat'] for c in tracks['Pneumatic kick']['clips']]
        require(all(abs(b-round(b))<1e-9 for b in kicks),'Kick pulse moved off its quarter-note grid')
        bass=notes(tracks['Counterweight bass'])
        eighths=sum(abs((b%1)-.5)<1e-9 for b,_ in bass)
        weak=sum(.020<(b*4-round(b*4))/4<.028 for b,_ in bass)
        require(eighths>=30 and weak>=8,'Missing offbeat bass anchor or delayed weak pickups')
        ids={l['parameterId'] for t in tracks.values() for l in t['parameterLanes'] if l['enabled'] and l['points']}
        require({'cutoff','stackPM','stackDrive'}<=ids,'Missing Stack performance motion')
        return {'quarterAlignedKicks':len(kicks),'sixteenthAlignedSawNotes':len(lead),'maximumSawOnsetErrorBeats':error,
                'eighthOffbeatBassNotes':eighths,'delayedWeakSixteenths':weak}
    kick=notes(tracks['Piston kick'])
    require(all(abs(b-round(b))<1e-9 for b,_ in kick),'Unexpected displaced foundation kick')
    fm,saw=(notes(tracks[n]) for n in ('Pneumatic FM','Rubber teeth'))
    zones=('Baixo','Reflux') if session['name'].endswith('Dub') else ('Contact','Rebound')
    for zone in zones:
        head=next(c['beat'] for c in session['sections'] if c['name']==zone)
        require(all(any(head<=beat<head+32 for beat,_ in events)for events in (fm,saw)),
                'Both bass voices must participate in the main passages')
    require(fm and saw and all(36<=n['pitch']<48 for _,n in fm+saw),'Missing playable original bass banks')
    marks=sorted((round(b,6),n['pitch'],round(n['length'],4),name) for name,part in [('PM',fm),('saw',saw)] for b,n in part)
    if session['name'].endswith('Dub'):
        require(all(len(tracks[n]['automation'])>500 for n in ('Pneumatic FM','Rubber teeth')),'Dub duck/recovery fader envelopes missing')
    return {'quarterAlignedKicks':len(kick),'PMNotes':len(fm),'sawNotes':len(saw),
            'bassPerformanceSHA256':hashlib.sha256(repr(marks).encode()).hexdigest(),
            'distinctTouchValues':len({half(n['velocity']*127) for _,n in fm+saw})}

def raw_float(path):
    meta=riff(path)
    require(meta['rate']==48000 and meta['channels']==2 and meta['format']==1 and meta['bits']==24,
            'Expected collected stereo 24-bit 48 kHz wave')
    with path.open('rb')as f:
        f.seek(meta['offset']);payload=f.read(meta['bytes'])
    return array('f',(((a|(b<<8)|(c<<16))-(1<<24 if c&128 else 0))/8388608
                      for a,b,c in struct.iter_unpack('BBB',payload)))

def reconstruct_reverse(audio):
    dry=raw_float(audio/'Original saw bloom.wav')
    target=raw_float(audio/'Reverse flywheel.wav')
    rate=48000;quarter=60/126;n=len(target)//2
    require(len(dry)//2==half(8*quarter*rate) and n==half(4*quarter*rate),'Unexpected Vector bloom/return lengths')
    produced=array('f'); hp=[0.,0.]; lp=[0.,0.]; high=1-math.exp(-math.tau*270/rate)
    for i in range(n):
        x=i/(n-1);low=1-math.exp(-math.tau*(750+6800*x)/rate)
        for ch in (0,1):
            value=0.
            for k in range(4):
                frame=int((1-x)*rate*quarter*(2.6+.16*k)+rate*(.12+.092*k+.04*ch))
                value+=(.19 if k%2 else .31)*dry[frame*2+(k+ch)%2]
            hp[ch]+=high*(value-hp[ch]);lp[ch]+=low*(value-hp[ch]-lp[ch])
            produced.append(math.tanh(3*lp[ch])*x**1.55)
    peak=max(abs(v)for v in produced);gain=.68/peak;max_error=0.;ss=0.
    for i,(x,y) in enumerate(zip(produced,target)):
        frame=i//2;ramp=min(1.,(n-frame)/384.)
        err=x*gain*ramp-y;max_error=max(max_error,abs(err));ss+=err*err
    require(max_error<2.e-5,'Flywheel does not reconstruct from original Vector performance')
    return {'sourceFrames':len(dry)//2,'derivedFrames':n,'peakAbsoluteFS':max_error,
            'rmsErrorFS':math.sqrt(ss/len(target)),'tapCount':4}

def sources(root,app,out):
    name=root.name;cfg=TARGETS[name]
    expected=({'Pneumatic','Palm A','Palm B','Pedal A','Pedal B','Washer A','Washer B','Rim','Hinge',
               'Original saw bloom','Reverse flywheel'} if name=='Counterweight' else
              {'Pneumatic FM','Rubber teeth','Piston and wire','Return tube'})
    audio=root/'Sources/Audio'
    files=[p for p in audio.rglob('*') if p.is_file()]
    require({p.stem for p in files}==expected and all(p.suffix.lower()=='.wav' for p in files),
            'A source directory contains an unexpected imported recording')
    with tempfile.TemporaryDirectory(prefix='Fresh instrument print ',dir=out)as directory:
        fresh=Path(directory)/'Generated session'
        run([app,'--create-demo',fresh,cfg['flag']])
        regenerated={}
        for f in files:
            rel=f.relative_to(root);other=fresh/rel;require(other.is_file(),f'Factory did not generate {rel}')
            original=pcm_hash(f,riff(f));new=pcm_hash(other,riff(other))
            require(original==new,f'Fresh procedural source PCM differs for {rel}')
            regenerated[str(rel)]=original
    result={'regeneratedPCM':regenerated,'renderedAssetCount':len(regenerated)}
    if name=='Counterweight':result['independentReverseRender']=reconstruct_reverse(audio/'Counterweight')
    return result

def isolated_bass(root,app,out):
    # Place a manifest beside physically copied inputs; session sampler references remain project-relative.
    import shutil
    with tempfile.TemporaryDirectory(prefix='Original voice prints ',dir=out)as work:
        work=Path(work);clone=work/'Working project'
        shutil.copytree(root,clone,ignore=shutil.ignore_patterns('Stems','Mixdowns'))
        s=load(clone/'Session.undercut');cfg=TARGETS[s['name']]
        s['loopStart']=cfg['drop'];s['loopEnd']=cfg['drop']+32;s['renderBits']=32;s['exportTailSeconds']=0.
        local=clone/'Isolated range.undercut';write(local,s);result={}
        for name in ('Pneumatic FM','Rubber teeth'):
            idx=1+next(i for i,t in enumerate(s['tracks']) if t['name']==name);wav=work/f'{name}.wav'
            run([app,'--render-project',local,'--output',wav,'--stem',str(idx),'--loop-range'])
            result[name]=measured(wav)
    return result

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for arg in ('app','projects','output'):parser.add_argument(arg,type=Path)
    args=parser.parse_args();app=args.app.resolve();projects=args.projects.resolve();out=args.output.resolve()
    out.mkdir(parents=True,exist_ok=False);results={}
    initial_app_sha256=sha(app)
    for name,cfg in TARGETS.items():
        print('Checking '+name,flush=True)
        root=projects/name;data=song(root,app,out,cfg,original_timing)
        data['originalSources']=sources(root,app,out)
        if name.endswith('Dub'):
            targets={chapter['title']:chapter.get('control') for chapter in data['guide']}
            require(targets.get('Shape the rebound')=='track:volume' and targets.get('The last breath')=='clip:notes','The dub guide lost its volume and piano-roll targets')
        if name!='Counterweight':data['individualBassReturn']=isolated_bass(root,app,out)
        results[name]=data;write(out/(name+'.json'),data)
    main_mix,dub=(results[n] for n in ('Back Pressure','Back Pressure - Baixo Dub'))
    for bank in ('Pneumatic FM','Rubber teeth','Piston and wire'):
        key='Sources/Audio/'+bank+'.wav'
        require(main_mix['originalSources']['regeneratedPCM'][key]==dub['originalSources']['regeneratedPCM'][key],'Original shared bank changed between mixes')
    require(main_mix['timing']['bassPerformanceSHA256']!=dub['timing']['bassPerformanceSHA256'],'The dub did not change its bass performance')
    main_low,dub_low=(r['individualBassReturn']for r in (main_mix,dub))
    require(main_low['Rubber teeth']['integratedLUFS']>main_low['Pneumatic FM']['integratedLUFS'] and
            dub_low['Pneumatic FM']['integratedLUFS']>dub_low['Rubber teeth']['integratedLUFS'],'Lead bass roles did not reverse')
    require(sha(app)==initial_app_sha256,'Application binary changed during qualification; run against the final executable')
    write(out/'Results.json',results)
    write(out/'Run-receipt.json',{
        'application':app.name,'appSHA256':initial_app_sha256,'python':sys.version.split()[0],
        'ffmpeg':run(['ffmpeg','-version']).stdout.decode().splitlines()[0],
        'manifests':{name:sha(projects/name/'Session.undercut') for name in TARGETS},
        'scriptSHA256':sha(Path(__file__)),'sharedCheckerSHA256':sha(Path(__file__).with_name('verify.py')),
        'independentSMFReaderSHA256':sha(Path(__file__).resolve().parents[1]/'conductor'/'exchange_audit.py')
    })
    lines=['# Original house sessions','','Each relocated project produced the same decoded stereo PCM as its delivered master. Independently summed 32-bit float feeds, MIDI score checks and the source render receipts accompany the three reports.','',
           '| Mix | Bars / BPM | Full LUFS / dBTP | Breakdown / return LUFS | Drum / bass return RMS dBFS |',
           '|---|---:|---:|---:|---:|']
    for name,cfg in TARGETS.items():
        r=results[name];lev=r['groupedReturnStems']
        lines.append(f"| {name} | {r['bars']} / {r['bpm']:.0f} | {r['master']['integratedLUFS']:.1f} / {r['master']['truePeakDBTP']:.1f} | {r['breakdown']['integratedLUFS']:.1f} / {r['return']['integratedLUFS']:.1f} | {lev[cfg['drums']]['rmsDBFS']:.1f} / {lev[cfg['bass']]['rmsDBFS']:.1f} |")
    c=results['Counterweight'];swell=c['originalSources']['independentReverseRender']
    lines+=['',f"All {c['originalSources']['renderedAssetCount']} Counterweight audio sources regenerated from the included factory code. The collected reverse swell also reconstructed independently from the 3-note Vector print, with a peak difference of {swell['peakAbsoluteFS']:.3g} full scale after quantization.",
            '',f"On the Back Pressure return, PM and saw measure {main_low['Pneumatic FM']['integratedLUFS']:.1f} and {main_low['Rubber teeth']['integratedLUFS']:.1f} LUFS. In the Baixo Dub they measure {dub_low['Pneumatic FM']['integratedLUFS']:.1f} and {dub_low['Rubber teeth']['integratedLUFS']:.1f} LUFS. Both versions regenerate the same three original instrument banks; their MIDI note patterns, tempo, sections and fader movement are independently editable.",
            '', 'Return windows span eight bars. The breakdown measurement spans four bars. These checks describe the specific released sound and score.']
    (out/'Qualification.md').write_text('\n'.join(lines)+'\n',encoding='utf8')
if __name__=='__main__':main()
