#!/usr/bin/env python3
"""Qualify key filtering and slower duck attack against the same Shaft Light loop."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, guide, load, measured, pcm_hash, require, riff, run, sha, write

TITLE = 'Shaft Light - Space Between Hits'
FAST = 'Echo duck attack at 6 ms.undercut'
FULL_KEY = 'Full-band plate key.undercut'
BOTH = 'Original detector settings.undercut'
FRAMES = 731429


def author(app, project):
    run([app, '--create-demo', project, '--shaft-light'])
    main = project / 'Session.undercut'
    scene = load(main)
    scene['name'] = TITLE
    scene['loopEnabled'] = True
    require((scene['bpm'], scene['loopStart'], scene['loopEnd']) == (126, 128, 160),
            'The Shaft Light drop moved')
    tracks = {track['name']: i for i, track in enumerate(scene['tracks'])}
    echo, halo, bass = (tracks[name] for name in ('Slat departures', 'Crosslight plate', 'B floor'))
    kickoff = scene['tracks'][tracks['Shaft kick']]['id']
    for index, control, old, new, depth_before, depth_after, gain in (
            (echo, 'duckAttackMs', 6., 44., 6.8, 18., 1.92),
            (halo, 'detectorHP', 0., 158., 7.9, 16.5, 1.96)):
        track = scene['tracks'][index]
        track['gain'] = gain
        slot = track['inserts'][0]
        require(slot['sidechainTrackId'] == kickoff, 'The echo or plate lost its original kick key')
        change_parameter(slot, project, control, old, new)
        change_parameter(slot, project, 'ducking', depth_before, depth_after)
    # Bring these two returns forward in every version so their different
    # detector envelopes are audible in the mix as well as on the solo prints.
    featured = {scene['tracks'][i]['id'] for i in (echo, halo)}
    for track in scene['tracks']:
        for send in track.get('sends', []):
            if send['targetId'] in featured:
                send['gain'] *= 1.34
                for point in send.get('automation', []):
                    point['value'] *= 1.34
    write(main, scene)
    for name, edits in ((FAST, ((echo, 'duckAttackMs', 44., 6.),)),
                        (FULL_KEY, ((halo, 'detectorHP', 158., 0.),)),
                        (BOTH, ((echo, 'duckAttackMs', 44., 6.), (halo, 'detectorHP', 158., 0.)))):
        variant = deepcopy(scene)
        for track, control, new, old in edits:
            change_parameter(variant['tracks'][track]['inserts'][0], project, control, new, old)
        write(project / name, variant)
    guide_file = project / 'Guides/Production.json'
    notes = load(guide_file)
    notes['name'] = TITLE
    notes['summary'] = ('An eight-bar comparison of the same slat throws with two duck attacks, '
                        'and the same late plate with either the whole kick or its upper transient as key.')
    notes['chapters'][1].update(title='Let the first echo through', parameter='duckAttackMs',
                                body='The same kick has time to let the echo through before the wet gain falls. Compare 6 ms and 44 ms.')
    notes['chapters'][2].update(title='Take the kick body out of the detector', parameter='detectorHP',
                                body='At 158 Hz Halo’s detector rejects more kick body. Compare the same reverb with the full-band key.')
    write(guide_file, notes)
    return main, scene, (echo + 1, halo + 1, bass + 1)


def audition(app, main, variant, work, stem, title, minimum):
    a, b = work / 'Before.wav', work / 'After.wav'
    render(app, main.parent / variant, a, stem)
    render(app, main, b, stem)
    formats = riff(a), riff(b)
    require(all(info['frames'] == FRAMES for info in formats), f'{title} changed the loop frames')
    x, y = (wav_samples(wav, info) for wav, info in zip((a, b), formats))
    before, after = sum(v * v for v in x), sum(v * v for v in y)
    require(min(before, after) > .00001, f'{title} has no program')
    difference = sum((u - v) ** 2 for u, v in zip(x, y)) / after
    require(difference > minimum, f'{title} did not separate audibly ({difference:.8f})')
    if stem is not None:
        require(after / before > 1.04, f'{title} did not let more of the original return through')
    preview = work / f'{TITLE} - {title} A-B.mp3'
    boost = min(11. if stem else 2., -2. - max(measured(wav)['truePeakDBTP'] for wav in (a, b)))
    pair(a, b, preview, FRAMES / formats[1]['rate'], boost)
    data = {'relativeDifference': difference, 'energyRatio': after / before,
            'afterPCM': pcm_hash(b, formats[1])}
    a.unlink()
    b.unlink()
    return preview, data


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in folders.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='shaft-space-', dir=stage) as temporary:
        work = Path(temporary)
        project = work / TITLE
        main, scene, (echo, halo, bass) = author(app, project)
        notes = guide(project, scene)
        effects, previews = {}, []
        for alternate, stem, name, minimum in ((FAST, echo, 'Echo duck attack', .003),
                                                (FULL_KEY, halo, 'Plate detector', .020),
                                                (BOTH, None, 'Full mix', .00002)):
            file, effects[name] = audition(app, main, alternate, work, stem, name, minimum)
            previews.append(file)
        a, b = work / 'Floor before.wav', work / 'Floor after.wav'
        render(app, project / BOTH, a, bass)
        render(app, main, b, bass)
        require(pcm_hash(a, riff(a)) == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -70.,
                'The effect controls changed the dry bass floor')
        a.unlink()
        b.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Restored'
        run([unpack, 'extract', package, restored])
        require(all((restored / name).is_file() for name in (FAST, FULL_KEY, BOTH)),
                'The editable alternatives failed to transfer')
        render(app, restored / main.name, b)
        master = effects['Full mix']['afterPCM']
        require(pcm_hash(b, riff(b)) == master, 'Portable recall changed the space between hits')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'masterPCM': master,
                       'frames': FRAMES, 'identicalPortableRecall': True, 'floorPCMUnchanged': True,
                       'effects': effects, 'chapters': notes,
                       'listeningSHA256': {file.name: sha(file) for file in previews}})
        files = [(file, folders['Listening examples'] / file.name) for file in previews]
        files += [(package, folders['Example Projects'] / package.name), (report, folders['Qualification'] / report.name)]
        require(not any(destination.exists() for _, destination in files), 'Choose new Shaft Light study outputs')
        for source, destination in files:
            source.rename(destination)
    print(f'Passed both detector comparisons, sample-identical bass and {FRAMES:,}-frame portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('stage', type=Path)
    args = cli.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
