#!/usr/bin/env python3
"""Independent RIFF decoding, deterministic format/error cases and musical null for Tide Render."""
from pathlib import Path
from array import array
import argparse, hashlib, json, math, os, shutil, signal, struct, subprocess, sys, tempfile, time

OPTIONS = ['--target','-22','--offset','5','--boost','9','--cut','11','--response','360',
           '--gate','-56','--hold','500','--amount','90','--trim','-1.5']
NAMES = {'Target level':-22,'Level above bed':5,'Maximum boost':9,'Maximum cut':11,
         'Response time':360,'Activity threshold':-56,'Pause hold':500,'Ride amount':90,
         'Output trim':-1.5,'Target source':1}
MAIN = 'Lanterne - pièce.wav'
KINDS = [(1,16,1),(1,24,2),(1,32,2),(3,32,1),(3,32,2)]
def digest(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def dump(p, v): p.write_text(json.dumps(v, indent=2)+'\n')
def riff(chunks):
    body=b'WAVE'+b''.join(k+struct.pack('<I',len(b))+b+b'\0'*(len(b)%2) for k,b in chunks)
    return b'RIFF'+struct.pack('<I',len(body))+body
def wave(fmt,bits,nch,sr,payload,ext=False):
    align=nch*(bits//8)
    f=struct.pack('<HHIIHH',65534 if ext else fmt,nch,sr,align*sr,align,bits)
    if ext: f+=struct.pack('<HHII',22,bits,4 if nch==1 else 3,fmt)+bytes.fromhex('00001000800000aa00389b71')
    return riff([(b'JUNK',b'odd'),(b'fmt ',f),(b'data',payload)])
def read(p):
    b=p.read_bytes();assert b[:4] in (b'RIFF',b'RF64') and b[8:12]==b'WAVE'
    pos=12
    while pos<len(b):
        k,n=struct.unpack_from('<4sI',b,pos);pos+=8
        if k==b'fmt ':
            fmt,c,r,_,_,w=struct.unpack_from('<HHIIHH',b,pos)
            if fmt==65534: fmt=struct.unpack_from('<I',b,pos+24)[0]
        if k==b'data': raw=b[pos:pos+n]
        pos+=n+n%2
    a=array('f')
    if fmt==3:
        a.frombytes(raw)
        if sys.byteorder!='little': a.byteswap()
    elif w in (16,32): a.extend(x[0]/2**(w-1) for x in struct.iter_unpack('<h' if w==16 else '<i',raw))
    else:
        a.extend(((u[0]|u[1]<<8|u[2]<<16)-(1<<24 if u[2]&128 else 0))/8388608 for u in struct.iter_unpack('BBB',raw))
    return c,r,a
def prepare(args):
    out,project=args.output,args.project
    inp=out/'inputs';inp.mkdir(parents=True,exist_ok=False);(out/'windows').mkdir()
    shutil.copy2(args.exe,inp/'tide.exe')
    sources={MAIN:project/'Sources/Recordings/Lantern - room pass.wav','Felt bed.wav':next((project/'Stems').rglob('02 Felt underlay.wav'))}
    for name,p in sources.items(): shutil.copy2(p,inp/name)
    identifiers={}
    for fmt,w,c in KINDS:
        name=f'f{fmt}-{w}-{c}.wav'
        v=[0,.5,-.5,.25,-.25,1+(.25 if fmt==3 else -2**(1-w)),-1]*(2*c)
        data=b''.join(struct.pack('<f',x) if fmt==3 else int(x*2**(w-1)).to_bytes(w//8,'little',signed=True) for x in v)
        (inp/name).write_bytes(wave(fmt,w,c,44100,data,(w,c)==(32,2)))
        identifiers[name]=v
    (inp/'corrupt.wav').write_bytes((inp/'f1-24-2.wav').read_bytes()[:-7])
    (inp/'nonfinite.wav').write_bytes(wave(3,32,1,48000,struct.pack('<10000f',*([.5]*9999+[math.nan]))))
    bad=bytearray((inp/'f1-24-2.wav').read_bytes());at=bad.index(b'fmt ')+8;struct.pack_into('<H',bad,at+12,1)
    (inp/'bad-width.wav').write_bytes(bad)
    tiny=(inp/'f1-16-1.wav').read_bytes()
    at=tiny.index(b'data');data=tiny[at+8:]
    fmt=tiny.index(b'fmt ');form=tiny[fmt:fmt+24]
    ds=struct.pack('<4sIQQQI',b'ds64',28,4+36+len(form)+8+len(data),len(data),len(data)//2,0)
    (inp/'rf64.wav').write_bytes(b'RF64'+b'\xff'*4+b'WAVE'+ds+form+b'data'+b'\xff'*4+data)
    identifiers['rf64.wav']=identifiers['f1-16-1.wav'];dump(out/'formats.json',identifiers)
    dump(out/'sources.json',{n:{'path':str(p),'sha256':digest(p)} for n,p in sources.items()})
    c,rate,main=read(inp/MAIN);bc,br,bed=read(inp/'Felt bed.wav');assert c==bc==2 and rate==br==48000
    n=len(main)//2;raw=array('f',[0])*(n*4)
    raw[0::4]=main[0::2];raw[1::4]=main[1::2]
    common=min(len(main),len(bed))//2
    raw[2:common*4:4]=bed[0:common*2:2];raw[3:common*4:4]=bed[1:common*2:2]
    with (out/'host-input.f32').open('wb') as f: raw.tofile(f)
    dump(out/'host.json',dict(rate=rate,main=2,bed=2,blocks=[19,128,511,73,1024],program=0,settings=NAMES,events=[]))
def cases():
    return [('lantern',['--input','I/'+MAIN,'--bed','I/Felt bed.wav','--output','O/Lantern - montée.wav',*OPTIONS],0),
        *[(f'format-{name}',['--input','I/'+name,'--output','O/'+name,'--amount','0'],0) for name in [f'f{f}-{b}-{c}.wav' for f,b,c in KINDS]+['rf64.wav']],
        ('no-clobber',['--input','I/'+MAIN,'--output','O/Lantern - montée.wav'],1),
        ('same-input',['--input','I/'+MAIN,'--output','I/'+MAIN],1),
        *[(name,['--input','I/'+name+'.wav','--output','O/'+name+'-rejected.wav'],1) for name in ['corrupt','nonfinite','bad-width']],
        ('rate-mismatch',['--input','I/'+MAIN,'--bed','I/f1-16-1.wav','--output','O/wrong-rate.wav'],1),
        ('invalid-option',['--input','I/'+MAIN,'--output','O/wrong-option.wav','--gate','nan'],1)]
def mac(args):
    out=args.output;inp=out/'inputs';dest=out/'mac';dest.mkdir();results={}
    rendered=dest/'Lantern - montée.wav'
    for tag,cmd,status in cases():
        normalized=[str(inp/a[2:]) if a.startswith('I/') else str(dest/a[2:]) if a.startswith('O/') else a for a in cmd]
        p=subprocess.run([args.tool,*normalized],capture_output=True,text=True)
        results[tag]={'exit':p.returncode,'message':(p.stdout+p.stderr).strip()}
        assert p.returncode==status,(tag,p.stderr)
        if tag=='lantern': saved=digest(rendered)
        elif tag=='no-clobber': assert digest(rendered)==saved
    assert not list(dest.glob('.tide-render-*'))
    # A sparse long input makes the cancellation independent of a short test fixture's render speed.
    with tempfile.TemporaryDirectory(dir=out) as td:
        td=Path(td);src=td/'long.wav';n=32000000;payload=n*4
        with src.open('wb') as f:
            f.write(b'RIFF'+struct.pack('<I',36+payload)+b'WAVEfmt '+struct.pack('<IHHIIHH',16,3,1,48000,192000,4,32)+b'data'+struct.pack('<I',payload));f.truncate(44+payload)
        process=subprocess.Popen([args.tool,'--input',src,'--output',td/'canceled.wav'],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        for _ in range(2000):
            if any(p.stat().st_size>16384 for p in td.glob('.tide-render-*/audio.wav')): break
            time.sleep(.001)
        process.send_signal(signal.SIGINT);_,err=process.communicate(timeout=15)
        assert process.returncode==130 and not (td/'canceled.wav').exists() and not list(td.glob('.tide-render-*'))
        results['mid-render-interrupt']={'exit':process.returncode,'message':err.decode().strip()}
    dump(out/'mac-checks.json',results)
def wine_script(args):
    import shlex
    lines=['set -eu','export WINEDEBUG=-all','WINE=/usr/lib/wine/wine64']
    for tag,cmd,expected in cases():
        a=['Z:/inputs/'+v[2:] if v.startswith('I/') else 'Z:/out/'+v[2:] if v.startswith('O/') else v for v in cmd]
        lines+=['status=0', '$WINE Z:/inputs/tide.exe '+' '.join(map(shlex.quote,a))+' || status=$?',
                'echo '+shlex.quote(tag)+' "$status"',f'test "$status" -eq {expected}']
        if tag=='lantern': lines+=['initial=$(sha256sum "/out/Lantern - montée.wav")']
        if tag=='no-clobber': lines+=['test "$initial" = "$(sha256sum \"/out/Lantern - montée.wav\")"']
    (args.output/'inputs'/'check.sh').write_text('\n'.join(lines)+'\n')
def compare(args):
    out=args.output;inp=out/'inputs';files=json.loads((out/'formats.json').read_text())
    receipts={}
    for platform in ['mac','windows']:
        d=out/platform
        assert not list(d.glob('.tide-render-*')) and not list(d.glob('*-rejected.wav')) and not list(d.glob('wrong-*.wav'))
        for name in files:
            c,r,values=read(d/name);assert r==44100
            ref=array('f',files[name]);assert values==ref,(platform,name)
        c,sr,w=read(d/'Lantern - montée.wav');assert c==2 and sr==48000
        receipts[platform]={'frames':len(w)//2,'sha256':digest(d/'Lantern - montée.wav')}
    m=read(out/'mac'/'Lantern - montée.wav')[2];w=read(out/'windows'/'Lantern - montée.wav')[2]
    h=array('f');h.frombytes((out/'hosted.f32').read_bytes());assert len(m)==len(w)==len(h)
    def diff(a,b):
        e=[float(x)-y for x,y in zip(a,b)]
        return {'peak_abs':max(map(abs,e)),'rms':math.sqrt(sum(x*x for x in e)/len(e)),'differing_samples':sum(x!=0 for x in e)}
    receipts['mac_vs_windows']=diff(m,w);receipts['mac_vs_vst3']=diff(m,h);receipts['windows_vs_vst3']=diff(w,h)
    assert max(receipts[k]['peak_abs'] for k in ['mac_vs_windows','mac_vs_vst3','windows_vs_vst3'])<2.e-6,receipts
    receipts['rider_vs_dry']=diff(m,read(inp/MAIN)[2]);assert receipts['rider_vs_dry']['peak_abs']>.05
    for n,v in json.loads((out/'sources.json').read_text()).items():assert digest(inp/n)==v['sha256']==digest(Path(v['path']))
    dump(out/'Summary.json',receipts);print(json.dumps(receipts,indent=2))
def main():
    ap=argparse.ArgumentParser();sub=ap.add_subparsers(dest='op',required=True)
    for key,extra in [('prepare',['project','exe']),('mac',['tool']),('wine-script',[]),('compare',[])]:
        p=sub.add_parser(key);p.add_argument('output',type=Path)
        for c in extra:p.add_argument(c,type=Path)
    a=ap.parse_args();{'prepare':prepare,'mac':mac,'wine-script':wine_script,'compare':compare}[a.op](a)
if __name__=='__main__':main()
