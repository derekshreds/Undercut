#!/usr/bin/env python3
"""Verify Signal Bloom's four chord voicings, independent low end and wet stereo trails."""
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


TITLE = 'Signal Bloom'
BPM = 126
RATE = 48000
LOOP = (224, 256)
FRAMES = round(LOOP[1] * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)
NO_GRAIN = 'Glazed echoes without Grain.undercut'
PARAMETERS = {'feedbackBalance', 'feedbackToneSpread'}


def frame(beat):
    return round(beat * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)


def registry(scene):
    return {track['name']: (index + 1, track) for index, track in enumerate(scene['tracks'])}


def score(project, scene, tracks):
    require((scene['name'], scene['bpm'], scene['bars'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, BPM, 96, *LOOP), 'The four-chord session lost its song or loop range')
    kick, bass, synth, chords, pins, bus, echo, room = (tracks[name][1] for name in
        ('Felt foot', 'Moving floor', 'Ribbon saw', 'Canopy chords', 'Bright pin',
         'Bass and ribbon', 'Glazed echoes', 'Canopy room'))
    offbeats = sum(.014 < abs(at - round(at * 4) / 4) for at, _ in notes(bass))
    require(kick['pan'] == bass['pan'] == 0 and bass['outputId'] == synth['outputId'] == bus['id'] and
            len(kick['clips']) >= 315 and offbeats >= 220 and
            all(slot['sidechainTrackId'] == kick['id'] for slot in (bus['inserts'][0], echo['inserts'][1],
                                                                   room['inserts'][0])),
            'The kick, mono bass performance or keyed rooms are missing')
    require([slot['identifier'] for slot in echo['inserts']] == ['crusher', 'echo'] and not pins['inserts'],
            'Grain must color only the effect return')
    kit = project / 'Sources/Audio/Signal Bloom kit'
    require(len(list(kit.glob('*.wav'))) == 6, 'The six original percussion sources are missing')
    require(riff(kit / 'Porcelain pin.wav')['channels'] == 1,
            'The porcelain pin must reach either side from one mono source')

    harmonies = [(66, 69, 73, 76), (80, 73, 69, 62), (64, 69, 73, 78), (78, 71, 68, 64)]
    chord_rows = []
    floor_roots = []
    for i, first in enumerate(range(56, 64, 2)):
        at = first * 4 + 1.092
        roll = [(beat, note['pitch']) for beat, note in notes(chords) if at - .001 <= beat <= at + .070]
        actual = tuple(pitch for _, pitch in roll)
        require(actual == harmonies[i] and all(abs((b[0] - a[0]) - .021) < .0001 for a, b in zip(roll, roll[1:])),
                'A rolled chord changed voicing, direction or timing')
        chord_rows.append({'bar': first + 1, 'pitches': actual, 'rollBeats': .021})
        roots = [note['pitch'] for time, note in notes(bass) if first * 4. <= time <= first * 4. + 2.]
        require(len(roots) == 2 and roots[0] == roots[1] == (30, 26, 33, 28)[i],
                'The chord cycle does not retain the authored bass motion')
        floor_roots.append(roots[0])
    lane = next(lane for lane in synth['parameterLanes'] if lane['parameterId'] == 'rippleSaw')
    require(lane['enabled'] and max(p['value'] for p in lane['points'] if LOOP[0] <= p['beat'] < LOOP[1]) > .91,
            'The ribbon did not open into the drop')
    return {'kickHits': len(kick['clips']), 'offGridBassNotes': offbeats, 'chordVoicings': chord_rows,
            'bassRoots': floor_roots, 'chapters': guide(project, scene)}


def authored_delay(tracks):
    pins, echo = (tracks[name][1] for name in ('Bright pin', 'Glazed echoes'))
    send = next(send for send in pins['sends'] if send['targetId'] == echo['id'])
    curves = {lane['parameterId']: lane for lane in echo['parameterLanes']}
    require(set(curves) == PARAMETERS and all(lane['enabled'] for lane in curves.values()),
            'Both authored feedback curves must address Echo')
    require(all(lane['instanceId'] == echo['inserts'][1]['instanceId'] for lane in curves.values()),
            'The feedback lanes point at the wrong device')
    hits = [clip['beat'] for clip in pins['clips'] if LOOP[0] <= clip['beat'] < LOOP[1]]
    rows = []
    for beat in hits:
        positions = [p['value'] for p in send['balanceAutomation'] if beat - .032 <= p['beat'] <= beat + .24]
        side = max(positions, key=lambda value: abs(value - .5), default=.5)
        require(abs(side - .5) > .45, 'A porcelain throw no longer starts on one side')
        first_delay = .5 if side < .5 else 2. / 3.
        control = [next(p['value'] for p in curves[name]['points'] if abs(p['beat'] - at) < .0001)
                   for name, at in (('feedbackBalance', beat - .17),
                                    ('feedbackToneSpread', beat + first_delay + .30))]
        require(all((value > .8 if side < .5 else value < .2) for value in control),
                'The written feedback does not point toward the opposite speaker')
        rows.append((beat, 0 if side < .5 else 1))
    require(len(rows) == 8 and all(a[1] != b[1] for a, b in zip(rows, rows[1:])),
            'The eight first replies do not alternate')
    return rows


def saved_comparison(project, current):
    versions = list((project / 'Versions/Session.undercut saves').glob('*.undercutversion'))
    require(len(versions) == 1 and 'Even feedback tails' in versions[0].stem,
            'The earlier feedback mix is missing')
    scene = deepcopy(current)
    registry(scene)['Glazed echoes'][1]['parameterLanes'] = []
    require(scene == load(versions[0]), 'The earlier save differs by more than the two feedback lanes')
    return versions[0]


def channel_chunk(audio, channel, at, end):
    return audio[2 * frame(at) + channel:2 * frame(end) + channel:2]


def energy(samples):
    return sum(sample * sample for sample in samples)


def pulse_window(audio, channel, onset):
    return channel_chunk(audio, channel, onset + .010, min(LOOP[1], onset + .110))


def spectral_edge(chunk):
    # Sample differences emphasize the repeat's upper band without encoding or level matching.
    return sum((right - left) ** 2 for left, right in zip(chunk, chunk[1:])) / max(1.e-30, energy(chunk))


def delay_proof(previous, tone_only, current, throws):
    periods = (.5, 2. / 3.)
    rows = []
    for position, side in throws:
        other = 1 - side
        first = position + periods[side]
        before, after = (pulse_window(samples, side, first) for samples in (tone_only, current))
        direct_power = energy(after)
        first_leak = energy(pulse_window(current, other, first))
        first_change = energy([x-y for x, y in zip(before, after)]) / max(1.e-30, direct_power)
        require(direct_power > max(.0004, 5 * first_leak), 'Glazed echoes lost their first speaker')

        same_onset = position + 2 * periods[side]
        return_onset = position + sum(periods)
        original_same, trimmed_same = (pulse_window(samples, side, same_onset) for samples in (tone_only, current))
        original_other, bright_other = (pulse_window(samples, other, return_onset) for samples in (previous, current))
        loss = 10 * math.log10(max(1.e-30, energy(trimmed_same)) / max(1.e-30, energy(original_same)))
        brightness = spectral_edge(bright_other) / max(1.e-30, spectral_edge(original_other))
        rows.append({'beat': position, 'firstSpeaker': 'left' if side == 0 else 'right',
                     'firstRepeatPower': direct_power, 'firstOtherPower': first_leak, 'firstRepeatResidual': first_change,
                     'trimmedRepeatDB': loss, 'brightRepeatEdgeRatio': brightness})
    require(max(row['firstRepeatResidual'] for row in rows) < .005,
            f'Feedback Balance substantially altered a first repeat with the same tone: {rows}')
    require(all(row['trimmedRepeatDB'] < -3 and row['brightRepeatEdgeRatio'] > 1.10 for row in rows),
            f'The alternating feedback did not narrow and color subsequent repeats: {rows}')
    return rows


def matched(a, b, mp3):
    levels = [measured(path) for path in (a, b)]
    target = min(item['integratedLUFS'] for item in levels)
    adjustments = [target - item['integratedLUFS'] for item in levels]
    safe = min(11., -2. - max(item['truePeakDBTP'] + gain for item, gain in zip(levels, adjustments)))
    pair(a, b, mp3, FRAMES / RATE, safe + adjustments[0], safe + adjustments[1])
    return adjustments


def comparisons(app, main, prior, tone, clean, tracks, throws, work):
    current = work / 'Current effects.wav'
    prior_wave = work / 'Even feedback.wav'
    tone_wave = work / 'Tone only.wav'
    clean_wave = work / 'Wet Grain bypassed.wav'
    echo_index = tracks['Glazed echoes'][0]
    for session, wav in ((main, current), (prior, prior_wave), (tone, tone_wave), (clean, clean_wave)):
        render(app, session, wav, echo_index)
    samples = {file: wav_samples(file, riff(file)) for file in (current, prior_wave, tone_wave, clean_wave)}
    require(all(len(audio) == FRAMES * 2 for audio in samples.values()),
            'An effects comparison moved the drop')
    wet = samples[current]
    total = energy(wet)
    require(total > .01, 'The effect return is silent')
    feedback = energy([a-b for a,b in zip(wet, samples[prior_wave])]) / total
    grit = energy([a-b for a,b in zip(wet, samples[clean_wave])]) / total
    require(feedback > .004 and grit > .003, 'The wet treatments did not produce an audible difference')
    feedback_proof = delay_proof(samples[prior_wave], samples[tone_wave], wet, throws)
    lead, glaze = (work / f'{TITLE} - {part} A-B.mp3' for part in ('Feedback trails', 'Wet Grain'))
    effects = {'Feedback trails': {'relativeDifference': feedback, 'replies': feedback_proof,
                                    'loudnessAdjustmentsDB': matched(prior_wave, current, lead)},
               'Wet Grain': {'relativeDifference': grit, 'loudnessAdjustmentsDB': matched(clean_wave, current, glaze)}}
    for wav in samples:
        wav.unlink()

    isolated = {}
    for title, other in (('Moving floor', prior), ('Bright pin', clean)):
        render(app, main, current, tracks[title][0])
        render(app, other, prior_wave, tracks[title][0])
        digest = pcm_hash(current, riff(current))
        require(digest == pcm_hash(prior_wave, riff(prior_wave)) and measured(current)['rmsDBFS'] > -62,
                f'The wet treatment changed or removed the dry {title}')
        isolated[title] = digest
        current.unlink()
        prior_wave.unlink()
    return [lead, glaze], effects, isolated


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in folders.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='signal-bloom-', dir=stage) as temporary:
        work = Path(temporary)
        project = work / TITLE
        run([app, '--create-demo', project, '--signal-bloom'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks = registry(scene)
        authored = score(project, scene, tracks)
        throws = authored_delay(tracks)
        historical = saved_comparison(project, scene)
        midi = check_midi(project, scene, app, work)
        clean = project / NO_GRAIN
        bypassed = deepcopy(scene)
        registry(bypassed)['Glazed echoes'][1]['inserts'][0]['bypass'] = True
        write(clean, bypassed)
        tone_only = project / 'Tone comparison for verification.undercut'
        tone = deepcopy(scene)
        target = registry(tone)['Glazed echoes'][1]
        target['parameterLanes'] = [lane for lane in target['parameterLanes']
                                    if lane['parameterId'] != 'feedbackBalance']
        write(tone_only, tone)
        with renderable_revision(project, historical) as previous:
            previews, effects, isolated = comparisons(app, main, previous, tone_only, clean, tracks, throws, work)
            tone_only.unlink()
            old_drop = work / 'Old drop.wav'
            render(app, previous, old_drop)
            previous_pcm = pcm_hash(old_drop, riff(old_drop))
            old_drop.unlink()

        stereo, master = work / 'Mix stereo.json', work / 'Master.wav'
        run([app, '--render-project', main, '--output', master, '--stereo-report', stereo])
        audio = riff(master)
        frames = round(384 * 60 * RATE / BPM) + round(2.60 * RATE)
        require((audio['format'], audio['rate'], audio['bits'], audio['channels'], audio['frames']) ==
                (1, RATE, 24, 2, frames), 'Signal Bloom changed master format or length')
        levels, stereo_stats = measured(master), load(stereo)
        sections = {name: measured(master, start * 60 / BPM, beats * 60 / BPM) for name, start, beats in
                    (('First color', 32, 40), ('Reduced bridge', 203, 18), ('Main bloom', 224, 32),
                     ('Mix out', 352, 32))}
        require(-17.5 < levels['integratedLUFS'] < -9 and levels['truePeakDBTP'] <= -.7 and
                stereo_stats['bassUnder120Hz']['monoLossDb'] < .32 and
                sections['Main bloom']['rmsDBFS'] > sections['Reduced bridge']['rmsDBFS'] + 6,
                f'The four-chord mix lost headroom, bass mono compatibility or arrangement contrast: {levels}, {sections}')
        digest = pcm_hash(master, audio)
        listening = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame',
             '-b:a', '320k', '-metadata', f'title={TITLE}', listening])
        require(measured(listening)['truePeakDBTP'] < 0, 'The encoded master peaks above full scale')
        master.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Restored'
        run([unpack, 'extract', package, restored])
        require(sha(restored / NO_GRAIN) == sha(clean), 'The Grain bypass comparison did not transfer')
        restored_manifest = restored / main.name
        archived = saved_comparison(restored, load(restored_manifest))
        require(sha(archived) == sha(historical), 'The original saved feedback mix changed during transfer')
        with renderable_revision(restored, archived) as previous:
            render(app, previous, master)
            require(pcm_hash(master, riff(master)) == previous_pcm, 'The earlier mix changed during portable restore')
            master.unlink()
        run([app, '--render-project', restored_manifest, '--output', master])
        require(pcm_hash(master, riff(master)) == digest, 'Portable restore changed the full master')
        master.unlink()

        media = [listening, *previews]
        proof = work / f'{TITLE} qualification.json'
        write(proof, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'frames': frames,
                      'master': levels, 'masterPCM': digest, 'masterStereo': stereo_stats, 'sections': sections,
                      'identicalPortableRecall': True, 'floorPCMUnchanged': True, 'isolatedPCM': isolated,
                      'effects': effects, 'score': authored, 'midi': midi, 'dropFrames': FRAMES,
                      'history': {'relativePath': historical.relative_to(project).as_posix(), 'sha256': sha(historical),
                                  'dropPCM': previous_pcm, 'identicalPortableRecall': True},
                      'listeningSHA256': {path.name: sha(path) for path in media}})
        outputs = [(file, folders['Listening examples'] / file.name) for file in media]
        outputs.extend([(package, folders['Example Projects'] / package.name),
                        (proof, folders['Qualification'] / proof.name)])
        require(not any(path.exists() for _, path in outputs), 'Choose new Signal Bloom outputs')
        for file, path in outputs:
            file.rename(path)
    print(f'Passed {frames:,} Signal Bloom master frames, the rolled harmonic cycle, '
          'the eight colored feedback trails, unchanged dry sources and both portable recalls.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
