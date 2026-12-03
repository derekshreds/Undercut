#!/usr/bin/env python3
"""Verify the delivered house sessions from their editable scores, independent SMF reader and encoded masters/stems."""
import argparse
from array import array
from collections import Counter
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from uuid import uuid4
import xml.etree.ElementTree as ET

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'conductor'))
from exchange_audit import decode

SESSIONS={
    'Long Division':dict(bars=96,tempo=124,drop=256,breakdown=176,drums='Drum bus',bass='Bass bus',chords='Chord bus'),
    'Pocket Dial':dict(bars=96,tempo=126,drop=224,breakdown=168,drums='Floor',bass='Pocket bass',chords='Booth'),
    'Contratempo':dict(bars=88,tempo=124,drop=224,breakdown=168,drums='Drums',bass='Pressure',chords='Concrete air'),
}
def require(condition,detail):
    if not condition:raise RuntimeError(detail)
def load(path):return json.loads(path.read_text(encoding='utf-8-sig'))
def write(path,data):path.write_text(json.dumps(data,indent=2,ensure_ascii=False,allow_nan=False)+'\n',encoding='utf8')
def sha(path):
    h=hashlib.sha256()
    with path.open('rb') as f:
        for data in iter(lambda:f.read(1<<20),b''):h.update(data)
    return h.hexdigest()
def run(cmd):
    p=subprocess.run([str(x)for x in cmd],capture_output=True)
    if p.returncode:raise RuntimeError('Command failed: '+repr([str(x)for x in cmd])+'\n'+p.stderr.decode(errors='replace')[-2000:])
    return p
def half(n):return math.floor(n+.5)
def db(x):return 20.*math.log10(x) if x>0 else None
def riff(path):
    with path.open('rb') as f:
        header=f.read(12);require(header[:4]==b'RIFF' and header[8:]==b'WAVE',f'Not RIFF/WAVE: {path}')
        while True:
            c=f.read(8)
            if not c:break
            kind,size=struct.unpack('<4sI',c);start=f.tell()
            if kind==b'fmt ':
                desc=f.read(min(40,size));format_,channels,rate,_,alignment,bits=struct.unpack_from('<HHIIHH',desc)
                if format_==65534:format_=struct.unpack_from('<I',desc,24)[0]
            if kind==b'data':offset,bytes_=start,size
            f.seek(start+size+(size&1))
        require(bytes_%alignment==0 and offset+bytes_<=path.stat().st_size,'Incomplete WAV')
        return dict(format=format_,channels=channels,rate=rate,bits=bits,frames=bytes_//alignment,offset=offset,bytes=bytes_)
def pcm_hash(path,info):
    h=hashlib.sha256()
    with path.open('rb')as f:
        f.seek(info['offset']);remain=info['bytes']
        while remain:
            b=f.read(min(remain,1<<20));require(bool(b),'Unexpected WAV EOF');h.update(b);remain-=len(b)
    return h.hexdigest()
def measured(file,start=0.,duration=None):
    cmd=['ffmpeg','-nostdin','-nostats','-hide_banner','-ss',f'{start:.10f}','-i',file]
    if duration is not None:cmd+=['-t',f'{duration:.10f}']
    text=run(cmd+['-af','ebur128=peak=true,astats=reset=0','-f','null','-']).stderr.decode(errors='replace')
    def number(regex):
        val=re.findall(regex,text)
        require(bool(val),f'FFmpeg did not report {regex} for {file}')
        n=float(val[-1]);return n if math.isfinite(n) else None
    return {'integratedLUFS':number(r'\bI:\s*([-\d.inf]+) LUFS'),'rmsDBFS':number(r'RMS level dB:\s*([-\d.inf]+)'),
            'samplePeakDBFS':number(r'Peak level dB:\s*([-\d.inf]+)'),'truePeakDBTP':number(r'\bPeak:\s*([-\d.inf]+) dBFS')}
def slot_state(slot,root):
    ref=slot.get('samplerMedia')
    if ref:
        blocks=[]
        for digest in ref['parts']:
            f=root/'Sources'/'Instruments'/'Meridian'/(digest+'.samplepart')
            require(f.is_file() and sha(f)==digest,f'Absent or changed sampler part {digest}');blocks.append(f.read_bytes())
        sample=b''.join(blocks);require(len(sample)==ref['bytes'] and hashlib.sha256(sample).hexdigest()==ref['sha256'],'Reassembled sampler state differs from its receipt')
        return sample
    text=slot.get('state','')
    if not text:return b''
    n,enc=text.split('.',1);lookup={ch:i for i,ch in enumerate('.ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+')}
    data=bytearray();bits=0;acc=0
    for ch in enc:
        acc|=lookup[ch]<<bits;bits+=6
        if bits>=8:data.append(acc&255);acc>>=8;bits-=8
    require(len(data)==int(n),'Invalid collected processor state');return bytes(data)

def encode_slot_state(binary):
    encoded = []
    bits = 0
    pending = 0
    alphabet = '.ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+'
    for byte in binary:
        pending |= byte << bits
        bits += 8
        while bits >= 6:
            encoded.append(alphabet[pending & 63])
            pending >>= 6
            bits -= 6
    if bits:
        encoded.append(alphabet[pending])
    return f'{len(binary)}.' + ''.join(encoded)

def factory_slot(file, class_id, identifier, root_type):
    data = file.read_bytes()
    require(data.startswith(b'VST3') and data[8:40] == class_id.encode(), f'Unexpected VST3 class in {file.name}')
    table = struct.unpack_from('<Q', data, 40)[0]
    require(data[table:table + 4] == b'List', 'Missing preset directory')
    entries = struct.unpack_from('<I', data, table + 4)[0]
    rows = [struct.unpack_from('<4sQQ', data, table + 8 + i * 20) for i in range(entries)]
    _, at, size = next(row for row in rows if row[0] == b'Comp')
    magic, length = struct.unpack_from('<II', data, at)
    require(magic == 0x21324356 and length + 9 <= size and root_type.encode() in data[at:at + length + 9],
            f'Missing native {root_type} state')
    return {'identifier': identifier, 'state': encode_slot_state(data[at:at + length + 9]),
            'bypass': False, 'instanceId': uuid4().hex}

def change_parameter(slot, root, parameter, expected, value):
    data = slot_state(slot, root)
    magic, length = struct.unpack_from('<II', data)
    require(magic == 0x21324356 and length + 9 == len(data), 'Expected an Undercut XML state')
    state = ET.fromstring(data[8:8 + length])
    control = next((row for row in state.findall('PARAM') if row.attrib.get('id') == parameter), None)
    require(control is not None and abs(float(control.attrib['value']) - expected) < .001,
            f'The factory study did not author {parameter}')
    control.set('value', str(value))
    xml = ET.tostring(state, encoding='utf-8')
    slot['state'] = encode_slot_state(struct.pack('<II', magic, len(xml)) + xml + b'\0')

def guide(root,s):
    g=load(root/'Guides'/'Production.json');tracks={t['id']:t for t in s['tracks']};out=[];ids=set()
    require(g['manifest']=='Session.undercut' and g['name']==s['name'] and 5<=len(g['chapters'])<=7,'Chapter guide belongs to another project or has wrong size')
    for c in g['chapters']:
        require(c['id'] and c['id'] not in ids and c['body'].strip() and c['title'].strip(),'Invalid/duplicate chapter');ids.add(c['id'])
        require(0<=c['startBeat']<c['endBeat']<=s['bars']*4 and c['tracks'] and all(i in tracks for i in c['tracks']),'Dangling chapter channel or range')
        eligible=[region for i in c['tracks'] for region in tracks[i]['clips']if region['beat']<c['endBeat'] and region['beat']+region['length']>c['startBeat']]
        require(eligible or any(tracks[i]['type']in ('group','return')for i in c['tracks']),'Chapter addresses an empty range')
        d={'title':c['title'],'bars':[int(c['startBeat']/4)+1,int(c['endBeat']/4)],'tracks':[tracks[i]['name']for i in c['tracks']]}
        if c['focusTrack']:
            require(c['focusTrack']in tracks,'Dangling focus channel');t=tracks[c['focusTrack']];d['focusTrack']=t['name']
            special=c['parameter'] in ('track:volume','track:pan','clip:notes')
            if special:
                d['control']=c['parameter']
                if c['parameter']=='track:volume':require(t['automation'],'Volume chapter has no envelope')
                elif c['parameter']=='track:pan':require(t['panAutomation'],'Pan chapter has no envelope')
                else:require(any(v.get('notes') for v in t['clips'] if v['beat']<c['endBeat'] and v['beat']+v['length']>c['startBeat']),'Notes chapter has no MIDI performance')
            if c['instance']:
                slots=[t['instrumentPlugin'],*t['inserts'],*t['postFx']]
                match=[slot for slot in slots if slot.get('instanceId')==c['instance']]
                require(len(match)==1,'Dangling or ambiguous chapter processor');slot=match[0];d['device']=slot['identifier']
                if c['parameter'] and not special:
                    p=c['parameter'];raw=slot_state(slot,root)
                    if slot['identifier']=='meridian':
                        fields=['Gain','Pan','Tune','Attack','Decay','Sustain','Release','Velocity','Gate','Reverse','Choke','Output']
                        controls=['masterGain',*[f'pad{k}{field}' for k in range(1,17) for field in fields],'keyboardMode','sourcePad','rootNote']
                        offset=len(raw)-32-4*(1+len(controls))
                        require(raw.startswith(b'UNDCMER1') and hashlib.sha256(raw[:-32]).digest()==raw[-32:] and struct.unpack_from('<I',raw,offset)[0]==len(controls),'Invalid Meridian parameter state')
                        require(p in controls,f'Unknown Meridian control {p}')
                        normalized=struct.unpack_from('<f',raw,offset+4+4*controls.index(p))[0]
                        require(0.<=normalized<=1.,'Invalid saved Meridian parameter')
                    else:
                        require(raw[:4]==b'VC2!',f'Expected native parameter state in {t["name"]}')
                        xml=ET.fromstring(raw[8:8+struct.unpack_from('<I',raw,4)[0]].rstrip(b'\0'))
                        require(p in {v.get('id') for v in xml.iter('PARAM')},f'Missing control {t["name"]} / {p}')
                    lanes=[l for l in t['parameterLanes']if l['instanceId']==c['instance'] and l['parameterId']==p]
                    d['parameter']=p;d['automated']=any(l['enabled'] and l['points']for l in lanes)
            else:require(not c['parameter'] or special,'Parameter without a processor')
        out.append(d)
    return out
def midi_events(path):
    fmt,ppq,tracks=decode(path);result={}
    for tr in tracks:
        names=[e.payload.decode('utf8')for e in tr if e.status==255 and e.kind==3];name=names[0]if names else path.stem
        require(name not in result,'Duplicate MIDI track name '+name)
        messages=[(e.tick,e.status,*e.payload)for e in tr if e.status<240]
        result[name]=(messages,tr[-1].tick)
    return fmt,ppq,result
def verify_notes(t,events,ppq):
    encoded=Counter((e[0],e[1]>>4,e[1]%16+1,e[2],e[3])for e in events if e[1]>>4 in (8,9))
    want=Counter();notes=0
    for c in t['clips']:
        for n in c.get('notes',[]):
            on=c['beat']+n['beat'];off=min(c['beat']+c['length'],on+n['length'])
            if off<=on or n['velocity']<=0:continue
            ch=n.get('channel',1);pitch=n['pitch']
            want[(half(on*ppq),9,ch,pitch,max(1,half(n['velocity']*127)))]+=1
            want[(half(off*ppq),8,ch,pitch,half(n.get('releaseVelocity',0)*127))]+=1;notes+=1
    missing=want-encoded;extra=encoded-want
    require(not missing and not extra,f'{t["name"]} score/SMF mismatch: {list(missing)[:3]}, extra {list(extra)[:3]}')
    controls=Counter()
    for clip in t['clips']:
        for event in clip.get('midiControls',[]):
            kind,channel,value=event['type'],event.get('channel',1),event['value']
            number=event.get('number',0)
            channel_bytes={'cc':(0xb0+channel-1,number,value),
                           'pitchBend':(0xe0+channel-1,value&127,value>>7),
                           'channelPressure':(0xd0+channel-1,value),
                           'polyPressure':(0xa0+channel-1,number,value)}
            controls[(half((clip['beat']+event['beat'])*ppq),*channel_bytes[kind])]+=1
    require(not controls-Counter(events),f'Missing written expression in {t["name"]}')
    require(notes>0,'Empty authored MIDI part')
    return notes
def check_midi(root,s,app,out):
    midi=[t for t in s['tracks']if t['type']=='midi'];by_name={t['name']:t for t in midi};q={}
    for source in sorted((root/'Sources/MIDI').glob('*.mid')):
        fmt,ppq,tracks=midi_events(source);details={}
        for name,(events,last) in tracks.items():
            if name in by_name:details[name]=verify_notes(by_name[name],events,ppq)
            elif name!='Conductor'and events:
                # Long Division's additional acoustic piano notation maps each note to its corresponding felt sample.
                require(s['name']=='Long Division'and 'piano' in source.stem.lower(),'Unknown recorded MIDI performance '+name)
                piano=next(t for t in s['tracks']if t['name']=='Close piano')
                written=Counter((half(c['beat']*ppq),int(Path(c['file']).stem.split()[-1]))for c in piano['clips'])
                messages=Counter((e[0],e[2])for e in events if e[1]>>4==9 and e[3]>0)
                require(written==messages,'Piano notation does not match the actual multitrack sample strikes');details[name]=sum(messages.values())
        q[source.name]={'format':fmt,'ppq':ppq,'noteOns':details}
    represented={x for f in q.values()for x in f['noteOns']}
    require(all(t['name']in represented for t in midi),'A source MIDI track has no collected performance')
    full=out/(s['name']+' - complete score.mid')
    run([app,'--export-midi-arrangement',root/'Session.undercut','--output',full])
    fmt,ppq,tracks=midi_events(full);require(fmt==1 and len(tracks)==len(midi)+1,'Incomplete multi-track SMF')
    for t in midi: verify_notes(t,tracks[t['name']][0],ppq)
    require(all(end==s['bars']*4*ppq for _,end in tracks.values()),'Full arrangement SMF length mismatch')
    return {'files':q,'completePerformanceTracks':len(midi),'completeScoreSHA256':sha(full),'division':ppq,'endTick':s['bars']*4*ppq}
def timing(s):
    tracks={t['name']:t for t in s['tracks']};report={}
    if s['name']=='Long Division':
        t=tracks['Horizon saws'];groups=bars=0
        for c in t['clips']:
            if c['name'] not in ('Open water','Long division'):continue
            for bar in range(int(c['length']/4)):
                actual=Counter(n['beat']-4*bar for n in c['notes'] if bar*4<=n['beat']<(bar+1)*4)
                absolute=int(c['beat']/4)+bar
                expected=[0]if absolute in (39,63)or bar%4==3 else[0,2.5]if bar%2==0 else[0,1.5]
                require(actual==Counter({v:4 for v in expected}),f'Long Division chord attack/roll changed in bar {absolute+1}: {actual}')
                groups+=len(actual);bars+=1
        require(bars>=32,'Missing main arrangement bars');report={'stackedChordAttacks':groups,'barsChecked':bars,'maxChordRollTicks':0}
    if s['name']=='Pocket Dial':
        t=tracks['Booth stabs'];worst=0
        for c in t['clips']:
            for n in c['notes']:
                residual=abs(n['beat']-round(n['beat']*4)/4);worst=max(worst,residual)
        require(worst<.0021,'Supporting chord timing drifted');report['maxSupportingChordSpreadMs']=1000*60/s['bpm']*worst
        bass=tracks['Pocket bass'];positions=[c['beat']+n['beat']for c in bass['clips']for n in c['notes']if 224<=c['beat']+n['beat']<256]
        require(len(positions)>=30 and sum(.02<(x*4-round(x*4))/4<.06 for x in positions)>=8,'Missing played bass swing')
        report['returnBassNotes']=len(positions)
    if s['name']=='Contratempo':
        t=tracks['Rubber bass'];ids={l['parameterId'] for l in t['parameterLanes'] if l['enabled'] and len(l['points'])>20}
        require({'cutoff','ampAttack','ampSustain'}<=ids and all(len(tracks[k]['automation'])>300 for k in ('Low pressure','Rubber bass')),'Missing performed bass motion')
        bends=sum(1 for c in t['clips'] for m in c.get('midiControls',[])if m.get('type')=='pitchBend')
        require(bends>=8,'Missing bend articulations');report.update(automatedBassControls=sorted(ids),bendEvents=bends)
    return report
def envelope(path,start,duration,bpm):
    p=run(['ffmpeg','-nostdin','-v','error','-ss',f'{start:.10f}','-i',path,'-t',f'{duration:.10f}','-af','pan=mono|c0=0.5*c0+0.5*c1','-ar','48000','-f','f32le','-'])
    a=array('f');a.frombytes(p.stdout)
    if sys.byteorder!='little':a.byteswap()
    energies=[0.]*16;count=[0]*16
    for i,x in enumerate(a):
        j=min(15,int((i/48000*bpm/60%1)*16));energies[j]+=x*x;count[j]+=1
    level=[db(math.sqrt(v/n))for v,n in zip(energies,count)];imax=max(range(16),key=lambda i:energies[i]/count[i])
    return {'rmsDBFSInSixteenthsOfBeat':level,'loudestPhase':(imax+.5)/16,'riseFromDownbeatDB':level[imax]-level[0] if level[0]is not None else None}
def null_feeds(paths,reference):
    cmd=['ffmpeg','-nostdin','-hide_banner','-nostats']
    for f in [*paths,reference]:cmd+=['-i',f]
    mix=''.join(f'[{i}:a]'for i in range(len(paths)))+f'amix=inputs={len(paths)}:normalize=0:duration=shortest[s];[{len(paths)}:a]volume=-1[n];[s][n]amix=inputs=2:normalize=0:duration=shortest,astats=reset=0'
    p=run(cmd+['-filter_complex',mix,'-f','null','-']);values=re.findall(r'Peak level dB:\s*([-\d.inf]+)',p.stderr.decode(errors='replace'));require(values,'Missing PCM sum result')
    residual=10**(float(values[-1])/20)
    require(residual<1.e-6,f'Master input summation residual {residual}')
    return residual
def song(root,app,out,settings=None,timing_check=timing):
    manifest=root/'Session.undercut';s=load(manifest);name=s['name'];cfg=settings if settings is not None else SESSIONS[name];beats=s['bars']*4;bpm=s['bpm'];q=60/bpm
    require(s['bars']==cfg['bars'] and bpm==cfg['tempo'] and s['bars']>80 and s['songStart']==0 and s['songEnd']==beats,'Song timeline or tempo changed')
    regions=s['sections'];require(regions[0]['beat']==0 and len(regions)>=6 and regions[-1]['beat']<beats,'Missing section boundaries')
    master=root/'Mixdowns'/(name+'.wav');compressed=root/'Mixdowns'/(name+'.mp3');require(compressed.is_file(),'Missing listening MP3');meta=riff(master)
    expected=half(beats*q*s['renderRate'])+half(s['exportTailSeconds']*s['renderRate'])
    require((meta['format'],meta['channels'],meta['rate'],meta['bits'],meta['frames'])==(1,2,48000,24,expected),'Master format/arrangement length mismatch')
    frames=meta['frames'];report={'bars':s['bars'],'bpm':bpm,'masterFrames':frames,'timelineSeconds':beats*q,'tailSeconds':s['exportTailSeconds'],'sections':[r['name'] for r in regions],
        'masterPCMSha256':pcm_hash(master,meta),'mp3Sha256':sha(compressed),'master':measured(master),'beginning':measured(master,0,8*q),
        'lastTwoBars':measured(master,(beats-8)*q,8*q),'breakdown':measured(master,cfg['breakdown']*q,16*q),'return':measured(master,cfg['drop']*q,32*q),
        'guide':guide(root,s),'midi':check_midi(root,s,app,out),'timing':timing_check(s)}
    require(all(report[k]['rmsDBFS'] is not None and report[k]['rmsDBFS']>-65 for k in ('beginning','lastTwoBars','return','breakdown')),'Long arrangement contains an empty measured section')
    require(report['return']['integratedLUFS']-report['breakdown']['integratedLUFS']>2.,'Breakdown does not contrast with the returning full groove')
    require(report['master']['truePeakDBTP']<=-.5,'Master lost its peak margin')
    stemdir=root/'Stems'/'Master feeds';st=load(stemdir/'Stems.json')
    require(st['sameRenderPass'] and st['stemSet']=='master-feeds'and not st['masterProcessingIncluded'] and st['sampleRate']==48000 and st['bitDepth']==32,'Expected simultaneous unmastered float32 master feeds')
    ids={t['id']for t in s['tracks'] if not t.get('outputId')};require(ids=={t['id']for t in st['tracks']},'Stem set differs from master-input routing')
    paths={t['name']:stemdir/t['file']for t in st['tracks']};ref=stemdir/st['preMasterReference']
    for f in [*paths.values(),ref]:
        d=riff(f);require((d['format'],d['channels'],d['rate'],d['bits'],d['frames'])==(3,2,48000,32,frames),f'Stem format/extent mismatch for {f}')
    report['maximumStemSumResidualFS']=null_feeds(list(paths.values()),ref)
    report['manifestSha256']=sha(manifest)
    report['stemReceiptSha256']=sha(stemdir/'Stems.json')
    report['samplerStates']={}
    for t in s['tracks']:
        slot=t.get('instrumentPlugin',{})
        if slot.get('identifier') in ('meridian','builtin:meridian'):
            state=slot_state(slot,root)
            require(state.startswith(b'UNDCMER1'),'Unexpected Meridian state format')
            report['samplerStates'][t['name']]={'sha256':hashlib.sha256(state).hexdigest(),'bytes':len(state),'storedParts':len(slot.get('samplerMedia',{}).get('parts',[]))}
    mp3=run(['ffprobe','-v','error','-of','json','-show_entries','format=duration:stream=channels,codec_name,sample_rate',compressed])
    stream=json.loads(mp3.stdout)
    require(stream['streams'][0]['codec_name']=='mp3' and stream['streams'][0]['channels']==2 and abs(float(stream['format']['duration'])-frames/48000)<.15,'Listening copy length/format mismatch')
    report['mp3Seconds']=float(stream['format']['duration'])
    levels={n:measured(f,cfg['drop']*q,32*q)for n,f in paths.items()}
    report['groupedReturnStems']=levels
    low,drums=(levels[cfg[k]]for k in ('bass','drums'));chords=levels.get(cfg.get('chords'))
    require(low['rmsDBFS'] is not None and abs(low['rmsDBFS']-drums['rmsDBFS'])<9.,'Bass and drum energy diverged by more than 9 dB RMS')
    if name=='Contratempo' or cfg.get('measurePulse'):
        if chords is not None:require(chords['rmsDBFS']is None or chords['rmsDBFS']<-80,'Breakdown harmony leaked into the return')
        eb=envelope(paths[cfg['bass']],cfg['drop']*q,32*q,bpm);ed=envelope(paths[cfg['drums']],cfg['drop']*q,32*q,bpm)
        require(.35<=eb['loudestPhase']<=.72 and eb['riseFromDownbeatDB']>9. and ed['loudestPhase']<.20,'Bass/kick phase relationship changed')
        report['bassEnvelope']=eb;report['drumEnvelope']=ed
    else:
        require(chords['rmsDBFS'] is not None and -13.<chords['rmsDBFS']-drums['rmsDBFS']<3.5,'Harmonic bus no longer supports the groove')
    # Only the authored inputs are physically copied. The new-location master must match the delivered PCM.
    with tempfile.TemporaryDirectory(prefix='Undercut house relocation ',dir=out)as temp:
        relocated=Path(temp)/'Moved session';shutil.copytree(root,relocated,ignore=shutil.ignore_patterns('Stems','Mixdowns'))
        moved=Path(temp)/'New print.wav';run([app,'--render-project',relocated/'Session.undercut','--output',moved])
        n=riff(moved);digest=pcm_hash(moved,n);require(n['frames']==frames and digest==report['masterPCMSha256'],'Relocated project changed the decoded master')
        report['relocatedMasterPCMIdentical']=True
    return report
def main():
    cli=argparse.ArgumentParser(description=__doc__);cli.add_argument('app',type=Path);cli.add_argument('projects',type=Path);cli.add_argument('output',type=Path)
    a=cli.parse_args();app=a.app.resolve();root=a.projects.resolve();out=a.output.resolve();out.mkdir(parents=True,exist_ok=False)
    require(shutil.which('ffmpeg') and shutil.which('ffprobe'),'FFmpeg and FFprobe are required for independent audio decoding and measurement.')
    results={}
    for name in SESSIONS:
        print('Checking '+name,flush=True);results[name]=song(root/name,app,out);write(out/(name+'.json'),results[name])
    write(out/'Results.json',results)
    rows=['# House session qualification','','All three working project copies re-rendered to the same complete stereo PCM as their delivered masters. The raw MIDI parser verified each authored note-on, velocity, key release and time in the exported performances.','',
          '| Song | Bars | BPM | Program LUFS | Maximum true peak | Breakdown / return LUFS | Drums / bass / harmony return RMS (dBFS) |','|---|---:|---:|---:|---:|---:|---:|']
    for name,r in results.items():
        cfg=SESSIONS[name];levels=r['groupedReturnStems'];group=lambda k:'silent'if levels[cfg[k]]['rmsDBFS']is None else f"{levels[cfg[k]]['rmsDBFS']:.1f}"
        rows.append(f"| {name} | {r['bars']} | {r['bpm']} | {r['master']['integratedLUFS']:.1f} | {r['master']['truePeakDBTP']:.1f} dBTP | {r['breakdown']['integratedLUFS']:.1f} / {r['return']['integratedLUFS']:.1f} | {group('drums')} / {group('bass')} / {group('chords')} |")
    c=results['Contratempo'];rows+=['',f"Across the same 32 quarter notes and 16 phase bins, Contratempo’s loudest grouped bass bin is centered {100*c['bassEnvelope']['loudestPhase']:.1f}% into the quarter note. Its rise from the first phase bin is {c['bassEnvelope']['riseFromDownbeatDB']:.1f} dB. The drums crest {100*c['drumEnvelope']['loudestPhase']:.1f}% into the beat.",
            '',f"Long Division contains {results['Long Division']['timing']['stackedChordAttacks']} simultaneous four-note saw attacks across both main sections; their MIDI onset spread is zero ticks.",
            '', 'The report compares the same eight-bar return region within each song. The breakdown and return are separate musical passages. Loudness and timing measurements describe the supplied audio; the accompanying listening files let producers judge the balance.']
    (out/'Qualification.md').write_text('\n'.join(rows)+'\n',encoding='utf8')
if __name__=='__main__':main()
