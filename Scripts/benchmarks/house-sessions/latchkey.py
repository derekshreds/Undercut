#!/usr/bin/env python3
"""Qualify Latchkey's bass question, changing ending, and single Echo return."""
import argparse
from copy import deepcopy
import math
from pathlib import Path
from tempfile import TemporaryDirectory

from counterweight_low_ripple import band_db, make_pair
from originals import notes
from slip_angle_width import renderable_revision
from swing_edit import render, wav_samples
from verify import check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, write


TITLE = 'Latchkey'
BPM, RATE = 128, 48000
LOOP = (256, 272)
QUESTION = (31, 34, 38, 31)
RELATIVE = (27, 31, 34, 31)
STANDARD = (38, 33, 36, 38, 38)
ENDING = (38, 33, 36, 38, 30, 31)
FINAL = (38, 36, 33, 38, 30, 31)
VOICINGS = ((55, 58, 62), (55, 58, 62), (55, 58, 63), (54, 57, 60))
SECOND_RIM = (2.786, 2.786, 2.786, 3.174)
DRY_HOOK = {'Heel kick', 'G floor', 'Low question', 'Muted chords', 'Close drums', 'Bass body'}


def frame(beat):
    return round((beat - LOOP[0]) * 60 * RATE / BPM)


FRAMES = frame(LOOP[1])
HOOK_END = LOOP[1] + 4
HOOK_FRAMES = frame(HOOK_END)


def tracks(scene):
    return {track['name']: (i + 1, track) for i, track in enumerate(scene['tracks'])}


def phrase(track, start):
    return tuple(note['pitch'] for at, note in notes(track) if start <= at < start + 4)


def note_shape(track, start):
    return [(round(at-start, 6), n['pitch'], n['length'], n['velocity'])
            for at, n in notes(track) if start <= at < start + 4]


def drop_clip(scene):
    return next(clip for clip in tracks(scene)['Low question'][1]['clips'] if clip['beat'] == LOOP[0])


def proof_score(project, scene, channels):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 104, BPM, *LOOP), 'Latchkey changed its tempo, whole-song form or comparison')
    markers = [section['beat'] for section in scene['sections']]
    require(markers == [0, 32, 80, 144, 176, 208, 256, 320, 368],
            'The song no longer develops through its early return and later drop')
    kick, sub, lead, rim, clap, harmony = (channels[name][1] for name in
        ('Heel kick', 'G floor', 'Low question', 'Latch rim', 'Dry palms', 'Muted chords'))
    require(kick['pan'] == sub['pan'] == 0 and sub['inserts'][0]['sidechainTrackId'] == kick['id'] and
            not any(144 <= clip['beat'] < 176 for clip in kick['clips']) and
            not any(144 <= beat < 176 for beat, _ in notes(sub)) and len(kick['clips']) > 365,
            'The independent kick/sub or their breakdown space changed')
    require(phrase(lead, 24) == QUESTION[:3] and
            all(phrase(lead, beat) == QUESTION for beat in (32, 80, 176, 256, 260, 320)) and
            note_shape(lead, 256) == note_shape(lead, 260) and
            phrase(lead, 264) == RELATIVE and phrase(lead, 268) == ENDING and phrase(lead, 332) == FINAL,
            'The exact repeated question, E-flat answer or resolved last bar is missing')
    require([phrase(harmony, beat) for beat in range(*LOOP, 4)] == list(VOICINGS) and
            [phrase(sub, beat)[0] for beat in range(*LOOP, 4)] == [31, 31, 27, 38],
            'The quiet voice and bass roots must outline G minor, G minor, E-flat and D7')
    require(any(abs(clip['beat'] - 178.789) < .00002 for clip in clap['clips']) and
            len([note for at, note in notes(lead) if 144 <= at < 176]) == 6,
            'The stripped passage or delayed return accent is missing')
    open_hits = []
    for bar in (LOOP[0], LOOP[0] + 4):
        hits = [clip['beat'] for clip in rim['clips'] if bar + 2.2 < clip['beat'] < bar + 2.9]
        for at in hits:
            require(not any(when < at + .091 and when + note['length'] > at - .050
                            for when, note in notes(lead)),
                    'A bass note filled the intended latch-rim pocket')
        open_hits.extend(hits)
    require(len(open_hits) == 4, 'The groove lost its paired dry rim answer')

    assets = sorted((project / 'Sources/Audio/Latchkey kit').glob('*.wav'))
    require(len(assets) == 5, 'The original modal rim and drum prints are missing')
    return {'chapters': guide(project, scene), 'question': QUESTION, 'firstAnswer': RELATIVE, 'ending': ENDING,
            'progression': ['G minor', 'G minor', 'E-flat major', 'D7'], 'chordVoicings': VOICINGS,
            'finalAnswer': FINAL, 'openRimBeats': open_hits, 'kickHits': len(kick['clips']),
            'gRootHz': 440 * 2 ** ((31 - 69) / 12), 'dropSeconds': LOOP[0] * 60 / BPM,
            'kitSHA256': {f.name: sha(f) for f in assets}}


def saved_versions(project, scene):
    available = list((project / 'Versions/Session.undercut saves').glob('*.undercutversion'))
    require(len(available) == 2, 'Both Working comparisons are required')
    repeated = next(version for version in available if 'Repeated ending' in version.name)
    dry = next(version for version in available if 'Dry rim' in version.name)

    a, b = load(repeated), load(dry)
    before, current = drop_clip(a), drop_clip(scene)
    expected = deepcopy(scene)
    expected_clip = drop_clip(expected)
    expected_clip['notes'] = before['notes']
    require(a == expected and
            [note for note in current['notes'] if not 12 <= note['beat'] < 16] ==
            [note for note in before['notes'] if not 12 <= note['beat'] < 16] and
            phrase(tracks(a)['Low question'][1], 268) == STANDARD,
            'The composition comparison must change only the fourth bar’s musical answer')
    dry_recipe = deepcopy(scene)
    tracks(dry_recipe)['Latch rim'][1].pop('sends')
    require(b == dict(dry_recipe, version=b['version']), 'The dry comparison changed more than the single Echo send')
    return repeated, dry


def audio(path, frames=FRAMES):
    data = wav_samples(path, riff(path))
    require(len(data) == frames * 2, 'A render moved or resized the comparison')
    return data


def difference(before, after, start=256., end=272.):
    one, last = 2 * frame(start), 2 * frame(end)
    power = delta = 0.
    for a, b in zip(before[one:last], after[one:last]):
        power += b * b
        delta += (b - a) ** 2
    require(power > .0001, 'A comparison region is silent')
    return delta / power


def mirror_recipe(scene, path):
    recipe = deepcopy(scene)
    t = tracks(recipe)
    echo = t['Back wall echo'][1]
    send = next(send for send in t['Latch rim'][1]['sends'] if send['targetId'] == echo['id'])
    moves = []
    for i, bar in enumerate(range(*LOOP, 4)):
        at = bar + SECOND_RIM[i] + .008
        first = max((point['value'] for point in send['balanceAutomation']
                     if at - .006 <= point['beat'] < at + .11),
                    key=lambda v: abs(v - .5), default=.5)
        require(abs(first - .5) > .45, 'The scheduled rim does not reach one clock')
        moves.append((at, 0 if first < .5 else 1))
    require(all(a[1] != b[1] for a, b in zip(moves, moves[1:])), 'The rim reply does not alternate')
    for point in send['balanceAutomation']:
        point['value'] = 1 - point['value']
        if point.get('incomingValue', -1) >= 0:
            point['incomingValue'] = 1 - point['incomingValue']
    for lane in echo['parameterLanes']:
        for point in lane['points']:
            point['value'] = 1 - point['value']
    write(path, recipe)
    return moves


def power(audio_, at, delay):
    start, end = frame(at + delay + .018), frame(at + delay + .109)
    return [sum(x * x for x in audio_[2*start+i:2*end+i:2]) for i in range(2)]


def space_proof(app, project, main, scene, channels, work):
    manifest, before, after = project / 'Clock check.undercut', work / 'Mirrored.wav', work / 'Active echo.wav'
    windows = mirror_recipe(scene, manifest)
    index = channels['Back wall echo'][0]
    render(app, manifest, before, index)
    render(app, main, after, index)
    mirror, current = audio(before), audio(after)
    replies = []
    clocks = (.25, .75)
    for at, side in windows:
        other = 1 - side
        original = power(current, at, clocks[side])
        mirrored = power(mirror, at, clocks[other])
        require(original[side] > max(.00012, 3 * original[other]) and
                mirrored[other] > max(.00012, 3 * mirrored[side]),
                f'The rim did not enter its intended dark clock at {at}: {original}, {mirrored}')
        replies.append({'beat': at, 'side': 'left' if side == 0 else 'right',
                        'repeatSeconds': (at + clocks[side]) * 60 / BPM,
                        'currentPower': original, 'mirroredPower': mirrored})
    manifest.unlink()
    before.unlink()
    after.unlink()
    return {'leftAndRightDelayBeats': clocks, 'answers': replies}


def floor_pitch(samples):
    first, last = 2 * frame(256.50), 2 * frame(256.67)
    values = [(l + r) * .5 for l, r in zip(samples[first:last:2], samples[first+1:last:2])]
    frequency = 440 * 2 ** ((31 - 69) / 12)
    rate = math.tau * frequency / RATE
    projection = lambda n: sum(v * n(i * rate) for i, v in enumerate(values))
    return projection(math.sin) ** 2 + projection(math.cos) ** 2


def render_dry_hook(app, project, scene, name, target):
    model = deepcopy(scene)
    model['loopEnd'] = HOOK_END
    for track in model['tracks']:
        track['mute'] = track['name'] not in DRY_HOOK
    manifest = project / f'{name} dry hook.undercut'
    write(manifest, model)
    try:
        render(app, manifest, target)
    finally:
        manifest.unlink()


def hook_preview(app, project, main, previous, target, work):
    a, b = work / 'Repeated hook.wav', work / 'Resolved hook.wav'
    render_dry_hook(app, project, load(previous), 'Repeated', a)
    render_dry_hook(app, project, load(main), 'Resolved', b)
    dry_a, dry_b = audio(a, HOOK_FRAMES), audio(b, HOOK_FRAMES)
    closing_bar = difference(dry_a, dry_b, 271.18, 271.97)
    require(dry_a[:2*frame(268)] == dry_b[:2*frame(268)] and closing_bar > .05,
            f'The audible F-sharp/G pickup needs its intended closing accent: {closing_bar}')
    playback = make_pair(a, b, target, -15., frames=HOOK_FRAMES)
    a.unlink()
    b.unlink()
    playback['closingPickupDifference'] = closing_bar
    playback['audibleTracks'] = ['Heel kick', 'G floor', 'Low question', 'Muted chords']
    playback['arrangementRange'] = [LOOP[0], HOOK_END]
    return playback


def comparison(app, main, previous, project, channels, work, focus, active):
    previous_wav, wav = work / 'Previous.wav', work / 'Current.wav'
    observations = {}
    with renderable_revision(project, previous) as comparison_manifest:
        for name in ('Heel kick', 'G floor'):
            render(app, comparison_manifest, previous_wav, channels[name][0])
            render(app, main, wav, channels[name][0])
            digest = pcm_hash(wav, riff(wav))
            require(digest == pcm_hash(previous_wav, riff(previous_wav)), f'The comparison changed {name}')
            observations[name] = digest
            if name == 'G floor':
                require(floor_pitch(audio(wav)) > 1., 'The separate floor lost its audible G')
            previous_wav.unlink()
            wav.unlink()
        render(app, comparison_manifest, previous_wav)
    then = audio(previous_wav)
    delta = difference(then, active)
    target = work / f'{TITLE} - {focus} A-B.mp3'
    if focus == 'Phrase':
        require(then[:2*frame(268)] == active[:2*frame(268)] and delta > .003,
                f'The changed answer did not stand on its own: {delta}')
        playback = hook_preview(app, project, main, previous, target, work)
    else:
        require(delta > .00025, f'The wall echo is too quiet in the actual groove: {delta}')
        playback = make_pair(previous_wav, work / 'Active groove.wav', target, -14, frames=FRAMES)
    digest = pcm_hash(previous_wav, riff(previous_wav))
    previous_wav.unlink()
    return target, digest, {'relativeDifference': delta, 'unchangedAnchors': observations, 'playback': playback}


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in folders.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='latchkey-', dir=stage) as temp:
        work = Path(temp)
        project = work / TITLE
        app_hash = sha(app)
        run([app, '--create-demo', project, '--latchkey'])
        main = project / 'Session.undercut'
        scene = load(main)
        channels = tracks(scene)
        score = proof_score(project, scene, channels)
        midi = check_midi(project, scene, app, work)
        versions = saved_versions(project, scene)
        echoes = space_proof(app, project, main, scene, channels, work)
        active_groove = work / 'Active groove.wav'
        render(app, main, active_groove)
        active = audio(active_groove)
        comparisons = [comparison(app, main, version, project, channels, work, name, active)
                       for version, name in zip(versions, ('Phrase', 'Space'))]
        active_groove.unlink()

        master, stereo = work / 'Master.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', stereo])
        info, levels, stereo_data = riff(master), measured(master), load(stereo)
        frames = 9_480_000
        require((info['format'], info['channels'], info['rate'], info['bits'], info['frames']) ==
                (1, 2, RATE, 24, frames), 'Latchkey changed its delivery format or length')
        sections = {name: measured(master, beat * 60 / BPM, size * 60 / BPM)
                    for name, beat, size in (('First groove', 40, 24), ('Door held', 146, 27),
                                              ('Step through', 176, 24), ('Latchkey', 256, 32), ('Exit', 382, 26))}
        bands = {'45To115Hz': band_db(master, 45, 115), '115To800Hz': band_db(master, 115, 800),
                 'above2kHz': band_db(master, 2000, None)}
        require(-18 < levels['integratedLUFS'] < -9 and levels['truePeakDBTP'] <= -.65 and
                stereo_data['bassUnder120Hz']['monoLossDb'] < .2 and
                sections['Latchkey']['rmsDBFS'] > sections['Door held']['rmsDBFS'] + 8 and
                bands['115To800Hz'] > bands['above2kHz'] + 8,
                f'Latchkey lost headroom, bass weight or its drums-off contrast: {levels}, {sections}, {bands}')
        master_pcm = pcm_hash(master, info)
        listen = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame', '-b:a', '256k',
             '-metadata', f'title={TITLE}', listen])
        require(measured(listen)['truePeakDBTP'] < 0, 'The encoded full song clips')
        master.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Working extract'
        run([unpack, 'extract', package, restored])
        recalled = restored / main.name
        copied_versions = saved_versions(restored, load(recalled))
        history = {}
        for label, (preview, digest, _), original, copied in zip(('repeatedEnding', 'dryRim'), comparisons,
                                                               versions, copied_versions):
            require(sha(original) == sha(copied), f'The portable {label} state changed')
            with renderable_revision(restored, copied) as prior:
                render(app, prior, master)
                require(pcm_hash(master, riff(master)) == digest, f'The portable {label} comparison changed')
                master.unlink()
            history[label] = {'relativePath': original.relative_to(project).as_posix(),
                              'sha256': sha(original), 'dropPCM': digest}
        run([app, '--render-project', recalled, '--output', master])
        require(pcm_hash(master, riff(master)) == master_pcm and sha(app) == app_hash,
                'Portable recall or a changed executable altered the full master')
        master.unlink()

        media = [listen, *(row[0] for row in comparisons)]
        receipt = work / f'{TITLE} qualification.json'
        write(receipt, {'appSHA256': app_hash, 'packageSHA256': sha(package), 'frames': frames, 'dropFrames': FRAMES,
                        'master': levels, 'masterPCM': master_pcm, 'masterStereo': stereo_data,
                        'masterBandsDBFS': bands, 'sections': sections, 'identicalPortableRecall': True,
                        'score': score, 'midi': midi, 'history': history,
                        'effects': {'phrase': comparisons[0][2], 'space': dict(comparisons[1][2], timing=echoes)},
                        'listeningSHA256': {file.name: sha(file) for file in media}})
        outputs = [(package, folders['Example Projects'] / package.name),
                   (receipt, folders['Qualification'] / receipt.name)]
        outputs.extend((file, folders['Listening examples'] / file.name) for file in media)
        require(not any(target.exists() for _, target in outputs), 'Choose new Latchkey outputs')
        for file, target in outputs:
            file.rename(target)
    print(f'Passed {frames:,} Latchkey master frames, the contrasting phrase and dark Echo in the same groove, '
          'and three identical portable recalls.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
