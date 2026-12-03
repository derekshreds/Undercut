"""Black-box verification of straight, partial and groove audio quantization and stale-review rejection."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import tempfile
import wave


def read(f):return json.loads(f.read_text(encoding='utf-8-sig'))
def write(f,v):f.write_text(json.dumps(v,indent=2),encoding='utf-8')
def sha(f):return hashlib.sha256(f.read_bytes()).hexdigest()


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('app',type=Path);p.add_argument('out',type=Path)
    a=p.parse_args();app=a.app.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
    def run(*cmd,success=True):
        r=subprocess.run([str(app),*[str(c) for c in cmd]],capture_output=True,text=True)
        assert (r.returncode==0)==success,(cmd,r.stdout,r.stderr)
        return r.stderr.strip()
    with tempfile.TemporaryDirectory() as temp:
        work=Path(temp)/'Pulse study';source=work/'Sources/Recordings/Live pulse.wav';sfile=work/'Session.undercut'
        source.parent.mkdir(parents=True)
        samples=bytearray(192000*2*3)
        hits=[]
        for i in range(16):
            t=i*.25+(.035 if i%2 else -.022 if i else 0.)
            start=round(t*48000);hits.append(start)
            for j in range(1200):
                value=round(.55*math.sin(j*.54)*math.exp(-j/235.)*(1<<23))
                samples[6*(start+j):6*(start+j+1)]=value.to_bytes(3,'little',signed=True)*2
        with wave.open(str(source),'wb') as f:f.setparams((2,3,48000,0,'NONE','not compressed'));f.writeframes(samples)
        sess={'format':'Undercut Session','version':9,'name':'Room pulse','bpm':120,'bars':2,'master':1,'songStart':0,'songEnd':8,
              'tracks':[{'id':'pulse-track','type':'audio','name':'Original take','gain':1,'clips':[{'id':'pulse-region','name':'Live pulse','file':'Sources/Recordings/Live pulse.wav','beat':0,'length':8,'offset':0}]}]}
        write(sfile,sess);digest=sha(source);manifest_hash=sha(sfile)
        rev=out/'Reviewed attacks.json'
        run('--analyze-beats',sfile,'--track',1,'--clip',1,'--project-grid','--step',.5,'--output',rev)
        measured=read(rev)
        assert measured['projectGrid'] and sum(1 for m in measured['markers'][1:-1] if m['enabled'])>=14
        # Use the known authored attack times to test the edit law independently of the onset detector.
        for i,m in enumerate(measured['markers'][1:-1],1):m.update({'seconds':hits[i]/48000.,'enabled':True})
        corrected=out/'Authored review.json';write(corrected,measured)
        feel=out/'Late eighths.undercutgroove'
        write(feel,{'format':'Undercut groove','version':2,'name':'Late eighths','id':'late-eighths','step':.5,'accents':False,'barPhase':0,
            'bars':[{'numerator':4,'denominator':4,'beats':4.}],
            'slots':[{'active':True,'offset':(.20 if i%2 else 0.),'velocity':1.} for i in range(8)]})
        rows=[]
        for strength,groove in [(0,False),(50,False),(100,False),(50,True),(100,True)]:
            name=f"{strength}-"+('groove' if groove else 'grid')
            dest=work/(name+'.undercut')
            run('--quantize-audio',sfile,'--review',corrected,'--strength',strength,*(('--groove',feel) if groove else ()),'--output',dest)
            now=read(dest);clip=now['tracks'][0]['clips'][0]
            assert now['bpm']==120 and now.get('conductor',{})==read(work/'0-grid.undercut').get('conductor',{})
            assert clip['id']=='pulse-region' and clip['file']==sess['tracks'][0]['clips'][0]['file']
            if strength==0:assert 'elastic' not in clip and now['version']==9
            else:
                assert now['version']==10
                markers=clip['elastic']['markers']
                for i in range(1,16):
                    old=hits[i]/24000.;target=i*.5+(.10 if i%2 and groove else 0.)
                    setbeat=old+(target-old)*strength/100.
                    actual=min(markers,key=lambda m:abs(m['sourceSeconds']-hits[i]/48000.))
                    assert abs(actual['sourceSeconds']-hits[i]/48000.)<1e-7 and abs(actual['beat']-setbeat)<1e-7,(name,i,actual,setbeat)
            render=out/(name+'.wav');run('--render-project',dest,'--stem',1,'--output',render)
            with wave.open(str(render)) as f:
                assert f.getnframes()==192000 and f.getsampwidth()==3
                data=f.readframes(f.getnframes())
            drift=[]
            for i in range(1,16):
                target=round((i*.5+(.10 if i%2 and groove else 0.))*24000)
                expected=round(hits[i]+(target-hits[i])*strength/100.)
                lo,hi=expected-1700,expected+1700
                envelope=[abs(int.from_bytes(data[6*j:6*j+3],'little',signed=True)) for j in range(lo,hi)]
                peak=lo+max(range(len(envelope)),key=envelope.__getitem__)
                assert abs(peak-expected)<1450,(i,peak,expected)
                drift.append(1000*(peak-target)/48000)
            rows.append({'mode':name,'rms_ms_from_musical_target':math.sqrt(sum(d*d for d in drift)/len(drift)),'frames':192000})
        assert rows[2]['rms_ms_from_musical_target']<rows[1]['rms_ms_from_musical_target']<rows[0]['rms_ms_from_musical_target']
        assert rows[4]['rms_ms_from_musical_target']<rows[3]['rms_ms_from_musical_target']
        assert sha(source)==digest and sha(sfile)==manifest_hash
        bad=work/'stale.undercut';changed=read(sfile);changed['bpm']=116;write(work/'changed.undercut',changed)
        run('--quantize-audio',work/'changed.undercut','--review',corrected,'--output',bad,success=False);assert not bad.exists()
        outp={'results':rows,'source_sha256':digest,'original_manifest_sha256':manifest_hash,'stale_rejected':True}
        write(out/'Quantize results.json',outp);print(outp)
if __name__=='__main__':main()
