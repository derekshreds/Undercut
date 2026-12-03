#!/usr/bin/env python3
"""Verify North Window's recurring hook, held-note saw morph and stereo melody sends."""
import argparse
from copy import deepcopy
import math
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from slip_angle_width import renderable_revision
from swing_edit import render, wav_samples
from turnaround import pair
from verify import check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, write


TITLE = 'North Window'
BPM = 124
RATE = 48000
LOOP = (192, 224)
FRAMES = round(LOOP[1] * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)
PARAMETER = 'macro1'
MIRRORED = 'Opposite ledge reversed.undercut'
PARKED = 'Spatial effects parked.undercut'
HOOK = (66, 62, 59, 67, 66)
ANSWER = (64, 69, 62, 61)


def channel_map(scene):
    return {track['name']: (i + 1, track) for i, track in enumerate(scene['tracks'])}


def notes_in(track, start, end):
    return [(at, event['pitch'], event['length']) for at, event in notes(track) if start <= at < end]


def phrase_proof(project, scene, channels):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 100, BPM, *LOOP), 'North Window changed its tempo, sections or drop range')
    kick, bass, hook, drive, echo, plate = (channels[name][1] for name in
        ('Lacquer foot', 'Low bearings', 'Window hook', 'Hook and low end', 'Opposite ledge', 'Glass room'))
    off_grid = sum(.016 < abs(at - round(at * 4) / 4) for at, _ in notes(bass))
    require(kick['pan'] == bass['pan'] == 0 and len(kick['clips']) >= 326 and off_grid >= 240 and
            bass['outputId'] == hook['outputId'] == drive['id'] and
            all(strip['inserts'][0]['sidechainTrackId'] == kick['id'] for strip in (drive, echo, plate)),
            'The independent floor, groove or dry-key effects are missing')
    require(len(list((project / 'Sources/Audio/North Window kit').glob('*.wav'))) == 6,
            'The six original audio sources are missing')
    bars = [notes_in(hook, 4 * bar, 4 * (bar + 1)) for bar in range(48, 56)]
    require(all(tuple(note[1] for note in bars[i]) == phrase
                for i, phrase in ((0, HOOK), (1, ANSWER), (4, HOOK), (5, ANSWER))),
            'The two-bar theme no longer returns in the main drop')
    holds = [note for bar in bars for note in bar if note[2] > 6.8]
    require(len(holds) == 2 and [note[1] for note in holds] == [50, 52]
            and all(not bars[i] for i in (3, 7)),
            'The open saw must have two unbroken 6.82-beat foreground holds.')
    slowed = notes_in(hook, 128, 136)
    require(tuple(event[1] for event in slowed) == HOOK and all(
                abs((slow[0] - 128 - .082) / 1.74 - (full[0] - LOOP[0])) < .0001
                and abs(slow[2] / 1.74 - full[2]) < .0001 for slow, full in zip(slowed, bars[0])),
            'The breakdown did not develop the same hook at its slower note spacing')
    doubles = [(beat, pitch) for beat, pitch, _ in notes_in(hook, 256, 320) if pitch >= 78]
    require(len(doubles) == 8 and all(pitch in (78, 79) for _, pitch in doubles),
            'The last return lost its occasional octave doubles')
    curve = next(lane for lane in hook['parameterLanes'] if lane['parameterId'] == PARAMETER)
    require(curve['enabled'] and curve['instanceId'] == hook['instrumentPlugin']['instanceId'] and
            all(any(abs(point['beat'] - (at + 3.47)) < .0001 and point['value'] == 1
                    for point in curve['points']) for at, _, _ in holds),
            'Open the saw does not reach its extreme during each uninterrupted note.')
    return {'kickHits': len(kick['clips']), 'offGridBassNotes': off_grid, 'hookPitches': HOOK,
            'answerPitches': ANSWER, 'stretchedBy': 1.74, 'octaveDoubles': len(doubles),
            'holds': [{'beat': at, 'pitch': pitch, 'duration': span} for at, pitch, span in holds],
            'chapters': guide(project, scene)}


def saved_rounded(project, scene):
    versions = list((project / 'Versions/Session.undercut saves').glob('*.undercutversion'))
    require(len(versions) == 1 and 'Closed window hook' in versions[0].stem,
            'The rounded version of the hook is missing')
    recipe = deepcopy(scene)
    hook = channel_map(recipe)['Window hook'][1]
    hook['parameterLanes'] = [lane for lane in hook['parameterLanes'] if lane['parameterId'] != PARAMETER]
    require(recipe == load(versions[0]), 'The closed version differs by more than Open the saw automation')
    return versions[0]


def reverse_gate(scene, path):
    recipe = deepcopy(scene)
    channels = channel_map(recipe)
    hook, echo = (channels[name][1] for name in ('Window hook', 'Opposite ledge'))
    send = next(send for send in hook['sends'] if send['targetId'] == echo['id'])
    starts = []
    for i, bar in enumerate(range(48, 56)):
        beat = 4 * bar + (2.746 if i % 2 else 2.846)
        found = [point['value'] for point in send['balanceAutomation'] if beat - .008 <= point['beat'] < beat + .15]
        first = max(found, key=lambda value: abs(value - .5), default=.5)
        require(abs(first - .5) > .45, 'An authored melody window does not reach one echo side')
        starts.append((beat, 0 if first < .5 else 1))
    require(all(a[1] != b[1] for a, b in zip(starts, starts[1:])), 'The send no longer alternates eight melody replies')
    for point in send['balanceAutomation']:
        point['value'] = 1 - point['value']
        if point.get('incomingValue', -1.) >= 0:
            point['incomingValue'] = 1 - point['incomingValue']
    for lane in echo['parameterLanes']:
        if lane['parameterId'] in ('feedbackBalance', 'feedbackToneSpread'):
            for point in lane['points']:
                point['value'] = 1 - point['value']
    write(path, recipe)
    return starts


def park_space(scene, destination):
    recipe = deepcopy(scene)
    channels = channel_map(recipe)
    hook, echo, plate = (channels[name][1] for name in ('Window hook', 'Opposite ledge', 'Glass room'))
    returns = {echo['id']: echo, plate['id']: plate}
    for send in hook['sends']:
        if send['targetId'] == echo['id']:
            send['balanceAutomation'] = []
            send['balance'] = 0
        elif send['targetId'] == plate['id']:
            send['automation'] = []
    for strip in returns.values():
        strip['parameterLanes'] = []
    write(destination, recipe)


def frame(beat):
    return round(beat * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)


def harmonic_power(audio, at, end, hz):
    one = frame(at)
    last = frame(end)
    mid = [(l + r) * .5 for l, r in zip(audio[2*one:2*last:2], audio[2*one + 1:2*last:2])]
    window = [sample * (.5 - .5 * math.cos(math.tau * i / (len(mid) - 1))) for i, sample in enumerate(mid)]
    powers = []
    for harmonic in range(1, 9):
        phase = math.tau * hz * harmonic / RATE
        real = sum(sample * math.cos(phase * i) for i, sample in enumerate(window))
        imaginary = sum(sample * math.sin(phase * i) for i, sample in enumerate(window))
        powers.append(real * real + imaginary * imaginary)
    require(powers[0] > .01, 'The sustained note lost its center pitch')
    return powers[0], sum(powers[1:]) / powers[0]


def side_to_mid(audio, start, end):
    one, last = frame(start), min(FRAMES, frame(end))
    mid = side = 0.
    for l, r in zip(audio[2*one:2*last:2], audio[2*one + 1:2*last:2]):
        mid += (l + r) ** 2
        side += (l - r) ** 2
    require(mid > .0001, 'The measured stereo region is silent')
    return side / mid, (mid + side) * .5


def verify_morph(rounded, advanced, holds):
    ratios = []
    for note in holds:
        at, pitch = note['beat'], note['pitch']
        hz = 440 * 2 ** ((pitch - 69) / 12)
        base, opened = (harmonic_power(samples, at + 4.60, at + 5.15, hz)
                        for samples in (rounded, advanced))
        narrow, wide = (side_to_mid(samples, at + 4.48, at + 5.46) for samples in (rounded, advanced))
        intensity = 10 * math.log10(wide[1] / narrow[1])
        ratio = {'beat': at, 'pitchHz': hz, 'originalHarmonicsToFundamental': base[1],
                 'openHarmonicsToFundamental': opened[1], 'fundamentalPowerRatio': opened[0] / base[0],
                 'closedSideToMid': narrow[0], 'openSideToMid': wide[0], 'openVsClosedRMSDB': intensity}
        require(opened[1] > base[1] * 2.5 and ratio['fundamentalPowerRatio'] > .7 and
                intensity > 5 and wide[0] > narrow[0] * 1.15,
                f'The held note did not become a louder and wider saw at the same pitch: {ratio}')
        ratios.append(ratio)
    one, last = (frame(LOOP[0] + beat) for beat in (.60, .79))
    require(rounded[one * 2:last * 2] == advanced[one * 2:last * 2],
            'Saw Blend changed the first note where the automation is zero')
    return ratios


def stereo_power(audio, at, duration):
    start, end = frame(at), min(FRAMES, frame(at + duration))
    return [sum(sample * sample for sample in audio[start * 2 + side:end * 2 + side:2]) for side in range(2)]


def verify_echo(mirror, current, throws):
    periods = (1. / 3., .75)
    results = []
    for beat, side in throws:
        other = 1 - side
        left = stereo_power(current, beat + periods[side] + .017, .105)
        right = stereo_power(mirror, beat + periods[other] + .017, .105)
        require(left[side] > max(.001, 5 * left[other]) and right[other] > max(.001, 5 * right[side]),
                f'The held melody did not enter the matched opposite clock at beat {beat}: {left}, {right}')
        results.append({'beat': beat, 'startingSide': 'left' if side == 0 else 'right', 'current': left, 'mirrored': right})
    return results


def listening_pair(a, b, destination):
    values = [measured(path) for path in (a, b)]
    quiet = min(row['integratedLUFS'] for row in values)
    gain = [quiet - row['integratedLUFS'] for row in values]
    common = min(10., -2. - max(row['truePeakDBTP'] + g for row, g in zip(values, gain)))
    pair(a, b, destination, FRAMES / RATE, common + gain[0], common + gain[1])
    return gain


def isolated_mp3(source, destination):
    levels = measured(source)
    gain = min(10., -15. - levels['integratedLUFS'], -1.8 - levels['truePeakDBTP'])
    run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', source, '-af', f'volume={gain:.4f}dB',
         '-c:a', 'libmp3lame', '-b:a', '320k', '-metadata', f'title={destination.stem}', destination])
    require(measured(destination)['truePeakDBTP'] < 0., 'The isolated saw preview clips')


def comparisons(app, main, prior, mirrored, parked, channels, throws, holds, work):
    a, b = work / 'A.wav', work / 'B.wav'
    effects = {}
    media = []
    for input_file, name, index, verify in ((prior, 'Held-note saw blend', channels['Window hook'][0],
                                             lambda first, second: verify_morph(first, second, holds)),
                                            (mirrored, 'Alternating melody throws', channels['Opposite ledge'][0],
                                             lambda first, second: verify_echo(first, second, throws))):
        render(app, input_file, a, index)
        render(app, main, b, index)
        before, after = (wav_samples(file, riff(file)) for file in (a, b))
        require(len(before) == len(after) == 2 * FRAMES, f'{name} changed its alignment')
        energy = sum(sample * sample for sample in after)
        require(energy > .001, f'{name} is silent')
        difference = sum((left - right) ** 2 for left, right in zip(before, after)) / energy
        require(difference > .04, f'{name} is inaudible')
        effects[name] = {'relativeDifference': difference, 'measurements': verify(before, after)}
        if name == 'Held-note saw blend':
            destination = work / f'{TITLE} - {name} A-B.mp3'
            effects[name]['loudnessAdjustmentsDB'] = listening_pair(a, b, destination)
            media.append(destination)
            isolated = work / f'{TITLE} - Ripping saw drop.mp3'
            isolated_mp3(b, isolated)
            media.append(isolated)
            render(app, parked, work / 'Saw with space parked.wav', index)
            dry = work / 'Saw with space parked.wav'
            require(pcm_hash(dry, riff(dry)) == pcm_hash(b, riff(b)),
                    'The parked space altered the dry saw')
            dry.unlink()
        a.unlink()
        b.unlink()
    for session, wav in ((prior, a), (main, b)):
        render(app, session, wav, channels['Low bearings'][0])
    digest = pcm_hash(b, riff(b))
    require(digest == pcm_hash(a, riff(a)) and measured(b)['rmsDBFS'] > -62, 'The floor was changed or removed')
    a.unlink()
    b.unlink()
    for session, wav in ((parked, a), (main, b)):
        render(app, session, wav, channels['Glass room'][0])
    still, moving = (wav_samples(file, riff(file)) for file in (a, b))
    depth = []
    for note in holds:
        at = note['beat']
        early = (at + 1.6, at + 2.1)
        late = (at + 6.83, min(LOOP[1], at + 7.25))
        quiet, active = side_to_mid(still, *late), side_to_mid(moving, *late)
        near = side_to_mid(moving, *early)
        require(active[0] > quiet[0] * 1.25 and active[1] > near[1] * 1.8,
                f'The ending room does not move into the wider late field: {quiet}, {active}, {near}')
        depth.append({'beat': at, 'parkedSideToMid': quiet[0], 'lateSideToMid': active[0],
                      'lateVsNearRMSDB': 10 * math.log10(active[1] / near[1])})
    a.unlink()
    b.unlink()
    for session, wav in ((parked, a), (main, b)):
        render(app, session, wav)
    still, moving = (wav_samples(file, riff(file)) for file in (a, b))
    difference = sum((l-r) ** 2 for l, r in zip(still, moving)) / sum(sample * sample for sample in moving)
    require(difference > .0005, f'The space swap is too quiet in the full mix: {difference}')
    destination = work / f'{TITLE} - Spatial mix A-B.mp3'
    effects['Spatial mix'] = {'relativeDifference': difference, 'roomDepth': depth,
                              'loudnessAdjustmentsDB': listening_pair(a, b, destination),
                              'drySawPCMUnchanged': True}
    media.append(destination)
    a.unlink()
    b.unlink()
    return media, effects, digest


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in folders.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='north-window-', dir=stage) as temporary:
        work = Path(temporary)
        project = work / TITLE
        app_hash = sha(app)
        run([app, '--create-demo', project, '--north-window'])
        main = project / 'Session.undercut'
        scene = load(main)
        channels = channel_map(scene)
        score = phrase_proof(project, scene, channels)
        midi = check_midi(project, scene, app, work)
        earlier = saved_rounded(project, scene)
        mirrored = project / MIRRORED
        throws = reverse_gate(scene, mirrored)
        parked = project / PARKED
        park_space(scene, parked)
        master = work / 'Master.wav'
        with renderable_revision(project, earlier) as original:
            previews, effects, floor = comparisons(app, main, original, mirrored, parked, channels, throws,
                                                   score['holds'], work)
            render(app, original, master)
            earlier_pcm = pcm_hash(master, riff(master))
            master.unlink()

        stereo = work / 'Stereo.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', stereo])
        fmt = riff(master)
        frames = round(400 * 60 * RATE / BPM) + round(2.75 * RATE)
        require((fmt['format'], fmt['channels'], fmt['rate'], fmt['bits'], fmt['frames']) ==
                (1, 2, RATE, 24, frames), 'North Window changed its delivery format or master length')
        levels, stereo_data = measured(master), load(stereo)
        sections = {name: measured(master, beat * 60 / BPM, width * 60 / BPM)
                    for name, beat, width in (('First return', 64, 32), ('Long exposure', 140, 20),
                                              ('North window', 192, 32), ('Mix out', 360, 32))}
        require(-18 < levels['integratedLUFS'] < -9 and levels['truePeakDBTP'] <= -.70 and
                stereo_data['bassUnder120Hz']['monoLossDb'] < .36 and
                sections['North window']['rmsDBFS'] > sections['Long exposure']['rmsDBFS'] + 6,
                f'North Window lost its headroom, low-end focus or breakdown contrast: {levels}, {sections}')
        master_pcm = pcm_hash(master, fmt)
        listen = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame',
             '-b:a', '320k', '-metadata', f'title={TITLE}', listen])
        require(measured(listen)['truePeakDBTP'] < 0., 'The encoded master clips')
        master.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Restored'
        run([unpack, 'extract', package, restored])
        require(all(sha(restored / authored.name) == sha(authored) for authored in (mirrored, parked)),
                'The two editable spatial alternates did not transfer')
        restored_manifest = restored / main.name
        revision = saved_rounded(restored, load(restored_manifest))
        require(sha(revision) == sha(earlier), 'The rounded hook changed in transfer')
        with renderable_revision(restored, revision) as original:
            render(app, original, master)
            require(pcm_hash(master, riff(master)) == earlier_pcm, 'Portable restore changed the rounded hook mix')
            master.unlink()
        run([app, '--render-project', restored_manifest, '--output', master])
        require(pcm_hash(master, riff(master)) == master_pcm and sha(app) == app_hash,
                'Portable restore or a change of staged executable altered the full master')
        master.unlink()

        proof = work / f'{TITLE} qualification.json'
        media = [listen, *previews]
        write(proof, {'appSHA256': app_hash, 'packageSHA256': sha(package), 'frames': frames, 'dropFrames': FRAMES,
                      'master': levels, 'masterPCM': master_pcm, 'masterStereo': stereo_data, 'sections': sections,
                      'identicalPortableRecall': True, 'floorPCMUnchanged': True, 'floorPCM': floor,
                      'score': score, 'effects': effects, 'midi': midi,
                      'history': {'relativePath': earlier.relative_to(project).as_posix(), 'sha256': sha(earlier),
                                  'dropPCM': earlier_pcm, 'identicalPortableRecall': True},
                      'listeningSHA256': {file.name: sha(file) for file in media}})
        outputs = [(file, folders['Listening examples'] / file.name) for file in media]
        outputs.extend([(package, folders['Example Projects'] / package.name),
                        (proof, folders['Qualification'] / proof.name)])
        require(not any(path.exists() for _, path in outputs), 'Choose new North Window outputs')
        for file, path in outputs:
            file.rename(path)
    print(f'Passed {frames:,} North Window master frames, the recurring hook and its breakdown variation, held-note saw '
          'harmonics, eight stereo melody throws, the exact floor and both portable recalls.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
