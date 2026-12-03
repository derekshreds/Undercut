#!/usr/bin/env python3
"""Render and verify the original Night Clutch session and its two effect auditions."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, slot_state, write

TITLE = 'Night Clutch'
DRY_DRIVE = 'Clutch filter drive off.undercut'
SHARP_ECHO = 'Copper bounce without diffusion.undercut'


def check_arrangement(project, scene):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 80, 127, 128, 160), 'Unexpected Night Clutch timeline')
    tracks = {t['name']: (i + 1, t) for i, t in enumerate(scene['tracks'])}
    kick, floor, saw, bass, metal, copper, bounce, opposite = (
        tracks[name][1] for name in ('Clutch kick', 'A-flat floor', 'Clutch saw', 'Drive housing', 'Rotor teeth',
                                     'Copper zips', 'Copper bounce', 'Opposite reflections'))
    off_grid = sum(.008 < abs(start - round(start * 4) / 4) < .12 for start, _ in notes(floor))
    require(len(kick['clips']) > 280 and off_grid >= 200 and kick['pan'] == floor['pan'] == 0 and
            floor['outputId'] == saw['outputId'] == bass['id'] and
            bass['inserts'][0]['sidechainTrackId'] == kick['id'], 'The centered kick-keyed floor changed')
    require(b'Pull through' in slot_state(saw['instrumentPlugin'], project) and
            any(l['parameterId'] == 'macro1' and max(p['value'] for p in l['points']) > .9
                for l in saw['parameterLanes']) and len(metal['panAutomation']) > 65,
            'Missing motor movement or saw macro')
    require([route['targetId'] for route in copper['sends']] == [bounce['id'], opposite['id']] and
            all((project / 'Sources/Audio/Clutch kit' / name).is_file()
                for name in ('Copper zip.wav', 'Hydraulic hiss.wav')), 'Missing original percussion or stereo returns')
    for i, send in enumerate(copper['sends']):
        bars = {int(p['beat'] / 4) for p in send['automation']
                if 128 <= p['beat'] < 160 and p['value'] > .2}
        require(sorted(bars) == list(range(32 + i, 40, 2)), 'The alternating throw pattern changed')
    return tracks, {'kickHits': len(kick['clips']), 'offGridBassNotes': off_grid, 'chapters': guide(project, scene)}


def compare_effects(app, main, scene, tracks, work):
    project = main.parent
    saw, echo = tracks['Clutch saw'][0], tracks['Copper bounce'][0]
    frames = round(160 * 60 / 127 * 48000) - round(128 * 60 / 127 * 48000)
    effects, listening = {}, []
    a, b = work / 'A.wav', work / 'B.wav'
    for index, parameter, value, label, filename, threshold in (
            (saw, 'layerBFilterDrive', 7.3, 'Filter drive A-B', DRY_DRIVE, .0004),
            (echo, 'diffusion', 64., 'Echo diffusion A-B', SHARP_ECHO, .025)):
        alternate = deepcopy(scene)
        strip = alternate['tracks'][index - 1]
        slot = strip['instrumentPlugin'] if index == saw else strip['inserts'][0]
        change_parameter(slot, project, parameter, value, 0.)
        version = project / filename
        write(version, alternate)
        render(app, version, a, index)
        render(app, main, b, index)
        bounds = [riff(file) for file in (a, b)]
        require(all(info['frames'] == frames for info in bounds), f'{label} changed the loop timing')
        first, second = (wav_samples(file, info) for file, info in zip((a, b), bounds))
        energy = sum(y * y for y in second)
        require(energy > .0001, f'{label} has no signal')
        change = sum((x - y) ** 2 for x, y in zip(first, second)) / energy
        require(change > threshold, f'{label} did not separate audibly ({change:.7f})')
        preview = work / f'{TITLE} - {label}.mp3'
        gain = min(10., -2. - max(measured(file)['truePeakDBTP'] for file in (a, b)))
        pair(a, b, preview, frames / bounds[0]['rate'], gain)
        a.unlink()
        b.unlink()
        effects[label] = {'relativeDifference': change}
        listening.append(preview)
    return listening, effects


def qualify(app, unpack, stage):
    destinations = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in destinations.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='night-clutch-', dir=stage) as temporary:
        work = Path(temporary)
        project = work / TITLE
        run([app, '--create-demo', project, '--night-clutch'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks, score = check_arrangement(project, scene)
        midi = check_midi(project, scene, app, work)
        previews, effects = compare_effects(app, main, scene, tracks, work)
        wav, field = work / 'Master.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', wav, '--stereo-report', field])
        info = riff(wav)
        frames = round(320 * 60 / 127 * 48000) + round(2.65 * 48000)
        require((info['rate'], info['channels'], info['bits'], info['frames']) == (48000, 2, 24, frames),
                'The master lost its delivery format, arrangement length, or tail')
        pcm, loudness, stereo = pcm_hash(wav, info), measured(wav), load(field)
        require(-18. < loudness['integratedLUFS'] < -9. and loudness['truePeakDBTP'] <= -.7 and
                stereo['bassUnder120Hz']['monoLossDb'] < .25,
                f'Master level or low mono fold changed ({loudness})')
        song = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', wav, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', f'title={TITLE}', song])
        require(measured(song)['truePeakDBTP'] < 0., 'The encoded master clips')
        wav.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Restored'
        run([unpack, 'extract', package, restored])
        require(all((restored / name).is_file() for name in (DRY_DRIVE, SHARP_ECHO)),
                'The editable alternatives failed to transfer')
        run([app, '--render-project', restored / main.name, '--output', wav])
        require(pcm_hash(wav, riff(wav)) == pcm, 'Working transfer changed the Night Clutch master')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'frames': frames, 'masterPCM': pcm,
                       'master': loudness, 'masterStereo': stereo, 'identicalPortableRecall': True,
                       'sourceScore': score, 'effects': effects, 'midi': midi,
                       'listeningSHA256': {file.name: sha(file) for file in (song, *previews)}})
        outputs = [(file, 'Listening examples') for file in (song, *previews)]
        outputs += [(package, 'Example Projects'), (report, 'Qualification')]
        require(not any((destinations[key] / file.name).exists() for file, key in outputs), 'Choose new release outputs')
        for file, key in outputs:
            file.rename(destinations[key] / file.name)
    print(f'Passed the {frames:,}-frame Night Clutch master, filter drive, echo diffusion and portable recall.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
