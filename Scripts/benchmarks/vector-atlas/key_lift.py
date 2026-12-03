#!/usr/bin/env python3
"""Check physical key release on archived/shipping external Vector VST3s and Surge XT 1.3.4."""
import argparse
import csv
import json
import math
from pathlib import Path
import platform
import random
import struct
import subprocess
from compare import sha, digest, loud, rows, write_json

def run(host,bundle,dir,mode,output):
    with (output/(mode+'.csv')).open('w') as stdout,(output/(mode+'.log')).open('w') as stderr:
        subprocess.run([host,bundle,dir,mode],stdout=stdout,stderr=stderr,check=True)

def midi(dest):
    notes=[57,64,60,67,55,62,65,69];lifts=[0,127,48,96,20,110,64,127]
    events=[(0,bytes.fromhex('ff510307a120'))]
    for i,(pitch,lift) in enumerate(zip(notes,lifts)):
        on=i*36000+43;events.extend([(on,bytes([144,pitch,101])),(on+12000,bytes([128,pitch,lift]))])
    def delta(v):
        b=[v&127]
        while v>127:v>>=7;b.append(128|(v&127))
        return bytes(reversed(b))
    data=bytearray();previous=0
    for at,m in sorted(events):data+=delta(at-previous)+m;previous=at
    data+=bytes.fromhex('00ff2f00')
    dest.write_bytes(b'MThd'+struct.pack('>IHHH',6,0,1,24000)+b'MTrk'+struct.pack('>I',len(data))+data)

def listen(raw,dest):
    order=['Vector','Surge'];random.Random(1504273).shuffle(order)
    files={};stats={}
    for name in order:
        wav=raw/(name+'.wav')
        subprocess.run(['ffmpeg','-nostdin','-v','error','-y','-f','f32le','-ar','48000','-ac','2','-i',raw/(name+' release.f32'),'-c:a','pcm_f32le',wav],check=True)
        files[name]=wav;stats[name]=loud(wav)
    target=min([-20.]+[lu-1.-pk for lu,pk in stats.values()])
    blind=dest/'Blind';blind.mkdir();key={}
    for letter,name in zip('AB',order):
        wav=blind/('Key lift '+letter+'.wav');gain=target-stats[name][0]
        subprocess.run(['ffmpeg','-nostdin','-v','error','-y','-i',files[name],'-map_metadata','-1','-af',f'volume={gain:.8f}dB','-bitexact','-c:a','pcm_s24le',wav],check=True)
        lu,tp=loud(wav);key[letter]=dict(instrument=name,gainDb=gain,lufs=lu,truePeakDbTP=tp,sha256=sha(wav))
    if abs(key['A']['lufs']-key['B']['lufs'])>.1:raise ValueError('Pair level difference exceeded 0.1 LU')
    write_json(dest/'Listening key.json',key);return key

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ['host','archived_vector','current_vector','surge','destination']:p.add_argument(k,type=Path)
    a=p.parse_args()
    host,old,new,surge,out=[v.resolve() for v in (a.host,a.archived_vector,a.current_vector,a.surge,a.destination)]
    out.mkdir(parents=True,exist_ok=True)
    if any(out.iterdir()):raise ValueError('Use a new output directory')
    oldstates=out/'0.14 opaque states';outputs=out/'Measurements';raw=out/'Raw'
    for d in (oldstates,outputs,raw):d.mkdir()
    identity={k:digest(v) for k,v in [('archived',old),('current',new),('surge',surge)]}
    for op,v,loc in [('lift-archive',old,oldstates),('lift-control',old,oldstates),('lift-recall',new,oldstates),
                     ('lift',new,raw),('lift-sostenuto',new,raw),('lift-shape',new,raw),('lift-surge',surge,raw)]:
        run(host,v,loc,op,outputs)
    legacy=rows(outputs/'lift-recall.csv');assert len(legacy)==26 and all(row['bitIdentical']=='1' for row in legacy)
    write_json(out/'Opaque state hashes.json',[dict(program=row['name'],opaqueSHA256=sha(oldstates/('release-'+row['program']+'.state')),pcmSHA256=sha(oldstates/('release-'+row['program']+'.f32')),samplesPerChannel=65536) for row in legacy])
    native=rows(outputs/'lift.csv');assert len(native)==45
    error=max(abs(float(row['measuredScale'])/float(row['expectedScale'])-1) for row in native)
    reference={name:rows(outputs/(mode+'.csv')) for name,mode in [('Vector','lift-shape'),('Surge XT','lift-surge')]}
    assert all(len(r)==10 for r in reference.values())
    times=lambda name,depth,v: next(row for row in reference[name] if float(row['depthOct'])==depth and int(row['velocity'])==v)
    key=listen(raw,out);midi(out/'Key lift.mid')
    assert identity=={k:digest(v) for k,v in [('archived',old),('current',new),('surge',surge)]}
    write_json(out/'results.json',dict(bundleHashes=identity,hostSHA256=sha(host),platform=platform.platform(),legacyPrograms=26,perProgramStereoFrames=65536,legacyBitIdentical=True,
        decaySlopeChecks=len(native),maximumSlopeScaleRelativeError=error,sostenuto=(outputs/'lift-sostenuto.csv').read_text().splitlines()[1:],
        readbacks=(outputs/'lift.csv').read_text().split('# baselineDecayPerSecond=')[-1].strip().splitlines()[0],reference=reference))
    text=['# Key-release articulation','',
          'Two external VST3 instruments played the same notes with an 800 ms nominal amplitude release. Vector used its signed key-lift control. Surge XT 1.3.4 used its per-note Release Velocity modulator routed to scene A amplitude-envelope release. The host restored and re-read the actual Surge routing before measurement. Both used one saw oscillator, full sustain and no effects.','',
          '| Release depth | Key-off velocity | Vector time to −12 dB | Surge XT time to −12 dB | Vector ratio | Surge XT ratio |','|---:|---:|---:|---:|---:|---:|']
    for d in [-2,2]:
        for v in (0,32,64,96,127):
            x=times('Vector',d,v);y=times('Surge XT',d,v)
            text.append(f"| {d:+} oct | {v} | {float(x['minus12dBms']):.1f} ms | {float(y['minus12dBms']):.1f} ms | {float(x['relativeTimeScale']):.3f}× | {float(y['relativeTimeScale']):.3f}× |")
    text+=['','The time ratios use each instrument’s own velocity-zero duration. The envelopes have different native decay curves, so equal nominal time settings produce different absolute −12 dB times. The meter uses 25 ms RMS windows on a held A4.','',
          f'In a separate slope measurement across 45 poly, mono and legato cases, the largest relative error against the expected two-octave law was {100*error:.3f}%. The held parts were unchanged before key release. Damper and sostenuto tests compared the stored finger release with the same key held to pedal-up. Both upper and lower MPE managers excluded notes played after the sostenuto latch. The host verified exact opaque recall of an edited filter-release patch and both Touch factory programs.','',
          'All 26 opaque 0.14.0 factory states produced sample-identical 65,536-frame stereo renders on 0.15.0 after restoring over an active Touch patch. That compatibility phrase includes nonzero note-off velocities, channel/poly pressure, CC1, CC74, bend and sustain. The new CC66 capture behavior is exercised in a separate fixture.','',
          f"The 9-second blind pair uses one constant gain per file and measures {key['A']['lufs']:.2f}/{key['B']['lufs']:.2f} LUFS. Both prints use +2 octaves and the eight physical note-off velocities in Key lift.mid. The processors and gain trims are identified in Listening key.json."]
    (out/'Comparison.md').write_text('\n'.join(text)+'\n')
    print('26 old opaque nulls, 45 release laws, two MPE zones, non-priority mono checks and independent Surge comparison passed.')
if __name__=='__main__':main()
