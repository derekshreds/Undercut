#!/usr/bin/env python3
"""Render and verify the Cold Sleeve arrangement, side color and split echoes."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, slot_state, write

TITLE = 'Cold Sleeve'
DRY = 'Outer rail without color.undercut'
SYNCED = 'Split delay on note divisions.undercut'


def check_arrangement(project, scene):
    require((scene['name'], scene['bpm'], scene['bars'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 129, 84, 144, 176), 'Unexpected Cold Sleeve timing')
    tracks = {t['name']: (i + 1, t) for i, t in enumerate(scene['tracks'])}
    kick, floor, saw, bass, fabric, swing, split, sides, chords = (
        tracks[name][1] for name in ('Sleeve kick', 'E-flat floor', 'Sleeve saw', 'Seam', 'Fabric snap',
                                     'Swing reflections', 'Split reflections', 'Outer rail', 'Lining chords'))
    off_grid = sum(.01 < abs(start - round(start * 4) / 4) < .11 for start, _ in notes(floor))
    require(kick['pan'] == floor['pan'] == 0 and len(kick['clips']) >= 290 and off_grid >= 200 and
            floor['outputId'] == saw['outputId'] == bass['id'] and chords['outputId'] == sides['id'] and
            bass['inserts'][0]['sidechainTrackId'] == kick['id'], 'The independent centered floor is missing')
    require(b'Through the sleeve' in slot_state(saw['instrumentPlugin'], project) and
            any(l['parameterId'] == 'macro1' and max(p['value'] for p in l['points']) > .9
                for l in saw['parameterLanes']), 'The written bass-to-saw performance is missing')
    require([send['targetId'] for send in fabric['sends']] == [swing['id'], split['id']] and
            (project / 'Sources/Audio/Sleeve kit/Sleeve snap.wav').is_file(),
            'The separate reflection routes or original percussion are missing')
    for index, send in enumerate(fabric['sends']):
        bars = {int(p['beat'] / 4) for p in send['automation'] if 144 <= p['beat'] < 176 and p['value'] > .2}
        require(sorted(bars) == list(range(37 - index, 44, 2)), 'The throw alternation changed')
    return tracks, {'kickHits': len(kick['clips']), 'offGridBassNotes': off_grid, 'chapters': guide(project, scene)}


def compare_effects(app, main, scene, tracks, work):
    bus, delay = (tracks[name][0] for name in ('Outer rail', 'Split reflections'))
    project = main.parent
    cases = ((bus, DRY, 'mix', 68., 0., 'Side color A-B'), (delay, SYNCED, 'dualFree', 1., 0., 'Split echoes A-B'))
    results, listening = {}, []
    first, second = work / 'Before.wav', work / 'After.wav'
    for index, variant, parameter, authored, old, label in cases:
        alternate = deepcopy(scene)
        change_parameter(alternate['tracks'][index - 1]['inserts'][0], project, parameter, authored, old)
        file = project / variant
        write(file, alternate)
        render(app, file, first, index)
        render(app, main, second, index)
        info = riff(first), riff(second)
        require(info[0]['frames'] == info[1]['frames'] == 714418,
                f'The {label} comparison lost its loop alignment')
        a, b = (wav_samples(file, fmt) for file, fmt in zip((first, second), info))
        energy = sum(value * value for value in b)
        require(energy > .0001, f'{label} is silent')
        difference = sum((x - y) ** 2 for x, y in zip(a, b)) / energy
        mid_error = max(abs((a[i] + a[i + 1]) - (b[i] + b[i + 1])) for i in range(0, len(a), 2)) * .5
        require(difference > (.0001 if index == bus else .3), f'{label} did not separate audibly ({difference:.8f})')
        if index == bus:
            require(mid_error < .00001, f'Alloy side color changed the rail’s mono sum ({mid_error:.8f})')
        results[label] = {'relativeDifference': difference, 'midResidualFS': mid_error}
        audition = work / f'{TITLE} - {label}.mp3'
        boost = min(10., -2. - max(measured(wave)['truePeakDBTP'] for wave in (first, second)))
        pair(first, second, audition, info[0]['frames'] / info[0]['rate'], boost)
        listening.append(audition)
        first.unlink()
        second.unlink()
    return listening, results


def qualify(app, unpack, stage):
    paths = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in paths.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='cold-sleeve-', dir=stage) as temporary:
        work = Path(temporary)
        project = work / TITLE
        run([app, '--create-demo', project, '--cold-sleeve'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks, score = check_arrangement(project, scene)
        midi = check_midi(project, scene, app, work)
        examples, effects = compare_effects(app, main, scene, tracks, work)
        master, field = work / 'Master.wav', work / 'Stereo field.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', field])
        info = riff(master)
        frames = round(336 * 60 / 129 * 48000) + round(2.8 * 48000)
        require((info['rate'], info['channels'], info['bits'], info['frames']) == (48000, 2, 24, frames),
                'The master lost its intended program length, format or delay tail')
        pcm, loudness, stereo = pcm_hash(master, info), measured(master), load(field)
        require(-18. < loudness['integratedLUFS'] < -9. and loudness['truePeakDBTP'] <= -.7 and
                stereo['bassUnder120Hz']['monoLossDb'] < .25,
                f'Cold Sleeve master level or low mono fold changed ({loudness})')
        song = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', f'title={TITLE}', song])
        require(measured(song)['truePeakDBTP'] < 0., 'The encoded Cold Sleeve master clips')
        master.unlink()

        pack = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', pack])
        run([unpack, 'verify', pack])
        restored = work / 'Restored'
        run([unpack, 'extract', pack, restored])
        require(all((restored / name).is_file() for name in (DRY, SYNCED)), 'A comparison edit did not transfer')
        run([app, '--render-project', restored / main.name, '--output', master])
        require(pcm_hash(master, riff(master)) == pcm, 'Portable recall changed the Cold Sleeve master')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(pack), 'frames': frames, 'masterPCM': pcm,
                       'master': loudness, 'masterStereo': stereo, 'identicalPortableRecall': True,
                       'sourceScore': score, 'effects': effects, 'midi': midi,
                       'listeningSHA256': {file.name: sha(file) for file in (song, *examples)}})
        deliverables = [(file, 'Listening examples') for file in (song, *examples)]
        deliverables += [(pack, 'Example Projects'), (report, 'Qualification')]
        require(not any((paths[key] / file.name).exists() for file, key in deliverables), 'Choose new example outputs')
        for file, key in deliverables:
            file.rename(paths[key] / file.name)
    print(f'Passed the {frames:,}-frame Cold Sleeve master, dual timing, side color and portable recall.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
