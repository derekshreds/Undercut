#!/usr/bin/env python3
"""Qualify a filtered compressor key and crossing flanger feedback on Still Current."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from still_current import BPM, FRAMES, LOOP, RATE
from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, guide, load, measured, pcm_hash, require, riff, run, sha, write


TITLE = 'Still Current - Key and Space'
FULL_KEY = 'Chamber uses full key.undercut'
LOCAL_FEEDBACK = 'Side rail feeds each channel.undercut'
STATIC = 'Both controls off.undercut'


def author_alternates(project, scene, strip):
    full_key, local_feedback, standard = (deepcopy(scene) for _ in range(3))
    for version in (full_key, standard):
        press = version['tracks'][strip['Intake chamber'] - 1]['inserts'][1]
        change_parameter(press, project, 'keyLP', 520, 0)
    for version in (local_feedback, standard):
        rail = version['tracks'][strip['Side rail'] - 1]
        rail['parameterLanes'] = [lane for lane in rail['parameterLanes'] if lane['parameterId'] != 'crossFeedback']
    for name, version in ((FULL_KEY, full_key), (LOCAL_FEEDBACK, local_feedback), (STATIC, standard)):
        write(project / name, version)


def stereo_energy(samples):
    mid = sum((l + r) ** 2 for l, r in zip(samples[::2], samples[1::2]))
    side = sum((l - r) ** 2 for l, r in zip(samples[::2], samples[1::2]))
    return side / mid


def compare(app, main, alt, stem, label, minimum, work):
    a, b = work / 'Before.wav', work / 'After.wav'
    render(app, main.parent / alt, a, stem)
    render(app, main, b, stem)
    first, second = (wav_samples(wav, riff(wav)) for wav in (a, b))
    require(len(first) == len(second) == 2 * FRAMES, f'{label} shifted the drop')
    before, after = (sum(x * x for x in samples) for samples in (first, second))
    require(after > .001 and before > .001, f'{label} lost its return feed')
    delta = sum((x - y) ** 2 for x, y in zip(first, second)) / after
    require(delta > minimum, f'{label} did not separate ({delta:.7f})')
    proof = {'relativeDifference': delta, 'afterPCM': pcm_hash(b, riff(b))}
    if alt == FULL_KEY:
        proof['afterToBeforePower'] = after / before
        require(after / before > 1.025, 'The filtered detector did not leave more room between drum hits')
    else:
        ratios = stereo_energy(first), stereo_energy(second)
        require(abs(ratios[0] - ratios[1]) > .025, 'Crossing the feedback did not change the stereo field')
        proof['beforeSideToMid'] = ratios[0]
        proof['afterSideToMid'] = ratios[1]
    out = work / f'{TITLE} - {label} A-B.mp3'
    gain = min(11., -2. - max(measured(wav)['truePeakDBTP'] for wav in (a, b)))
    pair(a, b, out, FRAMES / RATE, gain)
    a.unlink()
    b.unlink()
    return out, proof


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in folders.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='current-key-space-', dir=stage) as directory:
        work = Path(directory)
        project = work / TITLE
        run([app, '--create-demo', project, '--still-current-key-space'])
        main = project / 'Session.undercut'
        scene = load(main)
        require(scene['name'] == TITLE and scene['loopEnabled'] and
                (scene['loopStart'], scene['loopEnd'], scene['bpm']) == (*LOOP, BPM),
                'The original loop or groove changed')
        strip = {track['name']: i + 1 for i, track in enumerate(scene['tracks'])}
        chamber = scene['tracks'][strip['Intake chamber'] - 1]
        chassis = scene['tracks'][strip['Drum chassis'] - 1]
        require(chamber['inserts'][1]['sidechainTrackId'] == chassis['id'],
                'The chamber is not following the dry drums')
        chapters = guide(project, scene)
        author_alternates(project, scene, strip)
        audio, effects = [], {}
        for alternative, track, label, minimum in (
                (FULL_KEY, 'Intake chamber', 'Filtered compressor key', .004),
                (LOCAL_FEEDBACK, 'Side rail', 'Stereo cross-feedback', .025)):
            output, effects[label] = compare(app, main, alternative, strip[track], label, minimum, work)
            audio.append(output)
        a, b = work / 'Floor before.wav', work / 'Floor after.wav'
        render(app, main.parent / STATIC, a, strip['A floor'])
        render(app, main, b, strip['A floor'])
        require(pcm_hash(a, riff(a)) == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -60.,
                'The return edits changed the separate A floor')
        a.unlink()
        b.unlink()
        render(app, main, b)
        info, levels = riff(b), measured(b)
        require(info['frames'] == FRAMES and levels['truePeakDBTP'] <= -.7,
                'The drop lost its length or peak margin')
        output = work / f'{TITLE} - Drop.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', b, '-c:a', 'libmp3lame', '-b:a', '320k', output])
        require(measured(output)['truePeakDBTP'] < 0., 'The encoded drop clips')
        audio.append(output)
        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        recovered = work / 'Recalled'
        run([unpack, 'extract', package, recovered])
        require(all((recovered / name).is_file() for name in (FULL_KEY, LOCAL_FEEDBACK, STATIC)),
                'The editable alternate mixes did not transfer')
        render(app, recovered / main.name, a)
        master = pcm_hash(b, info)
        require(master == pcm_hash(a, riff(a)), 'Portable recall changed the drop')
        proof = work / f'{TITLE} qualification.json'
        write(proof, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'masterPCM': master, 'frames': FRAMES,
                      'identicalPortableRecall': True, 'floorPCMUnchanged': True, 'master': levels,
                      'effects': effects, 'chapters': chapters, 'listeningSHA256': {file.name: sha(file) for file in audio}})
        outputs = [(file, folders['Listening examples'] / file.name) for file in audio]
        outputs += [(package, folders['Example Projects'] / package.name),
                    (proof, folders['Qualification'] / proof.name)]
        require(not any(dest.exists() for _, dest in outputs), 'Choose new Key and Space outputs')
        for file, dest in outputs:
            file.rename(dest)
    print(f'Passed the filtered compressor key, flanger cross-feedback, exact bass and {FRAMES:,}-frame portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('stage', type=Path)
    arguments = cli.parse_args()
    qualify(arguments.app.resolve(), arguments.unpack.resolve(), arguments.stage.resolve())
