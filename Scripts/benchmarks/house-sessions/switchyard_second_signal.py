#!/usr/bin/env python3
"""Verify the Second Signal writing edit in its unchanged Switchyard palette."""
import argparse
from copy import deepcopy
import math
from pathlib import Path
from tempfile import TemporaryDirectory

from counterweight_low_ripple import band_db, make_pair
from originals import notes
from slip_angle_width import renderable_revision
from swing_edit import render, wav_samples
from switchyard import BPM, RATE, LOOP, FRAMES, channel_map
from verify import check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, write


TITLE = 'Switchyard - Second Signal'
FIRST_TAKE, SECOND_TAKE = 'Second Signal hook', 'Original Switchyard answer'
WIDTH = LOOP[1] - LOOP[0]
QUESTION = (29, 32, 36, 29)
ANSWER = (39, 36, 34, 29)
ALTERED_ENDING = (39, 37, 36, 29, 32)
LOW_ENDING = (36, 34, 32, 29)


def drop_clip(scene):
    track = channel_map(scene)['Low saw'][1]
    return next(clip for clip in track['clips'] if clip['beat'] == LOOP[0])


def note_tuple(pitch, beat, length, velocity, channel=1):
    return pitch, round(beat, 8), round(length, 8), round(velocity, 7), channel


def as_take(notes_):
    return [note_tuple(*row[:5]) for row in notes_]


def as_clip(notes_):
    return [note_tuple(row['pitch'], row['beat'], row['length'], row['velocity'], row.get('channel', 1))
            for row in notes_]


def signatures(track, start, end):
    return tuple(note['pitch'] for beat, note in notes(track) if start <= beat < end)


def projected_comparison(project, scene, published):
    versions = list((project / 'Versions/Session.undercut saves').glob('*.undercutversion'))
    require(len(versions) == 1 and 'Original answer in this mix' in versions[0].name,
            'The Working archive lacks the projected original answer')
    earlier = load(versions[0])
    fresh, published_drop, old = map(drop_clip, (scene, published, earlier))
    comp = fresh['midiComp']
    first, second = comp['takes']
    require((fresh['name'], fresh['length'], comp['viewStart']) == ('Switchyard', 64, 0) and
            (first['name'], second['name']) == (FIRST_TAKE, SECOND_TAKE) and
            all((take['start'], take['length']) == (0, 64) for take in (first, second)) and
            not comp['ranges'] and as_take(first['notes']) == as_clip(fresh['notes']),
            'The authored take must be heard by default over the entire clip')

    original = [row for row in as_clip(published_drop['notes']) if row[1] < WIDTH]
    unchanged = [row for row in as_take(first['notes']) if row[1] >= WIDTH]
    require(as_take(second['notes']) == original + unchanged and first['controls'] == second['controls'],
            'Take B must restore the published notes only within the actual comparison range')
    require(old['midiComp']['ranges'] == [[second['id'], 0, WIDTH]] and
            as_clip(old['notes']) == original + unchanged,
            'The saved comparison is not the same range projection as MIDI Take Apply B')
    baseline = deepcopy(scene)
    baseline_clip = drop_clip(baseline)
    baseline_clip['notes'] = old['notes']
    baseline_clip['midiComp']['ranges'] = old['midiComp']['ranges']
    require(baseline == earlier, 'The comparison changed devices, drums, routing or any other clip')
    return versions[0], {'track': 'Low saw', 'clipName': fresh['name'], 'clipId': fresh['id'],
                         'clipBeat': fresh['beat'], 'clipLength': fresh['length'], 'localRange': [0, WIDTH],
                         'defaultTake': {'name': first['name'], 'id': first['id']},
                         'originalTake': {'name': second['name'], 'id': second['id']},
                         'originalNotesInRange': len(original), 'unchangedNotesOutsideRange': len(unchanged)}


def score_proof(project, scene, published, source):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 96, BPM, *LOOP), 'The composition edit changed Switchyard’s form or tempo')
    tracks, original = channel_map(scene), channel_map(published)
    hook, floor, rim, clap = (tracks[name][1] for name in ('Low saw', 'Track bed', 'Switch rim', 'Palms'))
    require(all(signatures(hook, beat, beat + 4) == QUESTION for beat in (240, 256, 272)) and
            all(signatures(hook, beat, beat + 4) == ANSWER for beat in (244, 260, 276)) and
            signatures(hook, 252, 256) == ALTERED_ENDING and signatures(hook, 268, 272) == LOW_ENDING and
            signatures(hook, 304, 308)[:3] == QUESTION[:3] and signatures(hook, 304, 308)[3:] == (32, 29),
            'The recurring question, contrasting response or later answer no longer reads clearly')
    require(signatures(hook, 24, 28) == QUESTION[:3], 'The intro no longer reveals the question in pieces')
    rim_hits = [clip['beat'] for clip in rim['clips'] if LOOP[0] <= clip['beat'] < LOOP[1]]
    free_rims = [at for at in rim_hits if not any(
        beat < at + .048 and beat + note['length'] > at - .048 for beat, note in notes(hook))]
    require(len(rim_hits) == 8 and len(free_rims) >= 6, 'The original rim needs an intentional opening in the phrase')
    require(signatures(floor, 176, 192) == (32, 32, 27, 32) and
            signatures(hook, 184, 192) == (39, 34, 31, 32, 36, 32) and
            signatures(hook, 192, 200) == (36, 28, 29),
            'The E-flat to A-flat phrase and C/E to F return changed')
    require(all(any(beat <= at < beat + note['length'] and note['pitch'] == 32
                    for beat, note in notes(floor)) for at in (178.544, 179.408, 190.543)),
            'The A-flat pedal must support the upper notes before the return to F')
    before = [row['beat'] for row in original['Palms'][1]['clips']]
    after = [row['beat'] for row in clap['clips']]
    require(len(before) == len(after) and [(a, b) for a, b in zip(before, after) if a != b] == [(209.014, 208.017)],
            'Exactly one post-break clap should shift to the downbeat')
    asset = project / 'Sources/Audio/Switchyard kit'
    source_asset = source / 'Sources/Audio/Switchyard kit'
    kit_hashes = {path.name: sha(path) for path in asset.glob('*.wav')}
    require(len(kit_hashes) == 6 and kit_hashes == {path.name: sha(path) for path in source_asset.glob('*.wav')},
            'The original Switchyard drum prints changed')
    return {'chapters': guide(project, scene), 'question': QUESTION, 'answer': ANSWER,
            'firstEnding': ALTERED_ENDING, 'laterEnding': LOW_ENDING, 'openRimBeats': free_rims,
            'aFlatPassage': [176, 192], 'movedClap': [209.014, 208.017], 'kitSHA256': kit_hashes}


def anchor_proof(app, project, main, archived, scene, work):
    a, b = work / 'Before.wav', work / 'After.wav'
    tracks = channel_map(scene)
    fixed = {}
    with renderable_revision(project, archived) as comparison:
        for name in ('Deck kick', 'Track bed'):
            for manifest, target in ((comparison, a), (main, b)):
                render(app, manifest, target, tracks[name][0])
            digest = pcm_hash(a, riff(a))
            require(digest == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -53,
                    f'The matched composition loop changed the {name}')
            fixed[name] = digest
            a.unlink()
            b.unlink()
        render(app, comparison, a)
    render(app, main, b)
    dry, active = (wav_samples(path, riff(path)) for path in (a, b))
    require(len(dry) == len(active) == 2 * FRAMES, 'The comparison clipped or moved the range')
    power = sum(value * value for value in active)
    difference = sum((left - right) ** 2 for left, right in zip(dry, active)) / power
    require(difference > .055, f'The writing edit is too quiet in the full mix: {difference}')
    output = work / f'{TITLE} - Composition A-B.mp3'
    playback = make_pair(a, b, output, -14.0, frames=FRAMES)
    original_pcm, new_pcm = (pcm_hash(path, riff(path)) for path in (a, b))
    a.unlink()
    b.unlink()
    return output, original_pcm, new_pcm, {'fixedAnchorPCM': fixed,
                                           'relativeDifference': difference, 'playback': playback}


def bridge_proof(app, project, scene, work):
    bridge = deepcopy(scene)
    bridge['loopStart'], bridge['loopEnd'] = 176, 192
    manifest, audio = project / 'Bridge for verification.undercut', work / 'Bridge sub.wav'
    write(manifest, bridge)
    render(app, manifest, audio, channel_map(scene)['Track bed'][0])
    manifest.unlink()
    wave = wav_samples(audio, riff(audio))
    audio.unlink()

    def projection(beat, pitch):
        first, last = (round((beat + offset) * 60 * RATE / BPM) for offset in (0., .46))
        hz = 440 * 2 ** ((pitch - 69) / 12)
        signal = [(l + r) * .5 for l, r in zip(wave[2*first:2*last:2], wave[2*first+1:2*last:2])]
        window = [x * (.5 - .5 * math.cos(math.tau * n / (len(signal) - 1))) for n, x in enumerate(signal)]
        theta = math.tau * hz / RATE
        real = sum(value * math.cos(theta * n) for n, value in enumerate(window))
        imag = sum(value * math.sin(theta * n) for n, value in enumerate(window))
        return real * real + imag * imag

    ratios = [projection(beat, expected) / max(1e-9, projection(beat, other))
              for beat, expected, other in ((.67, 32, 29), (8.75, 27, 32), (12.68, 32, 29))]
    require(min(ratios) > 1.25, f'The audible bridge pedal lost its A-flat / E-flat pitches: {ratios}')
    return {'intendedToNeighborPitchPower': ratios}


def qualify(app, unpack, stage, original):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in folders.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='switchyard-second-signal-', dir=stage) as temp:
        work = Path(temp)
        project, source = work / TITLE, work / 'Published Switchyard extract'
        app_hash, original_hash = sha(app), sha(original)
        run([unpack, 'extract', original, source])
        published = load(source / 'Session.undercut')
        run([app, '--create-demo', project, '--switchyard-second-signal'])
        main = project / 'Session.undercut'
        scene = load(main)
        archived, take = projected_comparison(project, scene, published)
        score = score_proof(project, scene, published, source)
        midi = check_midi(project, scene, app, work)
        mix_pair, original_pcm, active_pcm, comparison = anchor_proof(app, project, main, archived, scene, work)
        bridge = bridge_proof(app, project, scene, work)

        master, stereo = work / 'Master.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', stereo])
        info, levels, stereo_proof = riff(master), measured(master), load(stereo)
        frames = round(384 * 60 * RATE / BPM) + round(2.8 * RATE)
        require((info['format'], info['channels'], info['rate'], info['bits'], info['frames']) ==
                (1, 2, RATE, 24, frames), 'The edited arrangement changed full delivery format')
        sections = {name: measured(master, beat * 60 / BPM, width * 60 / BPM)
                    for name, beat, width in (('First pocket', 40, 32), ('A-flat in the tunnel', 176, 16),
                                              ('Main drop', 240, 32), ('Final return', 304, 32))}
        bands = {'115To800Hz': band_db(master, 115, 800), 'above2kHz': band_db(master, 2000, None)}
        require(-18 < levels['integratedLUFS'] < -9 and levels['truePeakDBTP'] <= -.65 and
                stereo_proof['bassUnder120Hz']['monoLossDb'] < .24 and
                sections['Main drop']['rmsDBFS'] > sections['A-flat in the tunnel']['rmsDBFS'] + 6 and
                bands['115To800Hz'] > bands['above2kHz'] + 8.5,
                f'The new arrangement lost the drop contrast, low-end focus or headroom: {levels}, {sections}, {bands}')
        master_pcm = pcm_hash(master, info)
        song = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame',
             '-b:a', '256k', '-metadata', f'title={TITLE}', song])
        require(measured(song)['truePeakDBTP'] < 0, 'The encoded composition master clips')
        master.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Working extract'
        run([unpack, 'extract', package, restored])
        restored_main = restored / main.name
        restored_archived, restored_take = projected_comparison(restored, load(restored_main), published)
        require(sha(restored_archived) == sha(archived) and take == restored_take,
                'Working transfer changed the song’s named take or range projection')
        with renderable_revision(restored, restored_archived) as earlier:
            render(app, earlier, master)
            require(pcm_hash(master, riff(master)) == original_pcm, 'The earlier answer changed on portable recall')
            master.unlink()
        run([app, '--render-project', restored_main, '--output', master])
        require(pcm_hash(master, riff(master)) == master_pcm and sha(app) == app_hash and sha(original) == original_hash,
                'The portable master or the original release changed during qualification')
        master.unlink()

        receipt = work / f'{TITLE} qualification.json'
        write(receipt, {'appSHA256': app_hash, 'packageSHA256': sha(package), 'publishedSwitchyardSHA256': original_hash,
                        'frames': frames, 'dropFrames': FRAMES, 'master': levels, 'masterBandsDBFS': bands,
                        'masterPCM': master_pcm, 'activeDropPCM': active_pcm, 'masterStereo': stereo_proof,
                        'sections': sections, 'identicalPortableRecall': True, 'score': score, 'midi': midi,
                        'takeComparison': take, 'effects': {'composition': comparison, 'bridge': bridge},
                        'history': {'relativePath': archived.relative_to(project).as_posix(), 'sha256': sha(archived),
                                    'dropPCM': original_pcm, 'identicalPortableRecall': True},
                        'listeningSHA256': {path.name: sha(path) for path in (song, mix_pair)}})
        outputs = [(package, folders['Example Projects'] / package.name),
                   (receipt, folders['Qualification'] / receipt.name)]
        outputs.extend((path, folders['Listening examples'] / path.name) for path in (song, mix_pair))
        require(not any(destination.exists() for _, destination in outputs), 'Choose new Second Signal outputs')
        for path, destination in outputs:
            path.rename(destination)
    print(f'Passed {frames:,} Second Signal master frames, the recurring hook and tonal departure, '
          'the exact original take in range, level-matched full-mix A/B and both portable recalls.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    parser.add_argument('original', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve(), args.original.resolve())
