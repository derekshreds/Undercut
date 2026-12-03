#!/usr/bin/env python3
"""Render and verify the editable Pressure Lock original."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from swing_edit import render, wav_samples
from turnaround import pair
from verify import (change_parameter, check_midi, guide, load, measured, pcm_hash,
                    require, riff, run, sha, slot_state, write)

TITLE = 'Pressure Lock'
FIXED = 'Fixed oscillator starts.undercut'
UNITY = 'Chorus width at unity.undercut'
CLOSED = 'Reach kept closed.undercut'


def check_arrangement(project, scene):
    require((scene['name'], scene['bpm'], scene['bars'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 128, 88, 160, 192), 'Unexpected Pressure Lock timeline')
    tracks = {t['name']: (i + 1, t) for i, t in enumerate(scene['tracks'])}
    _, kick = tracks['Pressure kick']
    _, floor = tracks['F floor']
    _, saw = tracks['Reach saw']
    _, keys = tracks['Airlock chords']
    _, bass = tracks['Seal']
    _, ceramic = tracks['Ceramic joints']
    _, west = tracks['West reflection']
    _, east = tracks['East reflection']
    grid = sum(.01 < abs(start - round(start * 4) / 4) < .11 for start, _ in notes(floor))
    require(kick['pan'] == floor['pan'] == 0 and grid >= 200 and len(kick['clips']) > 290 and
            floor['outputId'] == saw['outputId'] == bass['id'] and
            bass['inserts'][0]['sidechainTrackId'] == kick['id'], 'The independent kick-keyed low end changed')
    require(b'Reach' in slot_state(saw['instrumentPlugin'], project) and
            any(row['parameterId'] == 'macro1' and max(p['value'] for p in row['points']) > .9
                for row in saw['parameterLanes']) and
            any(row['parameterId'] == 'wetWidth' and max(p['value'] for p in row['points']) > .88
                for row in keys['parameterLanes']), 'The saw lift or spatial automation is missing')
    require([send['targetId'] for send in ceramic['sends']] == [west['id'], east['id']],
            'The percussion call and response was rerouted')
    for index, send in enumerate(ceramic['sends']):
        bars = {int(p['beat'] / 4) for p in send['automation'] if p['value'] > .2 and 160. <= p['beat'] < 192.}
        require(sorted(bars) == list(range(40 + index, 48, 2)), 'The reflection no longer trades sides by bar')
    require(all((project / 'Sources/Audio/Pressure kit' / name).is_file()
                for name in ('Ceramic joint.wav', 'Pressure leak.wav')), 'The original percussion is missing')
    return tracks, {'kickHits': len(kick['clips']), 'offGridBassNotes': grid, 'chapters': guide(project, scene)}


def without_lane(scene, track, parameter, destination):
    alternate = deepcopy(scene)
    clip = alternate['tracks'][track - 1]
    lanes = clip['parameterLanes']
    clip['parameterLanes'] = [lane for lane in lanes if lane['parameterId'] != parameter]
    require(len(lanes) - len(clip['parameterLanes']) == 1, f'The {parameter} lane is missing')
    write(destination, alternate)
    return destination


def verify_edits(app, manifest, scene, tracks, work):
    project = manifest.parent
    a, b = work / 'Before.wav', work / 'After.wav'
    keys = tracks['Airlock chords'][0]
    fixed = deepcopy(scene)
    for name, parameter, authored in (('Reach saw', 'layerBPhaseScatter', 45.),
                                       ('Airlock chords', 'layerAPhaseScatter', 31.),
                                       ('Overhead tone', 'layerAPhaseScatter', 22.)):
        slot = fixed['tracks'][tracks[name][0] - 1]['instrumentPlugin']
        change_parameter(slot, project, parameter, authored, 0.)
    alternate = project / FIXED
    write(alternate, fixed)
    render(app, alternate, a, keys)
    render(app, manifest, b, keys)
    left_info, right_info = riff(a), riff(b)
    require(left_info['frames'] == right_info['frames'], 'Phase scatter changed when the chord entered')
    x, y = wav_samples(a, left_info), wav_samples(b, right_info)
    power = sum(s * s for s in y)
    scatter = sum((u - v) ** 2 for u, v in zip(x, y)) / power
    require(scatter > .003, 'The chord study did not exercise variable oscillator starts')
    a.unlink()

    const = without_lane(scene, keys, 'wetWidth', project / UNITY)
    render(app, const, a, keys)
    fixed_info = riff(a)
    require(fixed_info['frames'] == right_info['frames'], 'Chorus width changed the audio timeline')
    x = wav_samples(a, fixed_info)
    mid = max(abs((x[i] + x[i + 1]) - (y[i] + y[i + 1])) for i in range(0, len(y), 2)) * .5
    side_a = sum((x[i] - x[i + 1]) ** 2 for i in range(0, len(x), 2))
    side_b = sum((y[i] - y[i + 1]) ** 2 for i in range(0, len(y), 2))
    width_delta = sum((u - v) ** 2 for u, v in zip(x, y)) / power
    require(mid < .00001 and side_b > side_a and width_delta > .0001,
            f'Chorus lost its mid or widening effect ({mid:.9f}, {width_delta:.6f})')
    chorus = work / 'Pressure Lock - Airlock width A-B.mp3'
    boost = min(9., -2. - max(measured(wav)['truePeakDBTP'] for wav in (a, b)))
    pair(a, b, chorus, right_info['frames'] / right_info['rate'], boost)
    a.unlink()
    b.unlink()

    saw = tracks['Reach saw'][0]
    closed = without_lane(scene, saw, 'macro1', project / CLOSED)
    render(app, closed, a, saw)
    render(app, manifest, b, saw)
    pair_info = [riff(file) for file in (a, b)]
    x, y = (wav_samples(file, info) for file, info in zip((a, b), pair_info))
    reach_delta = sum((u - v) ** 2 for u, v in zip(x, y)) / sum(v * v for v in y)
    require(pair_info[0]['frames'] == pair_info[1]['frames'] and reach_delta > .03,
            f'Reach automation lacked an audible opening ({reach_delta:.6f})')
    reach = work / 'Pressure Lock - Reach saw A-B.mp3'
    boost = min(8., -2. - max(measured(wav)['truePeakDBTP'] for wav in (a, b)))
    pair(a, b, reach, pair_info[0]['frames'] / pair_info[0]['rate'], boost)
    a.unlink()
    b.unlink()
    return (chorus, reach), {'scatterRelativeDifference': scatter, 'widthRelativeDifference': width_delta,
                            'widthMidResidualFS': mid, 'widthSideEnergyRatio': side_b / side_a,
                            'reachRelativeDifference': reach_delta}


def qualify(app, unpack, release):
    destinations = {name: release / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in destinations.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='pressure-lock-', dir=release) as temp:
        work = Path(temp)
        project = work / TITLE
        run([app, '--create-demo', project, '--pressure-lock'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks, production = check_arrangement(project, scene)
        midi = check_midi(project, scene, app, work)
        previews, effects = verify_edits(app, main, scene, tracks, work)
        wav, field = work / 'Master.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', wav, '--stereo-report', field])
        info = riff(wav)
        frames = round(352 * 60 / 128 * 48000) + round(2.85 * 48000)
        require((info['rate'], info['bits'], info['channels'], info['frames']) == (48000, 24, 2, frames),
                'Pressure Lock lost its stereo delivery format or tail')
        pcm, levels, stereo = pcm_hash(wav, info), measured(wav), load(field)
        require(-18. < levels['integratedLUFS'] < -9. and levels['truePeakDBTP'] <= -.7 and
                stereo['bassUnder120Hz']['monoLossDb'] < .25, f'Unexpected master level or low mono fold ({levels})')
        song = work / 'Pressure Lock.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', wav, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', 'title=Pressure Lock', song])
        require(measured(song)['truePeakDBTP'] < 0., 'Encoded Pressure Lock master clips')
        wav.unlink()

        archive = work / 'Pressure Lock.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', archive])
        run([unpack, 'verify', archive])
        restored = work / 'Restored'
        run([unpack, 'extract', archive, restored])
        require(all((restored / variant).is_file() for variant in (FIXED, UNITY, CLOSED)),
                'Comparison edits were lost on transfer')
        run([app, '--render-project', restored / main.name, '--output', wav])
        require(pcm_hash(wav, riff(wav)) == pcm, 'Portable replay changed the Pressure Lock master')
        report = work / 'Pressure Lock qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(archive), 'masterPCM': pcm, 'frames': frames,
                       'master': levels, 'masterStereo': stereo, 'identicalPortableRecall': True,
                       'sourceScore': production, 'effects': effects, 'midi': midi,
                       'listeningSHA256': {file.name: sha(file) for file in (song, *previews)}})
        paths = [(item, 'Listening examples') for item in (song, *previews)]
        paths += [(archive, 'Example Projects'), (report, 'Qualification')]
        require(not any((destinations[subdir] / file.name).exists() for file, subdir in paths),
                'Choose new Pressure Lock release destinations')
        for file, subdir in paths:
            file.rename(destinations[subdir] / file.name)
    print(f'Passed the {frames:,}-frame Pressure Lock master, stereo chorus A/B and exact portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('release', type=Path)
    args = cli.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.release.resolve())
