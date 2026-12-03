#!/usr/bin/env python3
"""Qualify real archived/current Vector Poly and Surge XT VST3 modules through independent instances."""
import argparse
from array import array
import cmath
import csv
import hashlib
import json
import math
import platform
from pathlib import Path
import random
import shutil
import struct
import subprocess

HZ = 48000
def rows(path):
    return list(csv.DictReader(line for line in path.read_text().splitlines() if not line.startswith('#')))

def pcm(file):
    data=array('f')
    data.frombytes(file.read_bytes())
    return data

def write_json(path,value):
    path.write_text(json.dumps(value,indent=2,allow_nan=False)+'\n')

def sha(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()

def digest(path):
    h=hashlib.sha256()
    for f in sorted(p for p in path.rglob('*') if p.is_file()):
        h.update(f.relative_to(path).as_posix().encode()+b'\0')
        with f.open('rb') as stream:
            for chunk in iter(lambda:stream.read(1024*1024),b''):h.update(chunk)
    return h.hexdigest()

def run(host,bundle,folder,op,logs):
    with (logs/(op+'.csv')).open('w') as out,(logs/(op+'.log')).open('w') as err:
        subprocess.run([host,bundle,folder,op],stdout=out,stderr=err,check=True)

def midi_file(dest):
    # Exact passage from AtlasHost::phrase; tempo 120, SMF time division 24000 = one sample/tick.
    events=[(0,bytes([255,81,3,7,161,32]))]
    for b in range(16):
        note=[45,48,43,50,45,52,43,48][b//2]+(12 if b%2 else 0)
        start=b*24000+32
        events.extend([(start,bytes([144,note,102])),(start+int(HZ*(.22 if b%2 else .39)),bytes([128,note,0]))])
        if b%4==2: events.extend([(start+2400,bytes([144,note+7,102])),(start+14320,bytes([128,note+7,0]))])
    def vlq(n):
        seq=[n&127]
        while n>127:n>>=7;seq.append(128|(n&127))
        return bytes(reversed(seq))
    body=bytearray();at=0
    for tick,event in sorted(events):
        body+=vlq(tick-at)+event;at=tick
    body+=b'\0\xff\x2f\0'
    dest.write_bytes(b'MThd'+struct.pack('>IHHH',6,0,1,24000)+b'MTrk'+struct.pack('>I',len(body))+body)

def trace(dest):
    points=[(0,0),(1,0),(1,1),(0,1),(.27,.69),(.78,.35),(.65,.97),(.18,.18),(.5,.5)]
    with dest.open('w') as f:
        w=csv.writer(f);w.writerow(['frame','xNormalized','yNormalized','cutoffHz','linearLayerGain'])
        for at in range(0,HZ*8+HZ//4,128):
            pos=min(8.,at/HZ);i=min(7,int(pos));u=pos-i;u=u*u*(3-2*u)
            x,y=[points[i][k]+u*(points[i+1][k]-points[i][k]) for k in range(2)]
            w.writerow((at,f'{x:.8f}',f'{y:.8f}',f'{400*10**x:.5f}',f'{.35+.60*y:.8f}'))

def partial(values,hz):
    wlen=len(values);omega=cmath.exp(-2j*math.pi*hz/HZ);osc=1.+0.j;total=0j
    for i,s in enumerate(values):
        total+=s*(.5-.5*math.cos(2*math.pi*i/(wlen-1)))*osc;osc*=omega
    return abs(total)*4/(wlen-1)

def tone_metrics(a):
    # MIDI 45 = 110 Hz; stable portion of the identical first note (0.140–0.340 s).
    mono=a[2*6720:2*16320:2]
    h=[partial(mono,110*n)**2 for n in range(1,65)]
    return 10*math.log10(sum(h[15:])/sum(h[:8])),10*math.log10(sum(s*s for s in mono)/len(mono))

def loud(path):
    r=subprocess.run(['ffmpeg','-nostdin','-hide_banner','-nostats','-i',path,'-af','loudnorm=I=-20:TP=-1:LRA=11:print_format=json','-f','null','-'],check=True,capture_output=True,text=True)
    d,_=json.JSONDecoder().raw_decode(r.stderr[r.stderr.rfind('{'):]);return float(d['input_i']),float(d['input_tp'])

def blind(folder,output):
    names=['Vector Poly','Surge XT'];random.Random(1301121).shuffle(names)
    waves={}
    for name,tag in [('Vector Poly','atlas'),('Surge XT','surge')]:
        source=folder/(tag+'-phrase.f32')
        wav=folder/(tag+'.wav');subprocess.run(['ffmpeg','-nostdin','-v','error','-y','-f','f32le','-ar',str(HZ),'-ac','2','-i',source,'-c:a','pcm_f32le',wav],check=True);waves[name]=wav
    stats={n:loud(w) for n,w in waves.items()}
    target=min([-20.]+[lu-1.-tp for lu,tp in stats.values()])
    path=output/'Blind';path.mkdir(exist_ok=True);data={}
    for letter,name in zip('AB',names):
        n=path/('Filter field '+letter+'.wav');gain=target-stats[name][0]
        subprocess.run(['ffmpeg','-nostdin','-v','error','-y','-i',waves[name],'-map_metadata','-1','-af',f'volume={gain:.8f}dB','-bitexact','-c:a','pcm_s24le',n],check=True)
        lu,tp=loud(n);data[letter]=dict(processor=name,sourceLUFS=stats[name][0],gainDb=gain,lufs=lu,truePeakDbTP=tp,sha256=sha(n))
    if abs(data['A']['lufs']-data['B']['lufs'])>.1:raise ValueError('Loudness difference exceeded 0.1 LU')
    write_json(output/'Listening key.json',data)

def append_timing(text,out,inputs):
    text+=['','## Callback timing','',
           'A separate paced host played 16 held voices at 64 frames. Each case includes 160 warm-up callbacks and one measured second on a realtime thread. The legacy pair uses the same Layers / Copper Halo patch. Static and moving modes use Atlas / Arc light, with the moving case writing both axes before each processing call.','',
           '| VST3 | Program / movement | Rate | Wall p99 (µs) | Wall peak (µs) | Period (µs) | Misses |',
           '|---|---|---:|---:|---:|---:|---:|']
    (out/'Callback timing').mkdir(exist_ok=True)
    for version,source in zip(['0.12.0','0.13.0'],inputs):
        shutil.copyfile(source,out/'Callback timing'/(version+'.csv'))
        for r in rows(source):
            text.append(f"| {version} | {r['scenario']} | {int(r['rate'])//1000} kHz | {float(r['p99WallUs']):.2f} | {float(r['maxWallUs']):.2f} | {float(r['periodUs']):.2f} | {r['overruns']} |")
    text+=['','The timing CSVs include thread CPU times and callback counts. Elapsed times depend on the host and concurrent system activity. The samples describe these short runs.']

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    for n in ['host','archived_vector','current_vector','surge','destination']:ap.add_argument(n,type=Path)
    ap.add_argument('--calibration',type=Path,default=Path(__file__).parent/'Fixtures/Calibrated-field.state')
    ap.add_argument('--timing',type=Path,nargs=2,metavar=('OLD_CSV','NEW_CSV'),help='Matched paced runs from AtlasHost timing')
    ns=ap.parse_args();out=ns.destination.resolve();out.mkdir(parents=True,exist_ok=True)
    if any(out.iterdir()):raise ValueError('Use an empty measurement directory to preserve independent receipts.')
    logs=out/'Measurements';logs.mkdir(exist_ok=True)
    archive=out/'Opaque legacy states';archive.mkdir(exist_ok=True)
    audio=out/'Raw';audio.mkdir(exist_ok=True);shutil.copyfile(ns.calibration,audio/'Calibration.state')
    host,old,new,surge=[p.resolve() for p in [ns.host,ns.archived_vector,ns.current_vector,ns.surge]]
    identities={key:digest(p) for key,p in [('archivedVector',old),('currentVector',new),('surgeXT',surge)]}
    for module,dir,op in [(old,archive,'archive'),(old,archive,'old-control'),(new,archive,'recall'),(new,audio,'factory'),(old,audio,'manual'),
                          (new,audio,'atlas'),(surge,audio,'surge'),(old,audio,'alias-manual'),(new,audio,'alias-atlas')]:
        run(host,module,dir,op,logs)
    legacy=rows(logs/'recall.csv');assert len(legacy)==23 and all(r['bitIdentical']=='1' for r in legacy)
    factory=rows(logs/'factory.csv');assert len(factory)==15 and all(float(r['stateRecallMaxFS'])==0 for r in factory)
    write_json(out/'State hashes.json',[dict(index=int(row['program']),name=row['name'],opaqueSHA256=sha(archive/('state-'+row['program']+'.bin')),stereoPCMSHA256=sha(archive/('render-'+row['program']+'.f32')),bitIdentical=row['bitIdentical']=='1',peakFS=float(row['peakFS'])) for row in legacy])
    stats={}; colours={}
    for name in ['A','B','C','D','Center','Interior','phrase']:
        a=pcm(audio/('atlas-'+name+'.f32'));m=pcm(audio/('manual-'+name+'.f32'))
        if len(a)!=len(m):raise ValueError('Frame mismatch')
        d=sum((x-y)**2 for x,y in zip(a,m));power=sum(x*x for x in m)
        stats[name]={'maxFS':max(abs(x-y) for x,y in zip(a,m)),'relativeDifferenceDb':10*math.log10(d/power) if d else None,'sampleIdentical':a==m}
        if name in ['A','B','C','D'] and a!=m:raise ValueError('Corner did not null against the older synth: '+name)
        if name!='phrase':
            for synth in ['surge','atlas']:
                contrast,rms=tone_metrics(pcm(audio/(synth+'-'+name+'.f32')))
                colours.setdefault(synth,{})[name]={'upperVsLowHarmonicsDb':contrast,'rmsDbFS':rms}
    for synth,reading in colours.items():
        assert reading['B']['upperVsLowHarmonicsDb']>reading['A']['upperVsLowHarmonicsDb']+3
        assert abs((reading['C']['rmsDbFS']-reading['A']['rmsDbFS'])-20*math.log10(.95/.35))<.15
    aliases={mode:max(float(r['foldDbRelativeToFundamental']) for r in rows(logs/('alias-'+mode+'.csv'))) for mode in ['atlas','manual']}
    blind(audio,out);midi_file(out/'Filter field.mid');trace(out/'Filter field automation.csv')
    if identities!={key:digest(p) for key,p in [('archivedVector',old),('currentVector',new),('surgeXT',surge)]}:raise ValueError('A module changed during measurement')
    write_json(out/'results.json',dict(legacyStateCount=23,framesPerLegacyState=65536,channels=2,legacyBitIdentical=True,factoryConfigurations=len(factory),independentManualComparisons=stats,
          audibleControls=colours,worstFirstFoldLineDbc=aliases,fixtureSHA256=sha(ns.calibration),bundleHashes=identities,operatingSystem=platform.platform(),architecture=platform.machine()))
    text=['# Two-axis timbre comparison','',
          'Vector Poly and Surge XT played the same original eight-second MIDI phrase at 48 kHz with a 250 ms tail. Both used one saw oscillator, one 12 dB/octave low-pass filter and one active layer or scene. X moved the nominal cutoff geometrically from 400 to 4,000 Hz. Y moved linear amplitude from 35% to 95%.','',
          'Vector received the XY trace through its saved four-corner program. Surge XT 1.3.4 received the equivalent cutoff and scene-gain values through normal host automation. Their oscillator and filter algorithms, envelope shapes and native control smoothing differ.','',
          '| Measured change on the held A2 | Vector | Surge XT |','|---|---:|---:|']
    for title,measure,first,last in [('Upper/lower harmonic energy on cutoff sweep (dB)','upperVsLowHarmonicsDb','A','B'),('Level on gain sweep (dB)','rmsDbFS','A','C')]:
        vals=[colours[n][last][measure]-colours[n][first][measure] for n in ['atlas','surge']];text.append(f'| {title} | {vals[0]:.2f} | {vals[1]:.2f} |')
    text+=['','The blind WAVs have one constant stereo gain each. The separate listening key lists the processor, gain, integrated loudness and true peak. The MIDI file and automation CSV reproduce the passage.','',
           '## Vector compatibility and interpolation','',
           'All 23 opaque 0.12.0 factory states produced sample-identical stereo output when restored over an active 0.13.0 morph program. Each replay contained 65,536 frames of written multichannel notes, release velocity, sustain, CC1, CC74, channel pressure, poly pressure and pitch bend. All four corners and the center of each new Atlas factory program also reproduced its own saved state sample-for-sample.','',
           'The four isolated calibration corners nulled against equivalent direct parameter settings on the shipped 0.12 synth. The largest absolute difference across the two intermediate steady positions was '+f"{max(stats['Center']['maxFS'],stats['Interior']['maxFS']):.6g} FS. "+'The moving Atlas trace and manually written 0.12 parameters differed by '+f"{stats['phrase']['relativeDifferenceDb']:.2f} dB relative RMS. "+'Continuous corner interpolation has its own smoothing, and the older synth’s directly written base parameters have finite value steps.','',
           'At four high notes and three static XY positions, the strongest measured first fold line was below −140 dBc in each Vector version. This measurement covers those specific predicted frequencies and patches.']
    if max(aliases.values())>=-140:
        text[-1]=f"The strongest first fold line among four high notes and three static XY positions measured {aliases['atlas']:.1f} dBc on Atlas and {aliases['manual']:.1f} dBc on the older synth."
    if ns.timing:
        append_timing(text,out,ns.timing)
    (out/'Comparison.md').write_text('\n'.join(text)+'\n')
    print('23 historical nulls, 15 factory state recalls, 4 manual endpoint nulls, two calibrated instruments and matched listening pair.')
if __name__=='__main__':main()
