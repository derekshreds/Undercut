"""Check the Lead pocket mix through Undercut's public renderer, including the external VST3."""
import argparse
from array import array
import copy
import hashlib
import json
import math
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import wave


def digest(data):
    return hashlib.sha256(data).hexdigest()


def pcm(path):
    with wave.open(str(path)) as f:
        if (f.getframerate(), f.getnchannels(), f.getsampwidth()) != (48000, 2, 3):
            raise ValueError(f"Expected 48 kHz stereo 24-bit PCM in {path}")
        return f.readframes(f.getnframes())


def samples24(data):
    padded = bytearray(len(data) // 3 * 4)
    for byte in range(3):
        padded[byte + 1::4] = data[byte::3]
    samples = array('i')
    samples.frombytes(padded)
    if sys.byteorder != 'little':
        samples.byteswap()
    return samples


def difference(a, b):
    if len(a) != len(b):
        raise RuntimeError("The two exported ranges have different lengths")
    if a == b:
        return {"peak_pcm_counts": 0, "rms_fs": 0.0}
    worst, squares = 0, 0
    for x, y in zip(samples24(a), samples24(b)):
        delta = (x - y) // 256
        worst = max(worst, abs(delta))
        squares += delta * delta
    return {"peak_pcm_counts": worst, "rms_fs": math.sqrt(squares / (len(a) // 3)) / (1 << 23)}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('app', type=Path)
    p.add_argument('audit', type=Path)
    p.add_argument('vst', type=Path)
    p.add_argument('project', type=Path)
    p.add_argument('output', type=Path, help='A new directory for WAVs and results')
    a = p.parse_args()
    app, audit, vst, project, out = (x.resolve() for x in [a.app, a.audit, a.vst, a.project, a.output])
    manifest = project / 'Session.undercut'
    orig = manifest.read_bytes()
    s = json.loads(orig)
    pad = s['tracks'][1]
    fx = pad['inserts'][0]
    lane = pad['parameterLanes'][0]
    assert s['name'] == 'Glass Current - Lead pocket' and pad['name'] == 'Lantern pad'
    assert fx['sidechainTrackId'] == s['tracks'][0]['id'] and lane['instanceId'] == fx['instanceId']
    assert lane['parameterId'] == 'band9_range' and len(lane['points']) == 5

    out.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory() as work:
        stage = Path(work) / 'Pocket'
        shutil.copytree(project, stage, ignore=shutil.ignore_patterns('Mixdowns', 'Stems', 'Versions'))
        def render(version, label, *flags):
            temp = stage / (label + '.undercut')
            temp.write_text(json.dumps(version), encoding='utf-8')
            dest = out / (label + '.wav')
            subprocess.run([str(app), '--render-project', str(temp), '--output', str(dest), *flags], check=True)
            return pcm(dest)

        keyed = render(s, 'Pad - Keyed', '--stem', '2')
        bypassed = copy.deepcopy(s)
        bypassed['tracks'][1]['inserts'][0]['bypass'] = True
        dry = render(bypassed, 'Pad - Bypassed', '--stem', '2')
        no_key = copy.deepcopy(s)
        del no_key['tracks'][1]['inserts'][0]['sidechainTrackId']
        silent = render(no_key, 'Pad - Key disconnected', '--stem', '2')
        fixed = copy.deepcopy(s)
        fixed['tracks'][1]['parameterLanes'].clear()
        held = render(fixed, 'Pad - Fixed range', '--stem', '2')

        native_state, converted = stage / 'state.txt', stage / 'converted.json'
        native_state.write_text(fx['state'], encoding='ascii')
        subprocess.run([str(audit), '--host-state', str(vst), str(native_state), str(converted)], check=True)
        plugin = json.loads(converted.read_text())
        hosted = copy.deepcopy(s)
        hosted['tracks'][1]['inserts'][0].update({k: plugin[k] for k in ('identifier', 'state')})
        hosted['tracks'][1]['parameterLanes'][0].update({k: plugin[k] for k in ('parameterId', 'parameterIndex', 'parameterName')})
        external = render(hosted, 'Full mix - External EQ', '--vst-folder', str(vst.parent))
        native = pcm(project / 'Mixdowns' / (s['name']+'.wav'))
        original_mix = render(bypassed, 'Full mix - Bypassed')
        result = {
            'frames': len(native)//6, 'rate': 48000, 'automation_points': len(lane['points']),
            'native_mix_pcm_sha256': digest(native), 'hosted_mix_pcm_sha256': digest(external),
            'full_mix_native_vs_external': difference(native, external),
            'pad_keyed_vs_bypassed': difference(keyed, dry),
            'pad_disconnected_key_vs_bypassed': difference(silent, dry),
            'pad_automated_range_vs_fixed': difference(keyed, held),
            'full_mix_keyed_vs_bypassed': difference(native, original_mix),
        }
    assert manifest.read_bytes() == orig
    assert result['full_mix_native_vs_external']['peak_pcm_counts'] <= 1, result
    assert result['pad_disconnected_key_vs_bypassed']['peak_pcm_counts'] <= 1, result
    for key in ['pad_keyed_vs_bypassed','pad_automated_range_vs_fixed','full_mix_keyed_vs_bypassed']:
        assert result[key]['rms_fs'] > 1.e-6, result
    text = json.dumps(result,indent=2)+'\n'
    (out/'Mix comparison.json').write_text(text,encoding='utf-8')
    print(text,end='')


if __name__ == '__main__':
    main()
