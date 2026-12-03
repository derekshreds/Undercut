#!/usr/bin/env python3
"""Render and verify the Second Shadow original and its editable Stack comparisons."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from swing_edit import render, wav_samples
from turnaround import pair
from verify import check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, slot_state, write

TITLE = 'Second Shadow'
NEUTRAL = 'Default unison spacing.undercut'
CLOSED = 'Shadow macro kept closed.undercut'


def inspect(project, scene):
    require((scene['name'], scene['bpm'], scene['bars'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 128, 80, 128, 160), 'Unexpected Second Shadow timing')
    tracks = {t['name']: (i + 1, t) for i, t in enumerate(scene['tracks'])}
    kick, floor, saw, bass, rail, ribbon, wall = (
        tracks[name][1] for name in ('Rubber heel', 'F-sharp floor', 'Shadow saw', 'Foundation', 'Rail clips',
                                     'Ribbon throw', 'Second wall'))
    off_grid = sum(.009 < abs(start - round(start * 4) / 4) < .12 for start, _ in notes(floor))
    require(len(kick['clips']) > 275 and off_grid >= 200 and kick['pan'] == floor['pan'] == 0 and
            floor['outputId'] == saw['outputId'] == bass['id'] and
            bass['inserts'][0]['sidechainTrackId'] == ribbon['inserts'][0]['sidechainTrackId'] == kick['id'],
            'The independent floor and dry key are missing')
    lanes = {l['parameterId']: l for l in saw['parameterLanes']}
    curve = [point['value'] for point in lanes['stackDetuneCurve']['points'] if 128 <= point['beat'] < 160]
    require(b'Pull the shadow' in slot_state(saw['instrumentPlugin'], project) and
            max(p['value'] for p in lanes['macro1']['points']) > .9 and min(curve) < .25 and max(curve) > .8,
            'The drop lost its macro opening or bipolar detune curve')
    require([s['targetId'] for s in rail['sends']] == [ribbon['id'], wall['id']] and
            all((project / 'Sources/Audio/Shadow kit' / name).is_file() for name in ('Rail clip.wav', 'Late coil.wav')),
            'The original sounds or stereo throws are missing')
    for i, send in enumerate(rail['sends']):
        bars = sorted({int(p['beat'] / 4) for p in send['automation'] if 128 <= p['beat'] < 160 and p['value'] > .2})
        require(bars == list(range(32 + i, 40, 2)), 'The original left/right throw pattern changed')
    return tracks, {'kickHits': len(kick['clips']), 'offGridBassNotes': off_grid, 'chapters': guide(project, scene)}


def qualify_edits(app, scene, main, track, work):
    a, b = work / 'Before.wav', work / 'After.wav'
    render(app, main, b, track)
    info_b = riff(b)
    second = wav_samples(b, info_b)
    power = sum(y * y for y in second)
    require(info_b['frames'] == 720000 and power > .0001, 'Shadow saw lost its drop performance')
    previews, evidence = [], {}
    for parameter, name, label, threshold in (('stackDetuneCurve', NEUTRAL, 'Detune curve A-B', .01),
                                               ('macro1', CLOSED, 'Bass to saw A-B', .03)):
        alternate = deepcopy(scene)
        strip = alternate['tracks'][track - 1]
        lanes = strip['parameterLanes']
        strip['parameterLanes'] = [lane for lane in lanes if lane['parameterId'] != parameter]
        require(len(lanes) - len(strip['parameterLanes']) == 1, f'The {label} comparison lane is missing')
        version = main.parent / name
        write(version, alternate)
        render(app, version, a, track)
        info_a = riff(a)
        require(info_a['frames'] == info_b['frames'], f'{label} shifted the first note or loop boundary')
        first = wav_samples(a, info_a)
        delta = sum((x - y) ** 2 for x, y in zip(first, second)) / power
        require(delta > threshold, f'{label} did not separate audibly ({delta:.8f})')
        file = work / f'{TITLE} - {label}.mp3'
        gain = min(9., -2. - max(measured(wav)['truePeakDBTP'] for wav in (a, b)))
        pair(a, b, file, info_b['frames'] / info_b['rate'], gain)
        previews.append(file)
        evidence[label] = {'relativeDifference': delta, 'frames': info_b['frames']}
        a.unlink()
    b.unlink()
    return previews, evidence


def qualify(app, unpack, release):
    where = {name: release / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in where.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='second-shadow-', dir=release) as temporary:
        work = Path(temporary)
        project = work / TITLE
        run([app, '--create-demo', project, '--second-shadow'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks, score = inspect(project, scene)
        midi = check_midi(project, scene, app, work)
        previews, effects = qualify_edits(app, scene, main, tracks['Shadow saw'][0], work)
        master, field = work / 'Master.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', field])
        info = riff(master)
        frames = round(320 * 60 / 128 * 48000) + round(2.8 * 48000)
        require((info['rate'], info['channels'], info['bits'], info['frames']) == (48000, 2, 24, frames),
                'Second Shadow lost its intended format or release tail')
        pcm, loudness, stereo = pcm_hash(master, info), measured(master), load(field)
        require(-18. < loudness['integratedLUFS'] < -9. and loudness['truePeakDBTP'] <= -.7 and
                stereo['bassUnder120Hz']['monoLossDb'] < .25, f'Unexpected master or low mono fold ({loudness})')
        song = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', f'title={TITLE}', song])
        require(measured(song)['truePeakDBTP'] < 0., 'The encoded master clips')
        master.unlink()
        archive = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', archive])
        run([unpack, 'verify', archive])
        restored = work / 'Restored'
        run([unpack, 'extract', archive, restored])
        require(all((restored / name).is_file() for name in (NEUTRAL, CLOSED)), 'Editable comparisons did not transfer')
        run([app, '--render-project', restored / main.name, '--output', master])
        require(pcm_hash(master, riff(master)) == pcm, 'Portable replay changed Second Shadow')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(archive), 'masterPCM': pcm, 'frames': frames,
                       'master': loudness, 'masterStereo': stereo, 'identicalPortableRecall': True,
                       'sourceScore': score, 'effects': effects, 'midi': midi,
                       'listeningSHA256': {file.name: sha(file) for file in (song, *previews)}})
        outputs = [(file, 'Listening examples') for file in (song, *previews)]
        outputs += [(archive, 'Example Projects'), (report, 'Qualification')]
        require(not any((where[key] / file.name).exists() for file, key in outputs), 'Choose new Second Shadow outputs')
        for file, key in outputs:
            file.rename(where[key] / file.name)
    print(f'Passed the {frames:,}-frame Second Shadow master, Stack motion and portable recall.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('release', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.release.resolve())
