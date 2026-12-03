#!/usr/bin/env python3
"""Verify the original Service Entrance project, its mix and the two new sound controls."""
import argparse
from copy import deepcopy
import math
from pathlib import Path
import struct
from tempfile import TemporaryDirectory

from originals import notes
from swing_edit import render
from turnaround import pair
from verify import (change_parameter, check_midi, guide, load, measured, pcm_hash, require,
                    riff, run, sha, slot_state, write)


def inspect(scene, project):
    require((scene['name'], scene['bpm'], scene['bars'], scene['loopStart'], scene['loopEnd']) ==
            ('Service Entrance', 128, 64, 128, 160), 'Unexpected Service Entrance timeline')
    tracks = {t['name']: (i + 1, t) for i, t in enumerate(scene['tracks'])}
    _, kick = tracks['Rubber heel']
    _, sub = tracks['C sub']
    _, saw = tracks['Rail bass']
    air, _ = tracks['Air on the stairs']
    rail, bus = tracks['Rail bus']
    caps = tracks['Light metal'][1]
    beat_offsets = sum(.012 <= abs(at - round(at * 4) / 4) < .12 for at, _ in notes(sub))
    require(beat_offsets > 130 and len(kick['clips']) > 200 and bus['inserts'][0]['sidechainTrackId'] == kick['id'] and
            sub['outputId'] == saw['outputId'] == bus['id'], 'Pocket or separate sub/kick routing changed')
    require(len(caps['panAutomation']) >= 40 and b'Open the rail' in slot_state(saw['instrumentPlugin'], project) and
            any(lane['parameterId'] == 'macro1' and max(p['value'] for p in lane['points']) > .8
                for lane in saw['parameterLanes']), 'Missing named synth or stereo movement')
    return air, rail, {'offGridBassNotes': beat_offsets, 'kickHits': len(kick['clips']), 'chapters': guide(project, scene)}


def filtered(file, mode, hz):
    raw = run(['ffmpeg', '-v', 'error', '-nostdin', '-i', file, '-af', f'{mode}=f={hz}:p=2',
               '-f', 'f32le', '-acodec', 'pcm_f32le', '-']).stdout
    return struct.iter_unpack('<ff', raw)


def deviations(dry, frames, mode, hz):
    reference = filtered(dry, mode, hz)
    changed, anchored = (filtered(path, mode, hz) for path in frames)
    first = second = 0.
    for original, regular, protected in zip(reference, changed, anchored):
        first += (regular[0] - original[0]) ** 2 + (regular[1] - original[1]) ** 2
        second += (protected[0] - original[0]) ** 2 + (protected[1] - original[1]) ** 2
    require(min(first, second) > 1e-9, 'Expected a nonzero residual from the real saturated bass')
    return 10 * math.log10(first / second)


def modulation_previews(app, scene, project, air, rail, work):
    base = deepcopy(scene)
    base['loopStart'], base['loopEnd'] = 96, 112
    on_noise, off_noise = (project / f'{name} Noise.undercut' for name in ('With', 'Without'))
    write(on_noise, base)
    change_parameter(base['tracks'][air - 1]['instrumentPlugin'], project, 'layerANoise', 64., 0.)
    write(off_noise, base)
    a, b = work / 'A.wav', work / 'B.wav'
    render(app, on_noise, b, air)
    render(app, off_noise, a, air)
    noise, muted_noise = measured(b), measured(a)
    require(noise['rmsDBFS'] is not None and noise['rmsDBFS'] > -55 and muted_noise['rmsDBFS'] is None,
            f'The new air part did not produce a gated noise-only tone: active {noise}, off {muted_noise}')
    a.unlink()
    b.unlink()
    render(app, off_noise, a)
    render(app, on_noise, b)
    require(pcm_hash(a, riff(a)) != pcm_hash(b, riff(b)), 'Vector noise is absent from the break mix')
    noise_preview = work / 'Service Entrance - Break without and with noise.mp3'
    noise_sha = pair(a, b, noise_preview, 16 * 60 / 128)
    for file in (on_noise, off_noise, a, b):
        file.unlink()

    low = deepcopy(scene)
    normal, protected, bypass = (project / f'{name} bass.undercut' for name in ('Full band', 'Protected', 'Dry aligned'))
    write(protected, low)
    change_parameter(low['tracks'][rail - 1]['inserts'][1], project, 'bassProtect', 1., 0.)
    write(normal, low)
    change_parameter(low['tracks'][rail - 1]['inserts'][1], project, 'mix', 58., 0.)
    write(bypass, low)
    raw = work / 'Dry.wav'
    for manifest, audio in ((normal, a), (protected, b), (bypass, raw)):
        render(app, manifest, audio, rail)
        manifest.unlink()
    require(riff(a)['frames'] == riff(b)['frames'] == riff(raw)['frames'], 'Saturation options changed the compensated time range')
    low_reduction = deviations(raw, (a, b), 'lowpass', 103)
    upper_reduction = deviations(raw, (a, b), 'highpass', 610)
    require(low_reduction > 5. and abs(upper_reduction) < 2.,
            f'Unexpected bass-protect residual balance: low {low_reduction:.3f}, high {upper_reduction:.3f}')
    preview = work / 'Service Entrance - Bass protect AB.mp3'
    boost = min(6., -2. - max(measured(file)['truePeakDBTP'] for file in (a, b)))
    protect_sha = pair(a, b, preview, 32 * 60 / 128, boost)
    for file in (a, b, raw):
        file.unlink()
    return [noise_preview, preview], {'noiseStemMeasurements': noise, 'lowResidualReductionDB': low_reduction,
                                    'upperResidualReductionDB': upper_reduction,
                                    'listeningSHA256': {noise_preview.name: noise_sha, preview.name: protect_sha}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    output = args.output.resolve()
    projects, listening, reports = (output / name for name in ('Example Projects', 'Listening examples', 'Qualification'))
    for folder in (projects, listening, reports):
        folder.mkdir(parents=True, exist_ok=True)
    pack, report = projects / 'Service Entrance.undercutpack', reports / 'Service Entrance qualification.json'
    require(not pack.exists() and not report.exists(), 'Choose a new destination for Service Entrance')
    with TemporaryDirectory(prefix='service-entrance-', dir=output) as temporary:
        work = Path(temporary)
        project = work / 'Service Entrance'
        run([args.app, '--create-demo', project, '--service-entrance'])
        manifest = project / 'Session.undercut'
        scene = load(manifest)
        air, rail, score = inspect(scene, project)
        midi = check_midi(project, scene, args.app, work)
        master, image = work / 'Master.wav', work / 'Stereo.json'
        run([args.app, '--render-project', manifest, '--output', master, '--stereo-report', image])
        info = riff(master)
        pcm = pcm_hash(master, info)
        stats, stereo = measured(master), load(image)
        require(info['rate'] == 48000 and info['bits'] == 24 and info['channels'] == 2 and info['frames'] == 5877600,
                'Master differs from the 64-bar production or its tail')
        require(-19. < stats['integratedLUFS'] < -9. and stats['truePeakDBTP'] <= -.7 and
                stereo['bassUnder120Hz']['monoLossDb'] < .25, f'Unexpected master or mono bass: {stats}')
        mp3 = work / 'Service Entrance.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', 'title=Service Entrance', mp3])
        require(measured(mp3)['truePeakDBTP'] < .0, 'Encoded master clips')
        master.unlink()
        previews, effects = modulation_previews(args.app, scene, project, air, rail, work)

        collected = work / pack.name
        run([args.app, '--pack-project', manifest, '--working', '--output', collected])
        run([args.unpack, 'verify', collected])
        restored = work / 'Restored'
        run([args.unpack, 'extract', collected, restored])
        recalled = work / 'Recalled.wav'
        run([args.app, '--render-project', restored / manifest.name, '--output', recalled])
        require(pcm_hash(recalled, riff(recalled)) == pcm, 'Transferred stereo master changed')
        require(not any((listening / path.name).exists() for path in [mp3, *previews]), 'Choose new listening files')
        pending = work / report.name
        write(pending, {'appSHA256': sha(args.app), 'frames': info['frames'], 'master': stats, 'stereo': stereo,
                        'masterPCM': pcm, 'identicalPortableRecall': True, 'sourceScore': score, 'midi': midi,
                        'packageSHA256': sha(collected), 'encodedMasterSHA256': sha(mp3), **effects})
        for path in [mp3, *previews]:
            path.rename(listening / path.name)
        collected.rename(pack)
        pending.rename(report)
    print(f'Verified the original Service Entrance performance, {info["frames"]:,} stereo frames and two effects comparisons.')


if __name__ == '__main__':
    main()
