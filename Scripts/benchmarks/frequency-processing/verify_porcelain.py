"""Verify Porcelain Room's selective repair against matching wideband, bypass, clean and external-key prints."""
import argparse
import array
import copy
import hashlib
import json
import math
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import tempfile
import wave


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def raw(path):
    with wave.open(str(path)) as f:
        assert (f.getframerate(), f.getnchannels(), f.getsampwidth()) == (48000, 2, 3), path
        return f.readframes(f.getnframes())


def audio(data):
    padded = bytearray(len(data)//3*4)
    for i in range(3):
        padded[i+1::4] = data[i::3]
    value = array.array('i')
    value.frombytes(padded)
    if sys.byteorder != 'little':
        value.byteswap()
    return value


def tone(samples, start, hz, n):
    # Hann-windowed complex projection of each channel, then stereo RMS.
    w = complex(math.cos(-2*math.pi*hz/48000.), math.sin(-2*math.pi*hz/48000.))
    turn = complex(math.cos(2*math.pi/n), math.sin(2*math.pi/n))
    phase = angular = complex(1.)
    left = right = 0j
    for i in range(start, start+n):
        coefficient = phase*(.5-.5*angular.real)
        left += samples[i*2]*coefficient
        right += samples[i*2+1]*coefficient
        phase *= w
        angular *= turn
    return (4./(n*(1<<31))) * math.sqrt((abs(left)**2+abs(right)**2)*.5)


def db(ratio):
    return 20 * math.log10(max(1.e-10, ratio))


def energy(reference, candidate):
    assert len(reference)==len(candidate)
    return math.sqrt(sum(((int(y)-int(x))/(1<<31))**2 for x,y in zip(reference,candidate))/len(reference))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('app','audit','vst','project','output'):
        p.add_argument(name,type=Path)
    args=p.parse_args()
    app, audit, vst, project, out=(x.resolve() for x in [args.app,args.audit,args.vst,args.project,args.output])
    out.mkdir(parents=True,exist_ok=False)
    manifests=('Session.undercut','Broadband comparison.undercut','Unprocessed room.undercut','Clean reference.undercut','External ring key.undercut')
    original={name:(project/name).read_bytes() for name in manifests}
    session=read(project/manifests[0])
    assert session['name']=='Porcelain Room' and session['tracks'][0]['name']=='Porcelain mallets'
    def run(*cmd):
        subprocess.run([str(v) for v in cmd],check=True)
    def print_wav(manifest, name, track=True, hosted=False):
        dest=out/(name+'.wav')
        run(app,'--render-project',manifest,'--output',dest,*(['--stem','1'] if track else []),*(['--vst-folder',vst.parent] if hosted else []))
        return raw(dest)

    modes=('Selective','Broadband','Untreated','Clean','External')
    decoded={}
    for name,manifest in zip(modes,manifests):
        decoded[name]=audio(print_wav(project/manifest,name))
    for name,manifest in zip(modes[1:3],manifests[1:3]):
        print_wav(project/manifest,"Full mix - "+name,False)
    for name,manifest in zip(modes[:3],manifests):
        run(app,'--latency-report',project/manifest,'--output',out/(name+' delay.json'))
    selective=read(out/'Selective delay.json');wide=read(out/'Broadband delay.json')
    eq=selective['channels'][0]['devices'][0];normal=wide['channels'][0]['devices'][0]
    added=eq['processorSamples']-normal['processorSamples']
    assert added>0 and selective['mixLatencySamples']-wide['mixLatencySamples']==added
    assert selective['sampleRate']==48000 and selective['blockFrames']==512

    clean_source=audio(raw(project/'Sources/References/Mallets - clean.wav'))
    ring_source=audio(raw(project/'Sources/References/Enclosure ring.wav'))
    room=audio(raw(project/'Sources/Recordings/Porcelain mallets - room take.wav'))
    assert len(clean_source)==len(room)==len(ring_source)
    source_residual=max(abs((int(x)+int(y)-int(z))//256) for x,y,z in zip(clean_source,ring_source,room))
    assert source_residual<=1,source_residual
    strikes=read(project/'Sources/References/Strike log.json')
    observations=[]
    for i,hit in enumerate(strikes):
        cut=hit['ringHz']; keep=hit['rimHz']
        if not cut:continue
        start=int(hit['frame'])+7200
        following=strikes[i+1]['frame'] if i+1<len(strikes) else len(room)//2
        width=min(9600,int(following)-start-192)
        if width<4096:continue
        carrier=tone(ring_source,start,cut,width);rim=tone(clean_source,start,keep,width)
        # Score only windows with an identifiable nuisance and independent desired partial.
        # Every qualifying strike is included and its before/after values are retained.
        if min(db(carrier),db(rim))<-65:continue
        if tone(clean_source,start,cut,width)>.10*carrier or tone(ring_source,start,keep,width)>.10*rim:continue
        entry={'frame':start,'samples':width,'ring_hz':cut,'wanted_hz':keep}
        for label,hz in [('ring',cut),('wanted',keep)]:
            baseline=tone(decoded['Untreated'],start,hz,width)
            for mode in ('Selective','Broadband','External'):
                entry[mode.lower()+'_'+label+'_db']=db(tone(decoded[mode],start,hz,width)/baseline)
        observations.append(entry)
    assert len(observations)>=12,observations
    medians={key:statistics.median(r[key] for r in observations) for key in observations[0] if key.endswith('_db')}
    clean_errors={mode:energy(decoded['Clean'],decoded[mode]) for mode in ['Untreated','Broadband','Selective','External']}
    print('Median relative level (dB)',medians,flush=True)

    with tempfile.TemporaryDirectory() as tmp:
        work=Path(tmp)/'score'
        shutil.copytree(project,work,ignore=shutil.ignore_patterns('Mixdowns','Stems','Versions','Guides'))
        slot=session['tracks'][0]['inserts'][0];extension=work/'external.json'
        (work/'native.txt').write_text(slot['state'],encoding='ascii')
        run(audit,'--host-state',vst,work/'native.txt',extension)
        hosted=read(extension);copy_session=copy.deepcopy(session);track=copy_session['tracks'][0]
        track['inserts'][0].update({k:hosted[k] for k in ['identifier','state']})
        for lane in track['parameterLanes']:
            if lane['instanceId']==slot['instanceId']:
                lane.update(hosted['parameters'][lane['parameterId']])
        test=work/'Hosted.undercut';test.write_text(json.dumps(copy_session),encoding='utf-8')
        external=print_wav(test,'Full mix - VST3',False,True)
        native=raw(project/'Mixdowns/Porcelain Room.wav')
        assert len(native)==len(external)
        if native==external:
            null=0
        else:
            null=max(abs((int(y)-int(x))//256) for x,y in zip(audio(native),audio(external)))
        names={'native_mix_pcm_sha256':hashlib.sha256(native).hexdigest(),'hosted_mix_pcm_sha256':hashlib.sha256(external).hexdigest()}
        run(app,'--latency-report',test,'--vst-folder',vst.parent,'--output',out/'Hosted delay.json')
        assert read(out/'Hosted delay.json')['mixLatencySamples']==selective['mixLatencySamples']
    assert all((project/n).read_bytes()==value for n,value in original.items())
    result={'frames':len(native)//6,'rate':48000,'source_reconstruction_max_pcm_counts':source_residual,'measured_strikes':len(observations),
            'spectral_delay_samples':added,'mix_pdc_samples':selective['mixLatencySamples'],'full_mix_native_vst_max_pcm_counts':null,
            **names,'median_gains_db':medians,'rms_error_against_clean_fs':clean_errors,'windows':observations}
    (out/'Measurements.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    assert medians['selective_ring_db']<-3. and medians['external_ring_db']<-3.,medians
    assert abs(medians['selective_wanted_db'])<1.5 and abs(medians['external_wanted_db'])<1.5,medians
    assert medians['selective_wanted_db']-medians['broadband_wanted_db']>2.,medians
    assert null<=1,null
    print('Full mix difference',null,'PCM counts. Complete.')

if __name__=='__main__':
    main()
