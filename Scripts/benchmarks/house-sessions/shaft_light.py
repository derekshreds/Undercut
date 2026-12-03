#!/usr/bin/env python3
"""Render the Shaft Light original and qualify velocity response and limiter recovery."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, slot_state, write

TITLE = 'Shaft Light'
CLASSIC = '45% envelope response.undercut'
FIXED = 'Fixed master release.undercut'


def inspect(project, scene):
    require((scene['name'], scene['bpm'], scene['bars'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 126, 76, 128, 160), 'Unexpected Shaft Light timing')
    tracks = {track['name']: (i + 1, track) for i, track in enumerate(scene['tracks'])}
    kick, floor, saw, bass, slat, left, right, plate = (
        tracks[name][1] for name in ('Shaft kick', 'B floor', 'Shaft saw', 'Lower rail', 'Spring slats',
                                     'Slat departures', 'Opposite wall', 'Crosslight plate'))
    offset = sum(.009 < abs(start - round(start * 4) / 4) < .12 for start, _ in notes(floor))
    require(len(kick['clips']) > 255 and offset >= 175 and kick['pan'] == floor['pan'] == 0 and
            floor['outputId'] == saw['outputId'] == bass['id'], 'The independent bass floor is missing')
    require(all(track['inserts'][0]['sidechainTrackId'] == kick['id'] for track in (bass, left, plate)) and
            [send['targetId'] for send in slat['sends']] == [left['id'], right['id']],
            'The dry key or stereo throws changed')
    for i, send in enumerate(slat['sends']):
        bars = sorted({int(point['beat'] / 4) for point in send['automation']
                       if 128 <= point['beat'] < 160 and point['value'] > .2})
        require(bars == list(range(32 + i, 40, 2)), 'The slat accents no longer trade sides by bar')
    require(b'Open the shaft' in slot_state(saw['instrumentPlugin'], project) and
            any(lane['parameterId'] == 'macro1' and max(p['value'] for p in lane['points']) > .9
                for lane in saw['parameterLanes']) and
            all((project / 'Sources/Audio/Shaft kit' / name).is_file()
                for name in ('Spring slat.wav', 'Air over steel.wav')), 'Missing macro or original percussion')
    return tracks, {'kickHits': len(kick['clips']), 'offGridBassNotes': offset, 'chapters': guide(project, scene)}


def qualify_edits(app, project, main, scene, tracks, work):
    older = deepcopy(scene)
    for name, parameter, amount in (('Shaft saw', 'layerBFilterEnvVelocity', 89.),
                                    ('Crosslight chords', 'layerAFilterEnvVelocity', 86.)):
        slot = older['tracks'][tracks[name][0] - 1]['instrumentPlugin']
        change_parameter(slot, project, parameter, amount, 45.)
    write(project / CLASSIC, older)
    fixed = deepcopy(scene)
    change_parameter(fixed['masterPostFx'][0], project, 'releaseMode', 1., 0.)
    write(project / FIXED, fixed)

    effects, previews = {}, []
    a, b = work / 'Before.wav', work / 'After.wav'
    for file, stem, label, threshold in ((CLASSIC, tracks['Crosslight chords'][0], 'Filter accents A-B', .001),
                                          (FIXED, None, 'Fixed then adaptive release', .00006)):
        render(app, project / file, a, stem)
        render(app, main, b, stem)
        info = riff(a), riff(b)
        require(all(item['frames'] == 731429 for item in info), 'The effect moved the downbeat or loop boundary')
        x, y = (wav_samples(wav, item) for wav, item in zip((a, b), info))
        energy = sum(v * v for v in y)
        require(energy > .0001, f'{label} is silent')
        change = sum((u - v) ** 2 for u, v in zip(x, y)) / energy
        require(change > threshold, f'{label} did not separate audibly ({change:.8f})')
        metrics = [measured(wav) for wav in (a, b)]
        target = min(level['integratedLUFS'] for level in metrics)
        matched = [target - level['integratedLUFS'] for level in metrics]
        boost = min(7. if stem else 2., -2. - max(item['truePeakDBTP'] + gain for item, gain in zip(metrics, matched)))
        if stem is None:
            require(all(item['truePeakDBTP'] <= -.7 for item in metrics), 'A limiter release mode crossed the peak bound')
        preview = work / f'{TITLE} - {label}.mp3'
        pair(a, b, preview, info[1]['frames'] / info[1]['rate'], boost + matched[0], boost + matched[1])
        previews.append(preview)
        effects[label] = {'relativeDifference': change, 'levels': metrics, 'loudnessMatchingDB': matched}
        a.unlink()
        b.unlink()
    return previews, effects


def qualify(app, unpack, release):
    folders = {name: release / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in folders.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='shaft-light-', dir=release) as temporary:
        work = Path(temporary)
        project = work / TITLE
        run([app, '--create-demo', project, '--shaft-light'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks, score = inspect(project, scene)
        midi = check_midi(project, scene, app, work)
        previews, effects = qualify_edits(app, project, main, scene, tracks, work)
        pcm_file, report_file = work / 'Master.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', pcm_file, '--stereo-report', report_file])
        info = riff(pcm_file)
        frames = round(304 * 60 / 126 * 48000) + round(2.75 * 48000)
        require((info['rate'], info['channels'], info['bits'], info['frames']) == (48000, 2, 24, frames),
                'Shaft Light lost its delivery format or tail')
        pcm, loudness, stereo = pcm_hash(pcm_file, info), measured(pcm_file), load(report_file)
        require(-18. < loudness['integratedLUFS'] < -9. and loudness['truePeakDBTP'] <= -.7 and
                stereo['bassUnder120Hz']['monoLossDb'] < .25, f'Unexpected master or mono low end ({loudness})')
        song = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', pcm_file, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', f'title={TITLE}', song])
        require(measured(song)['truePeakDBTP'] < 0., 'The encoded master clips')
        pcm_file.unlink()
        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Restored'
        run([unpack, 'extract', package, restored])
        require(all((restored / name).is_file() for name in (CLASSIC, FIXED)), 'The editable alternatives failed to transfer')
        run([app, '--render-project', restored / main.name, '--output', pcm_file])
        require(pcm_hash(pcm_file, riff(pcm_file)) == pcm, 'Portable recall changed the Shaft Light master')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'frames': frames,
                       'masterPCM': pcm, 'master': loudness, 'masterStereo': stereo, 'identicalPortableRecall': True,
                       'sourceScore': score, 'effects': effects, 'midi': midi,
                       'listeningSHA256': {file.name: sha(file) for file in (song, *previews)}})
        outputs = [(file, 'Listening examples') for file in (song, *previews)]
        outputs += [(package, 'Example Projects'), (report, 'Qualification')]
        require(not any((folders[key] / file.name).exists() for file, key in outputs), 'Choose new release outputs')
        for file, key in outputs:
            file.rename(folders[key] / file.name)
    print(f'Passed the {frames:,}-frame Shaft Light master, filter response, adaptive release and portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('release', type=Path)
    args = cli.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.release.resolve())
