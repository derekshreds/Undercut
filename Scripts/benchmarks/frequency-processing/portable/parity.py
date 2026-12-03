"""Create deterministic four-channel input or compare native and cross-platform float prints."""
import argparse
import array
import hashlib
import json
import math
from pathlib import Path
import random
import sys


def fixture(path):
    randoms=random.Random(0x7FBB27)
    data=array.array('f')
    for i in range(65536):
        phase=2*math.pi*i/48000.
        gate=1 if i%12000<7800 else .06
        x=.16*math.sin(phase*1130)+.024*math.sin(phase*1234.5)+.01*randoms.uniform(-1.,1.)
        y=.083*math.sin(phase*1731.5+.28)
        key=.22*gate*math.sin(phase*(1550 if i<30000 else 1640))
        data.extend((x+y,.78*x-y,key,-.8*key))
    if sys.byteorder!='little':data.byteswap()
    with path.open('xb') as f:data.tofile(f)


def read(path):
    raw=path.read_bytes();data=array.array('f');data.frombytes(raw)
    if sys.byteorder!='little':data.byteswap()
    assert len(data)==4*2*65536
    return data,hashlib.sha256(raw).hexdigest()


def main():
    p=argparse.ArgumentParser(description=__doc__);cmd=p.add_subparsers(dest='command',required=True)
    gen=cmd.add_parser('fixture');gen.add_argument('file',type=Path)
    compare=cmd.add_parser('compare');compare.add_argument('reference',type=Path);compare.add_argument('candidate',type=Path);compare.add_argument('report',type=Path)
    a=p.parse_args()
    if a.command=='fixture':return fixture(a.file)
    x,h=read(a.reference);y,k=read(a.candidate);rates={}
    for n,rate in enumerate([44100,48000,96000,192000]):
        start=n*131072;end=start+131072
        differences=[float(v)-float(w) for v,w in zip(x[start:end],y[start:end])]
        assert all(map(math.isfinite,differences))
        rates[str(rate)]={'frames':65536,'peak_fs':max(map(abs,differences)), 'rms_fs':math.sqrt(sum(d*d for d in differences)/len(differences))}
    r={'reference_sha256':h,'candidate_sha256':k,'by_rate':rates}
    with a.report.open('x',encoding='utf-8') as f:json.dump(r,f,indent=2)
    print(r)
    assert max(c['peak_fs'] for c in rates.values())<2.e-5 and max(c['rms_fs'] for c in rates.values())<2.e-6

if __name__=='__main__':main()
