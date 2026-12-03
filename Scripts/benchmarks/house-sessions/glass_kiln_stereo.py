#!/usr/bin/env python3
"""Qualify alternating send throws, late reverb width and saw slope morph on Glass Kiln."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from glass_kiln import BPM, FRAMES, LOOP, RATE, power_pair
from swing_edit import render, wav_samples
from turnaround import pair
from verify import guide, load, measured, pcm_hash, require, riff, run, sha, write


TITLE = 'Glass Kiln - Stereo Moves'
RIGHT = 'Throws start on the right.undercut'
ROOM = 'Late field stays at 100 percent.undercut'
SAW = 'Layer B stays at 24 dB.undercut'
STATIC = 'All three controls held steady.undercut'


def author_alternates(project, scene, tracks):
    first, second, third, all_steady = (deepcopy(scene) for _ in range(4))

    def offset_send(version):
        clay = version['tracks'][tracks['Clay answers'] - 1]
        target = version['tracks'][tracks['Offset echo'] - 1]['id']
        return next(send for send in clay['sends'] if send['targetId'] == target)

    for point in offset_send(first)['balanceAutomation']:
        point['value'] = 1. - point['value']
        if point.get('incomingValue', -1.) >= 0.:
            point['incomingValue'] = 1. - point['incomingValue']
    offset_send(all_steady).pop('balanceAutomation')

    for versions, track, parameter in (((second, all_steady), 'Short reflection', 'lateWidth'),
                                       ((third, all_steady), 'Molten saw', 'layerBFilterPoleMorph')):
        for version in versions:
            strip = version['tracks'][tracks[track] - 1]
            lanes = strip['parameterLanes']
            strip['parameterLanes'] = [lane for lane in lanes if lane['parameterId'] != parameter]
            require(len(strip['parameterLanes']) == len(lanes) - 1, f'Missing authored lane {parameter}')
    for filename, version in ((RIGHT, first), (ROOM, second), (SAW, third), (STATIC, all_steady)):
        write(project / filename, version)


def side_test(before, after):
    onsets = {side: time * .001 * BPM / 60. for side, time in (('left', 103), ('right', 171))}
    windows = [(bar * 4 + 3.173, bar % 2 == 0) for bar in range(32, 40)]
    measured_sides = []
    for beat, starts_left in windows:
        side = 'left' if starts_left else 'right'
        alt = 'right' if starts_left else 'left'
        original = power_pair(after, beat + onsets[side] + .011, .10)
        flipped = power_pair(before, beat + onsets[alt] + .011, .10)
        reply = power_pair(after, beat + sum(onsets.values()) + .011, .10)
        strong = 0 if starts_left else 1
        require(original[strong] > 12 * original[1 - strong] and original[strong] > .0001 and
                flipped[1 - strong] > 12 * flipped[strong] and flipped[1 - strong] > .0001,
                'A written throw did not hit its assigned clock and first speaker')
        require(reply[1 - strong] > 4 * reply[strong] and reply[1 - strong] > .0001,
                'A cross-fed echo did not answer from the other speaker')
        measured_sides.append({'start': side, 'originalPower': original, 'reversedPower': flipped,
                               'replyPower': reply})
    return measured_sides


def compare(app, main, alternative, stem, label, threshold, work):
    a, b = work / 'A.wav', work / 'B.wav'
    render(app, main.parent / alternative, a, stem)
    render(app, main, b, stem)
    before, after = (wav_samples(file, riff(file)) for file in (a, b))
    require(len(before) == len(after) == 2 * FRAMES, 'A control edit shifted loop timing')
    power = sum(y * y for y in after)
    require(power > .001, f'{label} lost audible material')
    relative = sum((x - y) ** 2 for x, y in zip(before, after)) / power
    require(relative > threshold, f'{label} did not separate ({relative:.8f})')
    info = {'relativeDifference': relative, 'afterPCM': pcm_hash(b, riff(b))}
    if alternative == RIGHT:
        info['firstSpeakers'] = side_test(before, after)
    if alternative == ROOM:
        mid_error = .5 * max(abs((before[i] + before[i + 1]) - (after[i] + after[i + 1]))
                             for i in range(0, len(before), 2))
        require(mid_error < .000005, f'Late width changed the mono sum by {mid_error:.8f}')
        info['wetMidResidualFS'] = mid_error
    output = work / f'{TITLE} - {label} A-B.mp3'
    boost = min(11., -2. - max(measured(wav)['truePeakDBTP'] for wav in (a, b)))
    pair(a, b, output, FRAMES / RATE, boost)
    a.unlink()
    b.unlink()
    return output, info


def qualify(app, unpack, stage):
    deliver = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in deliver.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='kiln-stereo-', dir=stage) as temporary:
        work = Path(temporary)
        project = work / TITLE
        run([app, '--create-demo', project, '--glass-kiln-stereo'])
        main = project / 'Session.undercut'
        scene = load(main)
        require(scene['name'] == TITLE and scene['loopEnabled'] and
                (scene['loopStart'], scene['loopEnd'], scene['bpm']) == (*LOOP, BPM),
                'The stereo workshop lost its drop or tempo')
        tracks = {track['name']: i + 1 for i, track in enumerate(scene['tracks'])}
        lessons = guide(project, scene)
        author_alternates(project, scene, tracks)
        audio, effects = [], {}
        for version, track, label, minimum in (
                (RIGHT, 'Offset echo', 'Alternating throws', .2),
                (ROOM, 'Short reflection', 'Late width', .003),
                (SAW, 'Molten saw', 'Saw slope morph', .0015)):
            file, effects[label] = compare(app, main, version, tracks[track], label, minimum, work)
            audio.append(file)
        a, b = work / 'Before.wav', work / 'After.wav'
        render(app, project / STATIC, a, tracks['E floor'])
        render(app, main, b, tracks['E floor'])
        require(pcm_hash(a, riff(a)) == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -65.,
                'The stereo and synth edits changed the physical bass stem')
        a.unlink()
        b.unlink()
        render(app, main, b)
        fmt = riff(b)
        levels = measured(b)
        require(fmt['frames'] == FRAMES and levels['truePeakDBTP'] <= -.7,
                'The stereo drop lost its length or ceiling')
        drop = work / f'{TITLE} - Drop.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', b, '-c:a', 'libmp3lame', '-b:a', '320k', drop])
        audio.append(drop)
        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        recovered = work / 'Recovered'
        run([unpack, 'extract', package, recovered])
        require(all((recovered / name).is_file() for name in (RIGHT, ROOM, SAW, STATIC)),
                'The editable alternate sessions did not transfer')
        render(app, recovered / main.name, a)
        pcm = pcm_hash(b, fmt)
        require(pcm == pcm_hash(a, riff(a)), 'Portable recall changed the stereo drop')
        proof = work / f'{TITLE} qualification.json'
        write(proof, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'masterPCM': pcm,
                      'frames': FRAMES, 'floorPCMUnchanged': True, 'identicalPortableRecall': True,
                      'master': levels, 'effects': effects, 'chapters': lessons,
                      'listeningSHA256': {file.name: sha(file) for file in audio}})
        outputs = [(file, deliver['Listening examples'] / file.name) for file in audio]
        outputs += [(package, deliver['Example Projects'] / package.name),
                    (proof, deliver['Qualification'] / proof.name)]
        require(not any(dest.exists() for _, dest in outputs), 'Choose new Stereo Moves outputs')
        for file, dest in outputs:
            file.rename(dest)
    print(f'Passed alternating first repeats, late field independence, saw morph, exact bass and {FRAMES:,}-frame recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('stage', type=Path)
    arguments = cli.parse_args()
    qualify(arguments.app.resolve(), arguments.unpack.resolve(), arguments.stage.resolve())
