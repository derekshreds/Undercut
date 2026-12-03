#!/usr/bin/env python3
"""Generate the portable archive name table from Unicode 17 full (C and F) folds."""
import argparse
import hashlib
from pathlib import Path

def generate(source, destination):
    blob=source.read_bytes()
    assert blob.startswith(b'# CaseFolding-17.0.0.txt')
    rows=[]
    for line in blob.decode('utf8').splitlines():
        line=line.split('#')[0].strip()
        if not line:continue
        code,kind,output,*_=map(str.strip,line.split(';'))
        if kind in ('C','F'):rows.append((int(code,16),[int(v,16) for v in output.split()]))
    rows.sort()
    ranges=[];expanded=[]
    i=0
    while i<len(rows):
        code,target=rows[i];i+=1
        if len(target)>1:
            assert len(target)<=3
            expanded.append((code,*target,*[0]*(3-len(target))));continue
        delta=target[0]-code;end=code;step=1
        if i<len(rows):
            point,m=rows[i]
            if len(m)==1 and m[0]-point==delta and point-code in (1,2):step=point-code
        while i<len(rows):
            point,m=rows[i]
            if len(m)!=1 or point-end!=step or m[0]-point!=delta:break
            end=point;i+=1
        ranges.append((code,end,delta,step))
    with destination.open('w') as f:
        f.write('// Unicode 17.0.0 full case-fold mappings (C and F). See Unicode-LICENSE.txt.\n')
        f.write('// Source https://www.unicode.org/Public/17.0.0/ucd/CaseFolding.txt\n')
        f.write('// SHA-256 '+hashlib.sha256(blob).hexdigest()+'\n')
        f.write('// Generated with Scripts/benchmarks/project-package/generate_casefold.py.\n')
        f.write('#pragma once\n#include <cstdint>\nnamespace undercut::pack::unicode\n{\nstruct Range { std::uint32_t first,last;std::int32_t delta;unsigned step; };\ninline constexpr Range ranges[]{\n')
        for a,b,d,k in ranges:f.write(f'    {{0x{a:x},0x{b:x},{d},{k}}},\n')
        f.write('};\nstruct Expansion {std::uint32_t input,output[3];};\ninline constexpr Expansion expansions[]{\n')
        for a,b,c,d in expanded:f.write(f'    {{0x{a:x},{{0x{b:x},0x{c:x},0x{d:x}}}}},\n')
        f.write('};\n}\n')
    print(len(rows),'mappings;',len(ranges),'ranges;',len(expanded),'expansions')
if __name__=='__main__':
    args=argparse.ArgumentParser();args.add_argument('source',type=Path);args.add_argument('header',type=Path);a=args.parse_args();generate(a.source,a.header)
