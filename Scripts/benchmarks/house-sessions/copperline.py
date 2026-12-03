#!/usr/bin/env python3
"""Qualify Copperline's repeated bass phrase, separate muted strokes and portable recalls."""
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


TITLE = 'Copperline'
BPM, RATE = 124, 48000
LOOP = (224, 256)
CUE_END = LOOP[1] + 4
DEAD_KEY = 12
QUESTION = (30, 33, 37, 30)
ANSWER = (35, 39, 33, 30)
POP = 255.188


def frame(beat):
    return round(beat * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)


FRAMES = frame(LOOP[1])


def channels(scene):
    return {track['name']: (i + 1, track) for i, track in enumerate(scene['tracks'])}


def line(track, start):
    return [(round(beat - start, 6), note['pitch'], note['length'], note['velocity'])
            for beat, note in notes(track) if start <= beat < start + 4]


def available_stems(project, scene, tracks):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 104, BPM, *LOOP), 'Copperline changed tempo, length or comparison')
    require([section['beat'] for section in scene['sections']] == [0, 32, 96, 160, 192, 224, 288, 352],
            'The full song lost its entry, exposed passage, return, answer or exit')
    kick, floor, body, wire, pops, dead, keys = (tracks[name][1] for name in
        ('Heel kick', 'F# floor', 'Hammer line', 'Thumb strikes', 'Octave pops', 'Dead strokes', 'Low chord stabs'))
    require(kick['pan'] == floor['pan'] == dead['pan'] == 0 and floor['inserts'][0]['sidechainTrackId'] == kick['id'] and
            not any(160 <= clip['beat'] < 192 for clip in kick['clips']) and
            not any(160 <= at < 192 for at, _ in notes(floor)),
            'The separate floor or exposed bass passage changed')
    first, twice = (line(body, beat) for beat in (LOOP[0], LOOP[0] + 4))
    require(first == twice and tuple(row[1] for row in first) == QUESTION and
            tuple(row[1] for row in line(body, LOOP[0] + 8)) == ANSWER and
            tuple(row[1] for row in line(body, 256)) == QUESTION,
            'The exact repeated question, turn or return changed')
    require([n['pitch'] for at, n in notes(floor) if 224 <= at < 240] == [30] * 12 and
            tuple(row[1] for row in line(keys, 224)) == (57, 61, 64) and
            tuple(row[1] for row in line(keys, 232)) == (57, 59, 63),
            'The chord answer needs F-sharp minor and B7 over the continuing F-sharp floor')

    phrase = [(at, note) for at, note in notes(body) if LOOP[0] <= at < LOOP[1]]
    muted = [(at, note) for at, note in notes(dead) if LOOP[0] <= at < LOOP[1]]
    require(len(muted) == 12 and [round(at-224, 6) for at, _ in muted[:4]] == [1.091, 2.546, 5.091, 6.546] and
            all(note['pitch'] == DEAD_KEY and note['length'] < .08 and abs(at - round(at)) > .07
                and not any(start < at + .045 and start + n['length'] > at - .045 for start, n in phrase)
                for at, note in muted), 'The short unpitched strikes must interlock with the written bass and kick')
    rendered = sorted((round(clip['beat'], 6), clip['name'], round(clip['length'], 6))
                      for track in (wire, pops) for clip in track['clips'] if LOOP[0] <= clip['beat'] < LOOP[1])
    expected = sorted((round(at, 6), 'Octave pop' if note['pitch'] == 42 else f'Thumb {note["pitch"]}',
                       round(note['length'], 6)) for at, note in phrase)
    require(rendered == expected and
            [round(at, 6) for at, note in phrase if note['pitch'] == 42] == [POP] and
            next(at for at, _ in notes(body) if at >= LOOP[1]) == LOOP[1] + .419,
            'The modeled accents must follow the actual MIDI and close with one deliberate octave')
    assets = sorted((project / 'Sources/Audio/Copperline').glob('*.wav'))
    require(len(assets) == 11, 'The original string sources and drum prints are missing')
    return {'chapters': guide(project, scene), 'riff': first, 'answer': ANSWER,
            'muteBeats': [at for at, _ in muted], 'octavePopBeat': POP, 'nextRootBeat': LOOP[1] + .419,
            'drySectionSeconds': LOOP[0] * 60 / BPM, 'popSeconds': POP * 60 / BPM,
            'kitSHA256': {file.name: sha(file) for file in assets}}


def parked_version(project, scene):
    files = list((project / 'Versions/Session.undercut saves').glob('*.undercutversion'))
    require(len(files) == 1 and 'Dead strokes parked' in files[0].name, 'The parked mute comparison is missing')
    copy = deepcopy(scene)
    channels(copy)['Dead strokes'][1]['mute'] = True
    require(load(files[0]) == copy, 'The parked comparison changed more than the isolated unpitched track')
    return files[0]


def bare_preview(app, project, scene, target, work):
    model = deepcopy(scene)
    model['loopEnd'] = CUE_END
    heard = {'Heel kick', 'F# floor', 'Hammer line', 'Thumb strikes', 'Octave pops', 'Dead strokes',
             'Drum bed', 'Wire body'}
    for track in model['tracks']:
        track['mute'] = track['name'] not in heard
    manifest, wav = project / 'Bare groove verification.undercut', work / 'Bare groove.wav'
    write(manifest, model)
    try:
        render(app, manifest, wav)
    finally:
        manifest.unlink()
    duration = frame(CUE_END) / RATE
    require(riff(wav)['frames'] == frame(CUE_END), 'The resolved bar after the pop was lost')
    loudness, peak = matching_playback(wav, 0., duration)
    gain = min(-16. - loudness, -2. - peak)
    run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', wav, '-af', f'volume={gain:.4f}dB',
         '-c:a', 'libmp3lame', '-b:a', '256k', '-metadata', f'title={target.stem}', target])
    wav.unlink()
    levels = measured(target)
    require(-21 < levels['integratedLUFS'] < -12 and levels['truePeakDBTP'] < -.9,
            f'The bare phrase is too quiet or peaks too high: {levels}')
    return dict(levels, popSecondsInCue=(POP - LOOP[0]) * 60 / BPM, rangeBeats=[LOOP[0], CUE_END])


def sample_power(path, hz, start, end):
    info = riff(path)
    first, last = round(start * RATE), round(end * RATE)
    with path.open('rb') as data:
        data.seek(info['offset'] + 3 * first)
        raw = data.read(3 * (last - first))
    window = [int.from_bytes(raw[i:i + 3], 'little', signed=True) *
              (.5 - .5 * math.cos(math.tau * (i // 3) / (last - first - 1))) for i in range(0, len(raw), 3)]
    theta = math.tau * hz / RATE
    real = sum(value * math.cos(theta * i) for i, value in enumerate(window))
    imaginary = sum(value * math.sin(theta * i) for i, value in enumerate(window))
    return real * real + imaginary * imaginary


def voices(app, project, main, tracks, work):
    stem = work / 'Mute.wav'
    render(app, main, stem, tracks['Dead strokes'][0])
    center = band_db(stem, None, 115)
    body = band_db(stem, 250, 2600)
    sample = wav_samples(stem, riff(stem))
    onset = LOOP[0] + 1.091
    def rms(one, tail):
        a, b = frame(onset + one), frame(onset + tail)
        return sum(x*x for x in sample[2*a:2*b]) / (2 * (b-a))
    struck = rms(.02, .07)
    later = rms(.28, .38)
    decay_db = 10 * math.log10(struck / max(later, 1e-20))
    require(body > center + 15 and body > -57 and decay_db > 15.,
            f'A quiet articulation must be audible, short and beyond the sub: {center}, {body}, {decay_db}')
    stem.unlink()
    kit = project / 'Sources/Audio/Copperline'
    fsharp = 440 * 2 ** ((30 - 69) / 12)
    thumb, pop = kit / 'Thumb 30.wav', kit / 'Octave pop.wav'
    thumb_pitch = sample_power(thumb, fsharp, .045, .37) / sample_power(thumb, fsharp * 1.29, .045, .37)
    pop_pitch = sample_power(pop, fsharp * 2, .034, .23) / sample_power(pop, fsharp, .034, .23)
    require(thumb_pitch > 8 and pop_pitch > 8, 'The two independent string articulations lost their octave relation')
    return {'muteBelow115HzDBFS': center, 'muteBand250To2600DBFS': body, 'muteDecayDB': decay_db,
            'thumbRootPowerRatio': thumb_pitch, 'popOctavePowerRatio': pop_pitch}


def compare(app, project, main, versions, tracks, work):
    a, b = work / 'Parked.wav', work / 'Current.wav'
    same = {}
    with renderable_revision(project, versions) as prior:
        for name in ('Heel kick', 'F# floor', 'Wire body'):
            render(app, prior, a, tracks[name][0])
            render(app, main, b, tracks[name][0])
            digest = pcm_hash(b, riff(b))
            require(digest == pcm_hash(a, riff(a)), f'The mute switch changed the pitched groove or {name}')
            same[name] = digest
            a.unlink()
            b.unlink()
        render(app, prior, a)
    render(app, main, b)
    before, current = (wav_samples(path, riff(path)) for path in (a,b))
    require(len(before) == len(current) == 2 * FRAMES, 'The mute comparison changed timing')
    change = sum((x-y) ** 2 for x, y in zip(before, current)) / sum(x*x for x in current)
    require(change > .0002, f'The left hand is buried in the kick-and-bass groove: {change}')
    destination = work / f'{TITLE} - Dead strokes A-B.mp3'
    match = make_pair(a, b, destination, -14., frames=FRAMES)
    prior_pcm = pcm_hash(a, riff(a))
    a.unlink()
    b.unlink()
    return destination, prior_pcm, {'unchangedAnchorPCM': same, 'relativeDifference': change, 'playback': match}


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in folders.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='copperline-', dir=stage) as directory:
        work = Path(directory)
        project = work / TITLE
        app_hash = sha(app)
        run([app, '--create-demo', project, '--copperline'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks = channels(scene)
        score = available_stems(project, scene, tracks)
        midi = check_midi(project, scene, app, work)
        old = parked_version(project, scene)
        bare = work / f'{TITLE} - Bare groove.mp3'
        cue = bare_preview(app, project, scene, bare, work)
        articulations = voices(app, project, main, tracks, work)
        pair, prior_pcm, comparison = compare(app, project, main, old, tracks, work)

        master, stereo = work / 'Master.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', stereo])
        info, levels, stereo_data = riff(master), measured(master), load(stereo)
        frames = round(416 * 60 * RATE / BPM) + round(2.45 * RATE)
        require((info['format'], info['channels'], info['rate'], info['bits'], info['frames']) ==
                (1, 2, RATE, 24, frames), 'Copperline changed its master length or format')
        sections = {name: measured(master, beat * 60 / BPM, size * 60 / BPM)
                    for name, beat, size in (('Early groove', 40, 24), ('Bare strings', 164, 24),
                                              ('Copperline', 224, 32), ('Mix out', 376, 24))}
        bands = {'45To115Hz': band_db(master, 45, 115), '115To800Hz': band_db(master, 115, 800),
                 'above2kHz': band_db(master, 2000, None)}
        require(-18 < levels['integratedLUFS'] < -9 and levels['truePeakDBTP'] <= -.65 and
                stereo_data['bassUnder120Hz']['monoLossDb'] < .22 and
                sections['Copperline']['rmsDBFS'] > sections['Bare strings']['rmsDBFS'] + 4 and
                bands['115To800Hz'] > bands['above2kHz'] + 8.,
                f'The master lost bass focus, headroom or its exposed contrast: {levels}, {sections}, {bands}')
        master_pcm = pcm_hash(master, info)
        listen = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame', '-b:a', '256k',
             '-metadata', f'title={TITLE}', listen])
        require(measured(listen)['truePeakDBTP'] < 0, 'The encoded full track clips')
        master.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Working extract'
        run([unpack, 'extract', package, restored])
        recalled = restored / main.name
        old_copy = parked_version(restored, load(recalled))
        require(sha(old_copy) == sha(old), 'The parked articulation changed in transfer')
        with renderable_revision(restored, old_copy) as prior:
            render(app, prior, master)
            require(pcm_hash(master, riff(master)) == prior_pcm, 'The parked groove does not recall')
            master.unlink()
        run([app, '--render-project', recalled, '--output', master])
        require(pcm_hash(master, riff(master)) == master_pcm and sha(app) == app_hash,
                'Moving the archive or app changed the full master')
        master.unlink()

        media = (listen, bare, pair)
        proof = work / f'{TITLE} qualification.json'
        write(proof, {'appSHA256': app_hash, 'packageSHA256': sha(package), 'frames': frames, 'dropFrames': FRAMES,
                      'master': levels, 'masterStereo': stereo_data, 'masterBandsDBFS': bands, 'masterPCM': master_pcm,
                      'sections': sections, 'score': score, 'midi': midi, 'identicalPortableRecall': True,
                      'effects': {'bareGroove': cue, 'voices': articulations, 'deadStrokes': comparison},
                      'history': {'relativePath': old.relative_to(project).as_posix(), 'sha256': sha(old),
                                  'dropPCM': prior_pcm, 'identicalPortableRecall': True},
                      'listeningSHA256': {file.name: sha(file) for file in media}})
        outputs = [(package, folders['Example Projects'] / package.name),
                   (proof, folders['Qualification'] / proof.name)]
        outputs.extend((file, folders['Listening examples'] / file.name) for file in media)
        require(not any(target.exists() for _, target in outputs), 'Choose new Copperline outputs')
        for file, target in outputs:
            file.rename(target)
    print(f'Passed {frames:,} Copperline master frames, repeated riff, separate dead strokes, octave resolution, '
          'matched comparisons and both portable recalls.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
