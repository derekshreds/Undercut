#!/usr/bin/env python3
"""Verify Empty Lift’s arrangement, two sound-design controls, and portable master."""
import argparse
from copy import deepcopy
import math
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from service_entrance import filtered
from swing_edit import render, wav_samples
from turnaround import pair
from verify import (change_parameter, check_midi, guide, load, measured, pcm_hash, require,
                    riff, run, sha, slot_state, write)


def inspect(project, scene):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            ('Empty Lift', 80, 132, 128, 160), 'Unexpected original timeline')
    tracks = {t['name']: (i + 1, t) for i, t in enumerate(scene['tracks'])}
    _, kick = tracks['Heel']
    _, sub = tracks['D floor']
    saw, relay = tracks['Relay bass']
    bus, rail = tracks['Lift rail']
    _, hats = tracks['Ceiling metal']
    _, levers = tracks['Levers']
    _, echo = tracks['Lever echoes']
    offgrid = sum(.013 < abs(start - round(start * 4) / 4) <= .11 for start, _ in notes(sub))
    require(len(kick['clips']) >= 275 and offgrid >= 150 and sub['pan'] == 0. and
            sub['outputId'] == relay['outputId'] == rail['id'] and rail['inserts'][0]['sidechainTrackId'] == kick['id'],
            'Empty Lift lost its independent floor, microtiming or kick-key relationship')
    require(b'Unfold' in slot_state(relay['instrumentPlugin'], project) and
            any(lane['parameterId'] == 'macro1' and max(point['value'] for point in lane['points']) > .8
                for lane in relay['parameterLanes']) and len(hats['panAutomation']) >= 60 and
            levers['sends'][0]['targetId'] == echo['id'] and len(levers['sends'][0]['automation']) > 45,
            'The saw macro, ceiling motion or swung echo throws were lost')
    require(all((project / 'Sources/Audio/Lift kit' / file).exists() for file in ('Lever strike.wav', 'Cable brush.wav')),
            'Original percussion sources are missing')
    return saw, bus, {'kickHits': len(kick['clips']), 'offsetBassNotes': offgrid, 'chapters': guide(project, scene)}


def previews(app, project, manifest, scene, saw_index, bus_index, scratch):
    slope = project / 'Empty Lift - Original slope.undercut'
    edit = deepcopy(scene)
    change_parameter(edit['tracks'][saw_index - 1]['instrumentPlugin'], project, 'layerBFilterSlope', 1., 0.)
    write(slope, edit)
    voicing = project / 'Empty Lift - Original curve.undercut'
    edit = deepcopy(scene)
    change_parameter(edit['tracks'][bus_index - 1]['inserts'][1], project, 'voicing', 2., 0.)
    write(voicing, edit)
    a, b = scratch / 'A.wav', scratch / 'B.wav'
    digests, checks = {}, {}
    for before, index, name in ((slope, saw_index, 'Original then steep filter'), (voicing, bus_index, 'Original then Valve')):
        render(app, before, a, index)
        render(app, manifest, b, index)
        info_a, info_b = riff(a), riff(b)
        require(info_a['frames'] == info_b['frames'] and pcm_hash(a, info_a) != pcm_hash(b, info_b),
                f'{name} did not separate at aligned time bounds')
        values_a, values_b = (wav_samples(file, info) for file, info in ((a, info_a), (b, info_b)))
        peak = max(abs(x - y) for x, y in zip(values_a, values_b))
        require(peak > .0005, f'{name} control is inaudible on its program')
        checks[name] = {'peakDifferenceFS': peak}
        if before == voicing:
            energy_a = sum(l * l + r * r for l, r in filtered(a, 'lowpass', 82))
            energy_b = sum(l * l + r * r for l, r in filtered(b, 'lowpass', 82))
            low = 10 * math.log10(energy_b / energy_a)
            require(abs(low) < .25, f'Changing the protected voicing moved the low band by {low:.3f} dB')
            checks[name]['lowBandChangeDB'] = low
        preview = scratch / f'Empty Lift - {name}.mp3'
        boost = min(7., -2. - max(measured(wave)['truePeakDBTP'] for wave in (a, b)))
        digests[preview] = pair(a, b, preview, 32 * 60 / 132, boost)
        a.unlink()
        b.unlink()
    return digests, checks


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
    pack, report = projects / 'Empty Lift.undercutpack', reports / 'Empty Lift qualification.json'
    require(not pack.exists() and not report.exists(), 'Choose a new destination for Empty Lift')
    with TemporaryDirectory(prefix='empty-lift-', dir=output) as temporary:
        scratch = Path(temporary)
        project = scratch / 'Empty Lift'
        run([args.app, '--create-demo', project, '--empty-lift'])
        manifest = project / 'Session.undercut'
        scene = load(manifest)
        saw, bus, music = inspect(project, scene)
        midi = check_midi(project, scene, args.app, scratch)
        master, image = scratch / 'Master.wav', scratch / 'Stereo.json'
        run([args.app, '--render-project', manifest, '--output', master, '--stereo-report', image])
        info = riff(master)
        pcm, stats, stereo = pcm_hash(master, info), measured(master), load(image)
        frames = round(320 * 60 / 132 * 48000) + round(2.35 * 48000)
        require((info['rate'], info['bits'], info['channels'], info['frames']) == (48000, 24, 2, frames),
                'The original master lost its sample format, duration or tail')
        require(-19. < stats['integratedLUFS'] < -9. and stats['truePeakDBTP'] <= -.7 and
                stereo['bassUnder120Hz']['monoLossDb'] < .25, f'Master or low band changed: {stats}')
        mp3 = scratch / 'Empty Lift.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', 'title=Empty Lift', mp3])
        require(measured(mp3)['truePeakDBTP'] < 0., 'The encoded master clips')
        master.unlink()
        files, effects = previews(args.app, project, manifest, scene, saw, bus, scratch)
        collected = scratch / pack.name
        run([args.app, '--pack-project', manifest, '--working', '--output', collected])
        run([args.unpack, 'verify', collected])
        restored = scratch / 'Restored'
        run([args.unpack, 'extract', collected, restored])
        require((restored / 'Empty Lift - Original slope.undercut').is_file() and
                (restored / 'Empty Lift - Original curve.undercut').is_file(), 'Editable comparison states failed to transfer')
        recalled = scratch / 'Portable.wav'
        run([args.app, '--render-project', restored / manifest.name, '--output', recalled])
        require(pcm_hash(recalled, riff(recalled)) == pcm, 'Portable replay changed the original composition')
        require(not any((listening / file.name).exists() for file in [mp3, *files]), 'Choose new listening files')
        result = scratch / report.name
        write(result, {'appSHA256': sha(args.app), 'frames': frames, 'master': stats, 'stereo': stereo,
                       'masterPCM': pcm, 'identicalPortableRecall': True, 'sourceScore': music, 'midi': midi,
                       'packageSHA256': sha(collected), 'encodedMasterSHA256': sha(mp3), 'effects': effects,
                       'listeningSHA256': {file.name: digest for file, digest in files.items()}})
        for file in [mp3, *files]:
            file.rename(listening / file.name)
        collected.rename(pack)
        result.rename(report)
    print(f'Passed Empty Lift’s {frames:,}-frame master, both audible comparisons and exact portable recall.')


if __name__ == '__main__':
    main()
