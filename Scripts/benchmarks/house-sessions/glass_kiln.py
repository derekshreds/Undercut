#!/usr/bin/env python3
"""Render Glass Kiln, qualify its stereo returns and saw motion, and verify portable recall."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, slot_state, write

TITLE = 'Glass Kiln'
CLOSED = 'Kiln macro held closed.undercut'
SAME_SIDE = 'Both echoes start left.undercut'
CENTER_SEND = 'Cooling keys send centered.undercut'
BPM = 126
RATE = 48000
LOOP = (128, 160)
FRAMES = round(LOOP[1] * 60 / BPM * RATE) - round(LOOP[0] * 60 / BPM * RATE)


def inspect(project, scene):
    require((scene['name'], scene['bpm'], scene['bars'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, BPM, 80, *LOOP), 'Unexpected Glass Kiln arrangement')
    indexed = {t['name']: (i + 1, t) for i, t in enumerate(scene['tracks'])}
    kick, floor, saw, low, casting, left, right, keys, room = (
        indexed[name][1] for name in ('Tamped kick', 'E floor', 'Molten saw', 'Low rail', 'Clay answers',
                                     'Left-first echo', 'Right-first echo', 'Cooling keys', 'Short reflection'))
    off_grid = sum(.009 < abs(start - round(start * 4) / 4) < .12 for start, _ in notes(floor))
    require(len(kick['clips']) >= 285 and off_grid >= 250 and kick['pan'] == floor['pan'] == 0 and
            floor['outputId'] == saw['outputId'] == low['id'] and
            all(t['inserts'][0]['sidechainTrackId'] == kick['id'] for t in (low, left, right, room)),
            'The centered floor, shuffle or dry key routes are missing')
    lanes = {l['parameterId']: l['points'] for l in saw['parameterLanes']}
    active_curve = [p['value'] for p in lanes['stackDetuneCurve'] if LOOP[0] <= p['beat'] < LOOP[1]]
    require(b'Open the kiln' in slot_state(saw['instrumentPlugin'], project) and
            max(p['value'] for p in lanes['macro1']) > .93 and min(active_curve) < .3 and max(active_curve) > .79,
            'The saw filter/unison rise lost its lanes')
    require([s['targetId'] for s in casting['sends']] == [left['id'], right['id']], 'The clay throw routes changed')
    for index, send in enumerate(casting['sends']):
        bars = sorted({int(p['beat'] / 4) for p in send['automation'] if LOOP[0] <= p['beat'] < LOOP[1] and p['value'] > .2})
        require(bars == list(range(32 + index, 40, 2)), 'A left/right send lost its alternating bars')
    require(len(list((project / 'Sources/Audio/Kiln kit').glob('*.wav'))) == 7,
            'The independent kick, percussion or transition audio is missing')
    balance = keys['sends'][0]['balanceAutomation']
    require(keys['sends'][0]['targetId'] == room['id'] and keys['pan'] == 0 and
            min(p['value'] for p in balance) < .2 and max(p['value'] for p in balance) > .8,
            'The reflection send lost its independent stereo balance')
    return indexed, {'kickHits': len(kick['clips']), 'offGridBassNotes': off_grid, 'chapters': guide(project, scene)}


def editable_alternates(project, scene, tracks):
    closed, side, centered = (deepcopy(scene) for _ in range(3))
    saw = closed['tracks'][tracks['Molten saw'][0] - 1]
    saw['parameterLanes'] = [lane for lane in saw['parameterLanes'] if lane['parameterId'] != 'macro1']
    change_parameter(side['tracks'][tracks['Right-first echo'][0] - 1]['inserts'][0], project, 'firstSide', 1., 0.)
    send = centered['tracks'][tracks['Cooling keys'][0] - 1]['sends'][0]
    send.pop('balanceAutomation')
    for file, version in ((CLOSED, closed), (SAME_SIDE, side), (CENTER_SEND, centered)):
        write(project / file, version)


def power_pair(audio, beat, span):
    start = round((beat - LOOP[0]) * 60 / BPM * RATE)
    end = start + round(span * 60 / BPM * RATE)
    return tuple(sum(x * x for x in audio[2 * start + ch:2 * end:2]) for ch in range(2))


def qualify_edits(app, main, tracks, work):
    a, b = work / 'Before.wav', work / 'After.wav'
    previews, evidence = [], {}
    for version, track, label, threshold in (
            (CLOSED, 'Molten saw', 'Bass to saw A-B', .025),
            (SAME_SIDE, 'Right-first echo', 'First repeat side A-B', .18),
            (CENTER_SEND, 'Short reflection', 'Send balance A-B', .012)):
        stem = tracks[track][0]
        render(app, main.parent / version, a, stem)
        render(app, main, b, stem)
        info_a, info_b = riff(a), riff(b)
        require(info_a['frames'] == info_b['frames'] == FRAMES, f'{label} shifted drop timing')
        first, second = wav_samples(a, info_a), wav_samples(b, info_b)
        power = sum(x * x for x in second)
        require(power > .001, f'{label} has no audible source')
        delta = sum((x - y) ** 2 for x, y in zip(first, second)) / power
        require(delta > threshold, f'{label} did not separate ({delta:.8f})')
        proof = {'relativeDifference': delta, 'frames': FRAMES, 'renderPCM': pcm_hash(b, info_b)}
        if version == SAME_SIDE:
            right_throw = 33 * 4 + 3.173
            onset = right_throw + 1. - .613
            before = power_pair(first, onset + .008, .108)
            after = power_pair(second, onset + .008, .108)
            reply = power_pair(second, right_throw + 1.008, .108)
            require(before[0] > 4 * before[1] and after[1] > 4 * after[0],
                    'The exact first echo did not switch speaker')
            require(reply[0] > 2 * reply[1], 'The second repeat did not answer from the other speaker')
            proof['firstLeftPower'] = before
            proof['firstRightPower'] = after
            proof['secondRightReturnPower'] = reply
        file = work / f'{TITLE} - {label}.mp3'
        boost = min(11., -2. - max(measured(wav)['truePeakDBTP'] for wav in (a, b)))
        pair(a, b, file, FRAMES / RATE, boost)
        previews.append(file)
        evidence[label] = proof
        a.unlink()
        b.unlink()

    render(app, main, b, tracks['Left-first echo'][0])
    left_throw = 32 * 4 + 3.173
    opening = power_pair(wav_samples(b, riff(b)), left_throw + 1. - .642 + .008, .108)
    require(opening[0] > 4 * opening[1], 'The first left-return hit did not start on the left')
    evidence['First repeat side A-B']['openingLeftReturnPower'] = opening
    b.unlink()
    dry_keys = tracks['Cooling keys'][0]
    render(app, main.parent / CENTER_SEND, a, dry_keys)
    render(app, main, b, dry_keys)
    require(pcm_hash(a, riff(a)) == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -65.,
            'Moving the reflection send changed the dry key track')
    evidence['Send balance A-B']['dryKeysPCMUnchanged'] = True
    a.unlink()
    b.unlink()
    return previews, evidence


def qualify(app, unpack, release):
    folders = {name: release / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in folders.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='glass-kiln-', dir=release) as temporary:
        work = Path(temporary)
        project = work / TITLE
        run([app, '--create-demo', project, '--glass-kiln'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks, score = inspect(project, scene)
        midi = check_midi(project, scene, app, work)
        editable_alternates(project, scene, tracks)
        previews, effects = qualify_edits(app, main, tracks, work)
        master, field = work / 'Master.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', field])
        info = riff(master)
        frames = round(320 * 60 / BPM * RATE) + round(2.4 * RATE)
        require((info['rate'], info['channels'], info['bits'], info['frames']) == (RATE, 2, 24, frames),
                'Glass Kiln lost its 24-bit master format or release tail')
        pcm, loudness, stereo = pcm_hash(master, info), measured(master), load(field)
        seconds_per_bar = 4 * 60 / BPM
        sections = {label: measured(master, start * seconds_per_bar, bars * seconds_per_bar)
                    for label, start, bars in (('First heat', 0, 8), ('Skin of the glass', 24, 6),
                                               ('Open the kiln', 32, 8), ('Leave it turning', 72, 8))}
        require(-18. < loudness['integratedLUFS'] < -9. and loudness['truePeakDBTP'] <= -.7 and
                stereo['bassUnder120Hz']['monoLossDb'] < .25 and
                sections['Open the kiln']['rmsDBFS'] > sections['Skin of the glass']['rmsDBFS'] + 4.,
                f'Unexpected master, section dynamics or low mono fold ({loudness})')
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
        require(all((restored / name).is_file() for name in (CLOSED, SAME_SIDE, CENTER_SEND)),
                'The editable alternates did not transfer')
        run([app, '--render-project', restored / main.name, '--output', master])
        require(pcm_hash(master, riff(master)) == pcm, 'Portable replay changed Glass Kiln')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(archive), 'masterPCM': pcm, 'frames': frames,
                       'master': loudness, 'masterStereo': stereo, 'sections': sections, 'identicalPortableRecall': True,
                       'sourceScore': score, 'effects': effects, 'midi': midi,
                       'listeningSHA256': {file.name: sha(file) for file in (song, *previews)}})
        outputs = [(file, folders['Listening examples'] / file.name) for file in (song, *previews)]
        outputs += [(archive, folders['Example Projects'] / archive.name), (report, folders['Qualification'] / report.name)]
        require(not any(destination.exists() for _, destination in outputs), 'Choose new Glass Kiln outputs')
        for source, destination in outputs:
            source.rename(destination)
    print(f'Passed the {frames:,}-frame Glass Kiln master, stereo sends, saw opening and portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('release', type=Path)
    args = cli.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.release.resolve())
