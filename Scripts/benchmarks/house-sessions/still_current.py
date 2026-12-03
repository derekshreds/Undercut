#!/usr/bin/env python3
"""Qualify the editable Still Current session and print its listening examples."""
import argparse
from array import array
from copy import deepcopy
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from originals import notes
from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, write


TITLE = 'Still Current'
RATE = 48000
BPM = 132
LOOP = (96, 128)
TAIL = 2.35
FRAMES = round(LOOP[1] * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)
MOVEMENT = 'Ripple and slope held closed.undercut'
REPLIES = 'Hinge starts on the opposite side.undercut'
DUCK = 'Full-band kick duck.undercut'


def inspect(project, session):
    require((session['name'], session['bpm'], session['bars'], session['loopStart'], session['loopEnd']) ==
            (TITLE, BPM, 64, *LOOP), 'The Still Current arrangement lost its main body or drop markers')
    strips = {track['name']: (index + 1, track) for index, track in enumerate(session['tracks'])}
    kick, bass, saw, bus, hinge, echo, room = [
        strips[name][1] for name in ('Ground kick', 'A floor', 'Induction saw', 'Current bus',
                                     'Hinge taps', 'Offset replies', 'Intake chamber')]
    off_grid = sum(.014 < abs(at - round(at * 4) / 4) < .13 for at, _ in notes(bass))
    require(len(kick['clips']) >= 230 and off_grid >= 170 and kick['pan'] == bass['pan'] == 0 and
            bass['outputId'] == saw['outputId'] == bus['id'] and
            all(strip['inserts'][0]['sidechainTrackId'] == kick['id'] for strip in (bus, echo, room)),
            'The centered kick and bass, off-grid notes or dry key routing are missing')
    require(len(list((project / 'Sources/Audio/Current kit').glob('*.wav'))) == 6,
            'The independent kick and percussion files are missing')
    motion = {lane['parameterId']: lane['points'] for lane in saw['parameterLanes']}
    require(max(point['value'] for point in motion['rippleSaw']) > .9 and
            max(point['value'] for point in motion['layerBFilterPoleMorph']) > .9 and
            room['parameterLanes'][0]['parameterId'] == 'lateWidth',
            'One of the synth or return motion lanes is missing')
    send = next(send for send in hinge['sends'] if send['targetId'] == echo['id'])
    left_first = []
    for bar in range(24, 32):
        launch = 4 * bar + 3.083
        level = [point['value'] for point in send['automation'] if launch - .04 <= point['beat'] < launch + .22]
        balance = [point['value'] for point in send['balanceAutomation'] if launch - .04 <= point['beat'] < launch + .22]
        require(max(level, default=0.) > .6 and any(abs(side - .5) > .43 for side in balance),
                'A hinge throw lost its wet level or written balance')
        left_first.append(max(balance, key=lambda side: abs(side - .5)) < .5)
    require(all(a != b for a, b in zip(left_first, left_first[1:])), 'The hinge throws stopped alternating')
    return strips, left_first, {'kickHits': len(kick['clips']), 'offGridBassNotes': off_grid,
                                'chapters': guide(project, session)}


def author_alternates(project, scene, strips):
    closed, mirrored, full_band = (deepcopy(scene) for _ in range(3))
    index = {key: value[0] - 1 for key, value in strips.items()}
    saw = closed['tracks'][index['Induction saw']]
    saw['parameterLanes'] = [lane for lane in saw['parameterLanes']
                             if lane['parameterId'] not in ('rippleSaw', 'layerBFilterPoleMorph')]
    send = next(s for s in mirrored['tracks'][index['Hinge taps']]['sends'] if s['targetId'] == strips['Offset replies'][1]['id'])
    for point in send['balanceAutomation']:
        point['value'] = 1. - point['value']
        if point.get('incomingValue', -1.) >= 0.:
            point['incomingValue'] = 1. - point['incomingValue']
    change_parameter(full_band['tracks'][index['Current bus']]['inserts'][0], project, 'duckBelowHz', 163., 0.)
    for name, version in ((MOVEMENT, closed), (REPLIES, mirrored), (DUCK, full_band)):
        write(project / name, version)


def channel_power(samples, start, duration):
    begin = round((start - LOOP[0]) * RATE * 60 / BPM)
    end = begin + round(duration * RATE * 60 / BPM)
    return [sum(x * x for x in samples[2 * begin + ch:2 * end:2]) for ch in range(2)]


def verify_replies(before, after, left_first):
    lag = [ms * .001 * BPM / 60 for ms in (124, 178)]
    strikes = []
    for bar, left in zip(range(24, 32), left_first):
        beat = bar * 4 + 3.083
        loud, answer = (0, 1) if left else (1, 0)
        original = channel_power(after, beat + lag[loud] + .015, .085)
        flipped = channel_power(before, beat + lag[answer] + .015, .085)
        reply = channel_power(after, beat + sum(lag) + .015, .085)
        require(original[loud] > 9 * original[answer] and original[loud] > .0001 and
                flipped[answer] > 9 * flipped[loud] and flipped[answer] > .0001 and
                reply[answer] > 3 * reply[loud] and reply[answer] > .0001,
                f'The two clocks did not trade speakers in bar {bar + 1}')
        strikes.append({'firstSide': 'left' if left else 'right', 'firstPower': original,
                        'mirroredFirstPower': flipped, 'replyPower': reply})
    return strikes


def band_power(file, frequency, side):
    filters = ','.join(f'{side}pass=f={frequency}:p=2' for _ in range(2))
    result = run(['ffmpeg', '-v', 'error', '-nostdin', '-i', file, '-af', filters, '-f', 'f32le', '-'])
    samples = array('f')
    samples.frombytes(result.stdout)
    if sys.byteorder == 'big':
        samples.byteswap()
    return sum(sample * sample for sample in samples)


def auditions(app, main, strips, left_first, work):
    a, b = work / 'Before.wav', work / 'After.wav'
    previews, proofs = [], {}
    plans = ((MOVEMENT, 'Induction saw', 'Saw opening', .035),
             (REPLIES, 'Offset replies', 'Alternating throws', .2),
             (DUCK, 'Current bus', 'Low-only kick duck', .0005))
    for alternate, strip, label, minimum in plans:
        stem = strips[strip][0]
        render(app, main.parent / alternate, a, stem)
        render(app, main, b, stem)
        before, after = (wav_samples(file, riff(file)) for file in (a, b))
        require(len(before) == len(after) == 2 * FRAMES, f'{label} shifted the drop')
        power = sum(y * y for y in after)
        require(power > .001, f'{label} removed its audible source')
        relative = sum((x - y) ** 2 for x, y in zip(before, after)) / power
        require(relative > minimum, f'{label} did not read clearly on its own track ({relative:.6f})')
        proof = {'relativeDifference': relative, 'frames': FRAMES, 'afterPCM': pcm_hash(b, riff(b))}
        if alternate == REPLIES:
            proof['firstSpeakers'] = verify_replies(before, after, left_first)
        if alternate == DUCK:
            top = band_power(b, 650, 'high') / band_power(a, 650, 'high')
            bottom = band_power(b, 95, 'low') / band_power(a, 95, 'low')
            require(top > 1.015 and .90 < bottom < 1.14 and top > bottom,
                    f'Low-only duck did not retain the bright saw above the keyed floor ({top:.5f}, {bottom:.5f})')
            proof.update({'highEnergyRatio': top, 'lowEnergyRatio': bottom})
        output = work / f'{TITLE} - {label} A-B.mp3'
        boost = min(9., -2. - max(measured(file)['truePeakDBTP'] for file in (a, b)))
        pair(a, b, output, FRAMES / RATE, boost)
        previews.append(output)
        proofs[label] = proof
        a.unlink()
        b.unlink()
    render(app, main.parent / MOVEMENT, a, strips['A floor'][0])
    render(app, main, b, strips['A floor'][0])
    require(pcm_hash(a, riff(a)) == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -56.,
            'The independent floor did not null through the synth edit')
    a.unlink()
    b.unlink()
    return previews, proofs


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in folders.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='still-current-', dir=stage) as scratch:
        work = Path(scratch)
        project = work / TITLE
        run([app, '--create-demo', project, '--still-current'])
        main = project / 'Session.undercut'
        scene = load(main)
        strips, left_first, notes = inspect(project, scene)
        midi = check_midi(project, scene, app, work)
        author_alternates(project, scene, strips)
        outputs, effects = auditions(app, main, strips, left_first, work)

        wave, stereo = work / 'Current.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', wave, '--stereo-report', stereo])
        fmt, overview = riff(wave), load(stereo)
        frames = round(256 * 60 * RATE / BPM) + round(TAIL * RATE)
        require((fmt['format'], fmt['frames'], fmt['channels'], fmt['rate'], fmt['bits']) ==
                (1, frames, 2, RATE, 24), 'Still Current changed its exact master length or format')
        pcm, levels = pcm_hash(wave, fmt), measured(wave)
        gap = measured(wave, 80 * 60 / BPM, 12 * 60 / BPM)
        drop = measured(wave, LOOP[0] * 60 / BPM, FRAMES / RATE)
        require(-17. < levels['integratedLUFS'] < -9. and levels['truePeakDBTP'] <= -.7 and
                overview['bassUnder120Hz']['monoLossDb'] < .25 and drop['rmsDBFS'] > gap['rmsDBFS'] + 6.,
                f'Still Current changed its master headroom, bass fold or form ({levels}, {gap}, {drop})')
        full = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', wave, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', f'title={TITLE}', full])
        require(measured(full)['truePeakDBTP'] < 0., 'The Still Current listening master overshot zero')
        outputs.append(full)
        wave.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Recalled'
        run([unpack, 'extract', package, restored])
        require(all((restored / filename).is_file() for filename in (MOVEMENT, REPLIES, DUCK)),
                'The editable alternatives were lost in transit')
        run([app, '--render-project', restored / main.name, '--output', wave])
        require(pcm_hash(wave, riff(wave)) == pcm, 'Portable rendering changed the full Still Current master')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'masterPCM': pcm, 'frames': frames,
                       'master': levels, 'masterStereo': overview, 'sections': {'Break': gap, 'Drop': drop},
                       'identicalPortableRecall': True, 'floorPCMUnchanged': True, 'score': notes, 'midi': midi,
                       'effects': effects, 'listeningSHA256': {file.name: sha(file) for file in outputs}})
        publish = [(file, folders['Listening examples'] / file.name) for file in outputs]
        publish += [(package, folders['Example Projects'] / package.name), (report, folders['Qualification'] / report.name)]
        require(not any(dest.exists() for _, dest in publish), 'Choose new Still Current outputs')
        for file, dest in publish:
            file.rename(dest)
    print(f'Passed the {frames:,}-frame Still Current master, alternating clocks, saw, low-only duck, and portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('stage', type=Path)
    arguments = cli.parse_args()
    qualify(arguments.app.resolve(), arguments.unpack.resolve(), arguments.stage.resolve())
