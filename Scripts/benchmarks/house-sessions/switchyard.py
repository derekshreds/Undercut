#!/usr/bin/env python3
"""Qualify Switchyard's bass phrasing, alternating Echo clocks and Working recall."""
import argparse
from copy import deepcopy
import math
from pathlib import Path
from tempfile import TemporaryDirectory

from counterweight_low_ripple import band_db, make_pair, matching_playback
from originals import notes
from slip_angle_width import renderable_revision
from swing_edit import render, wav_samples
from verify import check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, write


TITLE = 'Switchyard'
BPM, RATE = 126, 48000
LOOP = (240, 272)
ECHO_TRACKS = ('Rail echo', 'Signal echo')
GLIDE = {'glideCurve', 'legatoRetrigger'}
HELD = ((248.472, 29), (264.472, 30))


def frame(beat):
    return round(beat * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)


FRAMES = frame(LOOP[1])


def channel_map(scene):
    return {track['name']: (index + 1, track) for index, track in enumerate(scene['tracks'])}


def score_proof(project, scene, tracks):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 96, BPM, *LOOP), 'Switchyard changed tempo, form or drop range')
    require([section['beat'] for section in scene['sections']] == [0, 32, 96, 160, 208, 240, 304, 352],
            'Switchyard lost its DJ entry, breakdown, rebuild, two returns or exit')
    kick, sub, hook = (tracks[name][1] for name in ('Deck kick', 'Track bed', 'Low saw'))
    require(kick['pan'] == sub['pan'] == 0 and sub['inserts'][0]['sidechainTrackId'] == kick['id'] and
            len(kick['clips']) > 315 and not any(237.1 < clip['beat'] < 240 for clip in kick['clips']),
            'The level floor or its pre-drop break changed')
    played = notes(hook)
    floor = notes(sub)
    require(len(played) > 390 and not any(160 <= beat < 208 for beat, _ in floor) and
            not any(372 <= beat for beat, _ in played), 'The bass no longer leaves its breakdown or mix out')
    for at, pitch in HELD:
        require(any(abs(beat - at) < .00002 and note['pitch'] == pitch and note['length'] > 3.
                    for beat, note in played), 'The low saw swell lost its original hold')
    note_pairs = [(a, b) for a, b in zip(played, played[1:]) if LOOP[0] <= a[0] < LOOP[1] and
                  a[0] + a[1]['length'] > b[0] and a[1]['pitch'] != b[1]['pitch']]
    require(len(note_pairs) >= 8 and
            {lane['parameterId'] for lane in hook['parameterLanes']} == GLIDE | {'cutoff', 'stackPM', 'macro1'},
            'Expected real overlapping notes and authored motion in each club-drop answer')
    assets = sorted((project / 'Sources/Audio/Switchyard kit').glob('*.wav'))
    require(len(assets) == 6, 'The original Switchyard one-shots are missing')
    return {'kickHits': len(kick['clips']), 'bassNotes': len(played), 'subNotes': len(floor),
            'overlappingDropPairs': len(note_pairs), 'heldNotes': [{'beat': beat, 'pitch': pitch} for beat, pitch in HELD],
            'returnSeconds': LOOP[0] * 60 / BPM, 'chapters': guide(project, scene),
            'kitSHA256': {asset.name: sha(asset) for asset in assets}}


def remove_echo_inputs(scene):
    copy = deepcopy(scene)
    tracks = channel_map(copy)
    target_ids = {tracks[name][1]['id'] for name in ECHO_TRACKS}
    for track in copy['tracks']:
        sends = [send for send in track.pop('sends', []) if send['targetId'] not in target_ids]
        if sends:
            track['sends'] = sends
    return copy


def saved_versions(project, scene):
    files = list((project / 'Versions/Session.undercut saves').glob('*.undercutversion'))
    require(len(files) == 2, 'The two named Working comparisons are required')
    straight = next(path for path in files if 'Straight bass motion' in path.name)
    parked = next(path for path in files if 'Throws parked' in path.name)
    copy = deepcopy(scene)
    hook = channel_map(copy)['Low saw'][1]
    hook['parameterLanes'] = [lane for lane in hook['parameterLanes'] if lane['parameterId'] not in GLIDE]
    parked_scene = load(parked)
    require(load(straight) == copy and parked_scene == dict(remove_echo_inputs(scene), version=parked_scene['version']),
            'A comparison edited more than its intended treatment')
    return straight, parked


def samples(path):
    values = wav_samples(path, riff(path))
    require(len(values) == 2 * FRAMES, 'A test render changed the drop duration')
    return values


def difference(first, second, start=240., end=272.):
    start, end = 2 * frame(start), 2 * frame(end)
    power = delta = 0.
    for before, after in zip(first[start:end], second[start:end]):
        power += after * after
        delta += (after - before) ** 2
    require(power > .0001, 'The selected bass or return region is silent')
    return delta / power


def harmonic_profile(audio, start, end, hz):
    first, last = frame(start), frame(end)
    mono = [(l + r) * .5 for l, r in zip(audio[2*first:2*last:2], audio[2*first+1:2*last:2])]
    count = len(mono)
    window = [v * (.5 - .5 * math.cos(math.tau * i / (count - 1))) for i, v in enumerate(mono)]
    power = []
    for harmonic in range(1, 11):
        angle = math.tau * hz * harmonic / RATE
        real = sum(value * math.cos(angle * index) for index, value in enumerate(window))
        imag = sum(value * math.sin(angle * index) for index, value in enumerate(window))
        power.append(real * real + imag * imag)
    require(power[0] > 1., 'The held saw lost its original center pitch')
    return power[0], sum(power[1:]) / power[0]


def bass_proof(app, project, main, straight, tracks, scene, work):
    path = work / 'Active saw.wav'
    other = work / 'Alternate saw.wav'
    hook_index = tracks['Low saw'][0]
    render(app, main, path, hook_index)
    active = samples(path)
    with renderable_revision(project, straight) as plain:
        render(app, plain, other, hook_index)
    neutral = samples(other)
    control = difference(neutral, active, 240.60, 240.80)
    motion = [difference(neutral, active, beat + .058, beat + .265) for beat in (243.043, 246.955, 251.280)]
    require(control < .004 and min(motion) > .025 and min(motion) > 8 * control,
            f'The actual legato answers did not change beyond the dry attack: {control}, {motion}')
    other.unlink()

    closed = deepcopy(scene)
    hook = channel_map(closed)['Low saw'][1]
    hook['parameterLanes'] = [lane for lane in hook['parameterLanes'] if lane['parameterId'] != 'macro1']
    manifest = project / 'Closed saw verification.undercut'
    write(manifest, closed)
    render(app, manifest, other, hook_index)
    manifest.unlink()
    closed_sound = samples(other)
    held = []
    for at, pitch in HELD:
        hz = 440 * 2 ** ((pitch - 69) / 12)
        baseline, opened = (harmonic_profile(audio, at + 2.17, at + 2.55, hz)
                           for audio in (closed_sound, active))
        held.append({'beat': at, 'second': at * 60 / BPM, 'pitchHz': hz,
                     'parkedOvertonesToRoot': baseline[1], 'openOvertonesToRoot': opened[1],
                     'openToParkedRootPower': opened[0] / baseline[0]})
    require(all(row['openOvertonesToRoot'] > 1.18 * row['parkedOvertonesToRoot'] and
                row['openToParkedRootPower'] > .6 for row in held),
            f'The sustained low saw did not open around the same notes: {held}')
    other.unlink()
    path.unlink()
    return {'heldNotes': held, 'overlapDifference': motion, 'isolatedAttackDifference': control}


def mirror_echoes(scene, destination):
    recipe = deepcopy(scene)
    tracks = channel_map(recipe)
    timings = {}
    for source, name, clock, offsets in (
            ('Low saw', 'Rail echo', (1/3, .75), (2.596, 2.675)),
            ('Switch rim', 'Signal echo', (.25, .5), (1.283, 3.185))):
        bus = tracks[name][1]
        send = next(item for item in tracks[source][1]['sends'] if item['targetId'] == bus['id'])
        points = send['balanceAutomation']
        windows = []
        for i, beat in enumerate(range(LOOP[0], LOOP[1], 4)):
            at = beat + offsets[i % 2]
            value = max((point['value'] for point in points if at - .006 <= point['beat'] < at + .11),
                        key=lambda value: abs(value - .5), default=.5)
            require(abs(value - .5) > .45, f'The {name} gate did not reach its authored side')
            windows.append((at, 0 if value < .5 else 1))
        require(all(a[1] != b[1] for a, b in zip(windows, windows[1:])), f'{name} stopped alternating')
        timings[name] = clock, windows
        for point in points:
            point['value'] = 1 - point['value']
            if point.get('incomingValue', -1) >= 0:
                point['incomingValue'] = 1 - point['incomingValue']
        for lane in bus['parameterLanes']:
            for point in lane['points']:
                point['value'] = 1 - point['value']
    write(destination, recipe)
    require(all(a[1] != b[1] for a, b in zip(timings[ECHO_TRACKS[0]][1], timings[ECHO_TRACKS[1]][1])),
            'The rim and bass replies should begin from opposite sides')
    return timings


def first_repeat(audio, beat, clock, side):
    start, end = frame(beat + clock[side] + .018), frame(beat + clock[side] + .108)
    return [sum(sample * sample for sample in audio[2*start+i:2*end+i:2]) for i in range(2)]


def spatial_proof(app, project, main, parked, tracks, scene, work):
    a, b = work / 'Before.wav', work / 'After.wav'
    mirror = project / 'Reversed throw sides.undercut'
    timings = mirror_echoes(scene, mirror)
    result = {}
    for name, (clock, windows) in timings.items():
        render(app, mirror, a, tracks[name][0])
        render(app, main, b, tracks[name][0])
        mirrored, current = samples(a), samples(b)
        replies = []
        for beat, side in windows:
            other = 1 - side
            original = first_repeat(current, beat, clock, side)
            swapped = first_repeat(mirrored, beat, clock, other)
            require(original[side] > max(.00008, 3 * original[other]) and
                    swapped[other] > max(.00008, 3 * swapped[side]),
                    f'The wet clocks did not swap in {name} at beat {beat}: {original}, {swapped}')
            replies.append({'beat': beat, 'side': 'left' if side == 0 else 'right',
                            'repeatSeconds': (beat + clock[side]) * 60 / BPM,
                            'currentChannelPower': original, 'swappedChannelPower': swapped})
        result[name] = {'delayBeats': clock, 'replies': replies}
        a.unlink()
        b.unlink()
    mirror.unlink()

    with renderable_revision(project, parked) as still:
        render(app, still, a, tracks['Track bed'][0])
        render(app, main, b, tracks['Track bed'][0])
        low_pcm = pcm_hash(a, riff(a))
        require(low_pcm == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -50, 'The echoes changed the mono floor')
        a.unlink()
        b.unlink()
        render(app, still, a)
    render(app, main, b)
    delta = difference(samples(a), samples(b))
    require(delta > .00065, f'The throws are buried in the whole groove: {delta}')
    preview = work / f'{TITLE} - Echo throws A-B.mp3'
    playback = make_pair(a, b, preview, -14., frames=FRAMES)
    prior_pcm = pcm_hash(a, riff(a))
    a.unlink()
    b.unlink()
    return preview, prior_pcm, {'returns': result, 'relativeDifference': delta, 'floorPCM': low_pcm,
                                'playback': playback}


def bass_cue(app, project, scene, work):
    copy = deepcopy(scene)
    audible = {'Deck kick', 'Track bed', 'Low saw', 'Drum bed', 'Saw body'}
    for track in copy['tracks']:
        track['mute'] = track['name'] not in audible
    file, wav = project / 'Bass cue for verification.undercut', work / 'Bass cue.wav'
    write(file, copy)
    render(app, file, wav)
    file.unlink()
    loudness, peak = matching_playback(wav, 0, FRAMES / RATE)
    gain = min(-16. - loudness, -1.8 - peak)
    target = work / f'{TITLE} - Kick and low saw.mp3'
    run(['ffmpeg', '-v', 'error', '-nostdin', '-n', '-i', wav, '-af', f'volume={gain:.4f}dB',
         '-c:a', 'libmp3lame', '-b:a', '256k', '-metadata', f'title={target.stem}', target])
    wav.unlink()
    levels = measured(target)
    require(levels['integratedLUFS'] > -21 and levels['truePeakDBTP'] < -.65, f'Invalid bass cue level: {levels}')
    return target, levels


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in folders.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='switchyard-', dir=stage) as temporary:
        work = Path(temporary)
        project = work / TITLE
        app_hash = sha(app)
        run([app, '--create-demo', project, '--switchyard'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks = channel_map(scene)
        score = score_proof(project, scene, tracks)
        midi = check_midi(project, scene, app, work)
        straight, parked = saved_versions(project, scene)
        bass = bass_proof(app, project, main, straight, tracks, scene, work)
        spatial, parked_pcm, effects = spatial_proof(app, project, main, parked, tracks, scene, work)
        cue, cue_levels = bass_cue(app, project, scene, work)
        master = work / 'Master.wav'
        stereo = work / 'Stereo.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', stereo])
        info, levels, stereo_data = riff(master), measured(master), load(stereo)
        frames = round(384 * 60 / BPM * RATE) + round(2.8 * RATE)
        require((info['format'], info['channels'], info['rate'], info['bits'], info['frames']) ==
                (1, 2, RATE, 24, frames), 'Switchyard changed its delivery format or length')
        bands = {'45To115Hz': band_db(master, 45, 115), '115To800Hz': band_db(master, 115, 800),
                 'above2kHz': band_db(master, 2000, None)}
        sections = {name: measured(master, beat * 60 / BPM, width * 60 / BPM)
                    for name, beat, width in (('First pocket', 40, 32), ('Signal down', 166, 30),
                                              ('Switchyard', 240, 32), ('Exit', 360, 20))}
        require(-18 < levels['integratedLUFS'] < -9 and levels['truePeakDBTP'] <= -.7 and
                stereo_data['bassUnder120Hz']['monoLossDb'] < .24 and
                sections['Switchyard']['rmsDBFS'] > sections['Signal down']['rmsDBFS'] + 8 and
                bands['115To800Hz'] > bands['above2kHz'] + 7.,
                f'The master lost its headroom, bass focus or drop contrast: {levels}, {sections}, {bands}')
        original_pcm = pcm_hash(master, info)
        listen = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-nostdin', '-n', '-i', master, '-c:a', 'libmp3lame',
             '-b:a', '256k', '-metadata', f'title={TITLE}', listen])
        require(measured(listen)['truePeakDBTP'] < 0., 'The encoded full song clips')
        master.unlink()

        with renderable_revision(project, straight) as neutral:
            render(app, neutral, master)
        straight_pcm = pcm_hash(master, riff(master))
        master.unlink()
        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Working extract'
        run([unpack, 'extract', package, restored])
        restored_main = restored / 'Session.undercut'
        copied_versions = saved_versions(restored, load(restored_main))
        history = {}
        for label, archived, copied, digest in zip(('straightBass', 'parkedThrows'), (straight, parked),
                                                  copied_versions, (straight_pcm, parked_pcm)):
            require(sha(archived) == sha(copied), f'Working transfer changed the {label} manifest')
            with renderable_revision(restored, copied) as version:
                render(app, version, master)
                require(pcm_hash(master, riff(master)) == digest, f'Working transfer changed the {label} audio')
            master.unlink()
            history[label] = {'relativePath': archived.relative_to(project).as_posix(),
                              'sha256': sha(archived), 'dropPCM': digest}
        run([app, '--render-project', restored_main, '--output', master])
        require(pcm_hash(master, riff(master)) == original_pcm and sha(app) == app_hash,
                'Portable restore or a changed executable altered the full master')
        master.unlink()

        media = (listen, spatial, cue)
        proof = work / f'{TITLE} qualification.json'
        write(proof, {'appSHA256': app_hash, 'packageSHA256': sha(package), 'frames': frames, 'dropFrames': FRAMES,
                      'master': levels, 'masterBandsDBFS': bands, 'masterPCM': original_pcm,
                      'masterStereo': stereo_data, 'sections': sections, 'identicalPortableRecall': True,
                      'score': score, 'midi': midi, 'effects': {'bass': bass, 'echoes': effects, 'cue': cue_levels},
                      'history': history, 'listeningSHA256': {file.name: sha(file) for file in media}})
        outputs = [(package, folders['Example Projects'] / package.name), (proof, folders['Qualification'] / proof.name)]
        outputs.extend((file, folders['Listening examples'] / file.name) for file in media)
        require(not any(destination.exists() for _, destination in outputs), 'Choose new Switchyard outputs')
        for source, destination in outputs:
            source.rename(destination)
    print(f'Passed {frames:,} Switchyard master frames, both low swells, real legato answers, '
          'both alternating Echo clocks, the matched drop, and three identical portable recalls.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
