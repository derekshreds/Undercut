#!/usr/bin/env python3
"""Check every restored project byte against its portable ZIP and independent receipt calculation."""
from argparse import ArgumentParser
from pathlib import Path
from zipfile import ZipFile
import hashlib
import json

def digest(stream):
    h=hashlib.sha256()
    for block in iter(lambda:stream.read(1<<20),b''):h.update(block)
    return h.hexdigest()
def file_hash(path):
    with path.open('rb') as f:return digest(f)
def main():
    parser=ArgumentParser(description=__doc__)
    for arg in ['archive','restored','result']:parser.add_argument(arg,type=Path)
    parser.add_argument('--original',type=Path)
    a=parser.parse_args()
    with ZipFile(a.archive) as archive:
        bad=archive.testzip()
        if bad:raise ValueError(f'ZIP CRC mismatch in {bad}')
        raw=archive.read('Undercut/Receipt.tsv').decode('utf-8').splitlines()
        entries={}
        for row in raw[4:]:
            size,sha,name=row.split('\t');entries[name]=(int(size),sha)
        if len(entries)+1!=len(archive.infolist()):raise ValueError('Receipt does not identify every member')
        project={}
        for name,(size,sha) in entries.items():
            with archive.open(name) as f:
                if digest(f)!=sha:raise ValueError(f'Independent package hash mismatch for {name}')
            if name.startswith('Project/'):
                project[name[8:]]=(size,sha)
        actual={p.relative_to(a.restored).as_posix():p for p in a.restored.rglob('*') if p.is_file()}
        if actual.keys()!=project.keys():raise ValueError('Restored project tree differs from archive')
        checked=[];original_changes=[]
        for k,(size,sha) in project.items():
            p=actual[k]
            if p.stat().st_size!=size or file_hash(p)!=sha:raise ValueError(f'Restored bytes differ for {k}')
            checked.append({'path':k,'bytes':size,'sha256':sha})
            if a.original and (not(a.original/k).is_file() or file_hash(a.original/k)!=sha):original_changes.append(k)
        summary={'profile':raw[2].split('\t')[1],'archiveSha256':file_hash(a.archive),'archiveBytes':a.archive.stat().st_size,
                 'allDecodedMemberHashesMatch':True,'allRestoredBytesMatch':True,'projectFiles':len(checked),
                 'projectBytes':sum(x['bytes']for x in checked),'sourceFilesDifferentFromPackagedSnapshot':original_changes,
                 'members':checked,'devices':json.loads(archive.read('Undercut/Transfer.json').decode('utf-8-sig')).get('devices',[])}
    a.result.write_text(json.dumps(summary,indent=2,ensure_ascii=False)+'\n',encoding='utf8')
    print(f"{summary['projectFiles']} project files and {summary['projectBytes']} bytes verified.")
if __name__=='__main__':main()
