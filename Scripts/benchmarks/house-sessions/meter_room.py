#!/usr/bin/env python3
"""Render, measure and transfer the editable Meter Room factory project."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from swing_edit import render, wav_samples
from turnaround import pair
from verify import (change_parameter, check_midi, guide, load, measured, pcm_hash,
                    require, riff, run, sha, slot_state, write)

TITLE = 'Meter Room'
LEFT = 'Both first taps left.undercut'
FIXED = 'Fixed oscillator pitch.undercut'


def check_arrangement(project, scene):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 72, 130, 128, 160), 'Unexpected Meter Room timeline')
    tracks = {t['name']: (i + 1, t) for i, t in enumerate(scene['tracks'])}
    _, kick = tracks['Heel']
    _, floor = tracks['G floor']
    _, low = tracks['Low pressure']
    _, saw = tracks['Valve saw']
    _, slate = tracks['Slate knocks']
    _, hats = tracks['Shutter hats']
    left, right = (tracks[name][1] for name in ('Leftward throw', 'Rightward throw'))
    off_grid = sum(.008 < abs(start - round(start * 4) / 4) < .10 for start, _ in notes(floor))
    require(len(kick['clips']) >= 250 and off_grid >= 140 and floor['pan'] == kick['pan'] == 0 and
            floor['outputId'] == saw['outputId'] == low['id'] and low['inserts'][0]['sidechainTrackId'] == kick['id'],
            'The arrangement lost its kick-keyed independent floor or off-grid pocket')
    require(b'Open the valve' in slot_state(saw['instrumentPlugin'], project) and
            any(row['parameterId'] == 'macro1' and max(p['value'] for p in row['points']) > .85
                for row in saw['parameterLanes']) and
            any(row['parameterId'] == 'mix' for row in slate['parameterLanes']) and len(hats['panAutomation']) >= 50,
            'The arrangement lost its saw, percussion color or pan gestures')
    admissions = {}
    for send, track in zip(slate['sends'], (left, right)):
        require(send['targetId'] == track['id'] and send['enabled'] and send['gain'] == 0,
                'A stereo throw is routed incorrectly')
        bars = {int(point['beat'] / 4) for point in send['automation'] if point['value'] > .2 and
                128. <= point['beat'] < 160.}
        admissions[track['name']] = sorted(bars)
    require(admissions == {'Leftward throw': [32, 34, 36, 38], 'Rightward throw': [33, 35, 37, 39]},
            'The drop no longer alternates its echo sends by bar')
    require(all((project / f'Sources/Audio/Meter kit/{name}.wav').is_file()
                for name in ('Slate knock', 'Gate chain', 'Valve hiss')), 'Original percussion files are missing')
    return tracks, {'kickHits': len(kick['clips']), 'offGridBassNotes': off_grid, 'echoBarsZeroBased': admissions,
                    'chapters': guide(project, scene)}


def variants_and_listening(app, manifest, scene, tracks, work):
    project = manifest.parent
    flipped = deepcopy(scene)
    right_index = tracks['Rightward throw'][0]
    change_parameter(flipped['tracks'][right_index - 1]['inserts'][0], project, 'firstSide', 1., 0.)
    write(project / LEFT, flipped)

    fixed = deepcopy(scene)
    for track, parameter, drift in (('Valve saw', 'layerBPitchDrift', 6.3),
                                    ('Meter chords', 'layerAPitchDrift', 4.3),
                                    ('Overtone', 'layerAPitchDrift', 5.8)):
        slot = fixed['tracks'][tracks[track][0] - 1]['instrumentPlugin']
        change_parameter(slot, project, parameter, drift, 0.)
    write(project / FIXED, fixed)

    left, right = work / 'Left.wav', work / 'Right.wav'
    render(app, project / LEFT, left, right_index)
    render(app, manifest, right, right_index)
    left_info, right_info = riff(left), riff(right)
    require(left_info['frames'] == right_info['frames'], 'Echo first side altered timing bounds')
    x, y = wav_samples(left, left_info), wav_samples(right, right_info)
    changed = sum((a - b) ** 2 for a, b in zip(x, y))
    power = sum(b * b for b in y)
    mirrored = max(abs(x[i ^ 1] - b) for i, b in enumerate(y))
    require(power > 1.e-5 and changed / power > .75 and mirrored < .00001,
            f'First-side comparison lost its channel mirror ({mirrored:.8f} FS)')
    preview = work / 'Meter Room - Left then right first repeat.mp3'
    boost = min(12., -2. - max(measured(left)['truePeakDBTP'], measured(right)['truePeakDBTP']))
    pair(left, right, preview, right_info['frames'] / right_info['rate'], boost)
    left.unlink()
    right.unlink()

    saw = tracks['Valve saw'][0]
    render(app, project / FIXED, left, saw)
    render(app, manifest, right, saw)
    info_left, info_right = riff(left), riff(right)
    x, y = wav_samples(left, info_left), wav_samples(right, info_right)
    difference = sum((a - b) ** 2 for a, b in zip(x, y)) / sum(b * b for b in y)
    require(info_left['frames'] == info_right['frames'] and difference > .00001,
            'The recorded Valve passage did not exercise pitch drift')
    return preview, {'echoMirrorDeltaFS': mirrored, 'echoRelativeDirectionChange': changed / power,
                     'sawRelativeDriftChange': difference}


def qualify(app, unpack, release):
    destinations = {name: release / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in destinations.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='meter-room-', dir=release) as temp:
        work = Path(temp)
        project = work / TITLE
        run([app, '--create-demo', project, '--meter-room'])
        manifest = project / 'Session.undercut'
        scene = load(manifest)
        tracks, production = check_arrangement(project, scene)
        midi = check_midi(project, scene, app, work)
        preview, effects = variants_and_listening(app, manifest, scene, tracks, work)
        wav, field = work / 'Master.wav', work / 'Stereo.json'
        run([app, '--render-project', manifest, '--output', wav, '--stereo-report', field])
        info = riff(wav)
        frames = round(288 * 60 / 130 * 48000) + round(2.7 * 48000)
        require((info['rate'], info['bits'], info['channels'], info['frames']) == (48000, 24, 2, frames),
                'Meter Room master lost its format, arrangement length or return tail')
        pcm, master, stereo = pcm_hash(wav, info), measured(wav), load(field)
        require(-18. < master['integratedLUFS'] < -9. and master['truePeakDBTP'] <= -.7 and
                stereo['bassUnder120Hz']['monoLossDb'] < .25,
                f'Meter Room master level or low mono fold changed ({master})')
        song = work / 'Meter Room.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', wav, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', 'title=Meter Room', song])
        require(measured(song)['truePeakDBTP'] < 0., 'Encoded Meter Room master clips')
        wav.unlink()

        archive = work / 'Meter Room.undercutpack'
        run([app, '--pack-project', manifest, '--working', '--output', archive])
        run([unpack, 'verify', archive])
        restored = work / 'Restored'
        run([unpack, 'extract', archive, restored])
        require(all((restored / file).is_file() for file in (LEFT, FIXED)), 'Editable comparisons failed to transfer')
        run([app, '--render-project', restored / manifest.name, '--output', wav])
        require(pcm_hash(wav, riff(wav)) == pcm, 'Portable recall changed the Meter Room master')
        report = work / 'Meter Room qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(archive), 'masterPCM': pcm, 'frames': frames,
                       'master': master, 'masterStereo': stereo, 'identicalPortableRecall': True,
                       'sourceScore': production, 'effects': effects, 'midi': midi,
                       'listeningSHA256': {file.name: sha(file) for file in (song, preview)}})
        deliver = [(archive, 'Example Projects'), (song, 'Listening examples'), (preview, 'Listening examples'),
                   (report, 'Qualification')]
        require(not any((destinations[subdir] / file.name).exists() for file, subdir in deliver),
                'Choose new Meter Room release destinations')
        for file, subdir in deliver:
            file.rename(destinations[subdir] / file.name)
    print(f'Passed the {frames:,}-frame Meter Room master, opposing echo sends and exact portable recall.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('release', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.release.resolve())
