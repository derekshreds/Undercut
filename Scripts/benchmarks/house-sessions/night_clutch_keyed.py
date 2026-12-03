#!/usr/bin/env python3
"""Render and verify kick-keyed Echo and Halo returns in Night Clutch."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, guide, load, measured, pcm_hash, require, riff, run, sha, write

TITLE = 'Night Clutch - Keyed Space'
INTERNAL = 'Input-driven ducking.undercut'
UNKEYED = 'Unkeyed returns.undercut'


def author(app, project):
    run([app, '--create-demo', project, '--night-clutch'])
    manifest = project / 'Session.undercut'
    scene = load(manifest)
    scene['name'] = TITLE
    scene['loopEnabled'] = True
    require((scene['bpm'], scene['loopStart'], scene['loopEnd']) == (127, 128, 160), 'Night Clutch drop moved')
    tracks = {t['name']: i for i, t in enumerate(scene['tracks'])}
    key = scene['tracks'][tracks['Clutch kick']]['id']
    echo, halo, floor = (tracks[name] for name in ('Copper bounce', 'Night plate', 'A-flat floor'))
    scene['tracks'][echo]['gain'] = 1.07
    scene['tracks'][halo]['gain'] = 1.12
    for index, depth, release, old_depth, old_release in (
            (echo, 18., 224., 4.9, 201.),
            (halo, 15.5, 185., 9., 241.)):
        slot = scene['tracks'][index]['inserts'][0]
        change_parameter(slot, project, 'duckSource', 0., 1.)
        change_parameter(slot, project, 'ducking', old_depth, depth)
        change_parameter(slot, project, 'duckRelease', old_release, release)
        slot['sidechainTrackId'] = key
    write(manifest, scene)
    internal, unkeyed = deepcopy(scene), deepcopy(scene)
    for index in (echo, halo):
        change_parameter(internal['tracks'][index]['inserts'][0], project, 'duckSource', 1., 0.)
        del unkeyed['tracks'][index]['inserts'][0]['sidechainTrackId']
    write(project / INTERNAL, internal)
    write(project / UNKEYED, unkeyed)
    guide_path = project / 'Guides/Production.json'
    notes = load(guide_path)
    notes['name'] = TITLE
    notes['summary'] = ('Two stereo returns share the dry Clutch kick as their detector. '
                        'The plate and copper echoes leave room for the kick at different release times.')
    notes['chapters'][1].update(title='Let the kick reopen the delay', parameter='duckSource',
                                body='The copper throw ducks when the dry kick hits the External key. Its diffusion and stereo clock still ring behind the pulse.')
    notes['chapters'][2].update(title='Breathe around the plate', parameter='duckSource',
                                body='The same kick lowers the plate while it hits. The two returns have independent depth and release.')
    write(guide_path, notes)
    return manifest, scene, (echo + 1, halo + 1, floor + 1)


def audition(app, project, manifest, work, stem, label, threshold):
    a, b = work / 'A.wav', work / 'B.wav'
    render(app, project / INTERNAL, a, stem)
    render(app, manifest, b, stem)
    ai, bi = riff(a), riff(b)
    require(ai['frames'] == bi['frames'] == 725669, f'{label} lost its sample alignment')
    x, y = (wav_samples(file, info) for file, info in ((a, ai), (b, bi)))
    energy = sum(value * value for value in y)
    require(energy > .0001, f'{label} is silent')
    delta = sum((s - t) ** 2 for s, t in zip(x, y)) / energy
    require(delta > threshold, f'{label} did not respond to the external key ({delta:.7f})')
    file = work / f'{TITLE} - {label} A-B.mp3'
    gain = min(10. if stem else 2., -2. - max(measured(wav)['truePeakDBTP'] for wav in (a, b)))
    pair(a, b, file, bi['frames'] / bi['rate'], gain)
    result = {'relativeDifference': delta, 'keyedPCM': pcm_hash(b, bi), 'frames': bi['frames']}
    if stem is not None:
        a.unlink()
        render(app, project / UNKEYED, a, stem)
        no_key = wav_samples(a, riff(a))
        ratio = energy / sum(value * value for value in no_key)
        require(len(no_key) == len(y) and 0. < ratio < .95, f'{label} did not duck below the unkeyed return ({ratio:.5f})')
        result['keyedToUnkeyedEnergy'] = ratio
    a.unlink()
    b.unlink()
    return file, result


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in folders.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='night-keyed-', dir=stage) as temp:
        work = Path(temp)
        project = work / TITLE
        manifest, scene, (echo, halo, floor) = author(app, project)
        score = guide(project, scene)
        files, effects = [], {}
        for stem, label, threshold in ((echo, 'Echo return', .025), (halo, 'Plate return', .035),
                                       (None, 'Full mix', .00008)):
            excerpt, effects[label] = audition(app, project, manifest, work, stem, label, threshold)
            files.append(excerpt)
        a, b = work / 'Floor internal.wav', work / 'Floor external.wav'
        render(app, project / INTERNAL, a, floor)
        render(app, manifest, b, floor)
        require(pcm_hash(a, riff(a)) == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -70.,
                'The original bass floor changed with the return detector')
        a.unlink()
        b.unlink()
        archive = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', manifest, '--working', '--output', archive])
        run([unpack, 'verify', archive])
        restored = work / 'Restored'
        run([unpack, 'extract', archive, restored])
        require(all((restored / name).is_file() for name in (INTERNAL, UNKEYED)), 'An editable key comparison failed to transfer')
        render(app, restored / manifest.name, b)
        full = effects['Full mix']
        require(pcm_hash(b, riff(b)) == full['keyedPCM'], 'Portable recall changed the keyed mix')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(archive), 'masterPCM': full['keyedPCM'],
                       'frames': full['frames'], 'identicalPortableRecall': True, 'floorPCMUnchanged': True,
                       'effects': effects, 'chapters': score,
                       'listeningSHA256': {file.name: sha(file) for file in files}})
        results = [(file, folders['Listening examples'] / file.name) for file in files]
        results += [(archive, folders['Example Projects'] / archive.name),
                    (report, folders['Qualification'] / report.name)]
        require(not any(destination.exists() for _, destination in results), 'Choose new Keyed Space outputs')
        for file, destination in results:
            file.rename(destination)
    print(f'Passed both external wet keys, a sample-identical low end and the {full["frames"]:,}-frame portable mix.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
