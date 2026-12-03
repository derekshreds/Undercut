#!/usr/bin/env python3
"""Qualify the Low Ripple rework against the original Counterweight performance."""
import argparse
from array import array
from copy import deepcopy
import json
import math
from pathlib import Path
import re
from shutil import copy2, copytree
from statistics import median
import sys
from tempfile import TemporaryDirectory

from originals import notes, original_timing
from slip_angle_width import renderable_revision
from swing_edit import render, wav_samples
from turnaround import pair
from verify import check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, write


TITLE = 'Counterweight - Low Ripple'
BPM = 126
RATE = 48000
LOOP = (288, 352)
FRAMES = round(LOOP[1] * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)
GROOVE_END = LOOP[0] + 16
GROOVE_FRAMES = round(GROOVE_END * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)


def channels(scene):
    return {track['name']: (i + 1, track) for i, track in enumerate(scene['tracks'])}


def versions(project, scene):
    revisions = list((project / 'Versions/Session.undercut saves').glob('*.undercutversion'))
    require(len(revisions) == 2, 'The original and parked Working versions are required')
    original = next(path for path in revisions if 'Original Counterweight mix' in path.name)
    parked = next(path for path in revisions if 'Low Ripple still room' in path.name)
    flat = deepcopy(scene)
    wall = channels(flat)['Wall reflections'][1]
    wall['parameterLanes'] = [lane for lane in wall['parameterLanes'] if lane['parameterId'] != 'lateOrbitDepth']
    require(flat == load(parked), 'Parking Halo changes more than Late orbit depth')
    return original, parked


def score_proof(project, scene, original, tracks):
    require((scene['name'], scene['bpm'], scene['bars'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, BPM, 104, *LOOP), 'Counterweight changed its tempo, form or comparison range')
    require(all(scene[key] == original[key] for key in (
        'sections', 'master', 'masterInserts', 'masterPostFx', 'songEnd', 'exportTailSeconds')),
        'The original song form or master settings changed')
    old_tracks = channels(original)
    require(all(tracks[name][1] == track for name, (_, track) in old_tracks.items()
                if name not in ('Counterweight bass', 'Saw bus', 'Low end')),
            'The rework altered the original kit, Flywheel lead, chords, or rhythm processing')
    backing = tracks['Saw bus'][1]
    old_backing = old_tracks['Saw bus'][1]
    require(backing['inserts'][-1]['identifier'] == 'spectral-eq' and backing['automation'] and
            dict(backing, inserts=backing['inserts'][:-1], automation=old_backing['automation']) == old_backing,
            'The saw bus may only add the backing tone and level balance')
    low_end = tracks['Low end'][1]
    require(low_end['inserts'][-1]['identifier'] == 'spectral-eq' and
            dict(low_end, inserts=low_end['inserts'][:-1]) == old_tracks['Low end'][1],
            'The bass bus must keep its original kick sidechain with the new tone after it')
    bass = tracks['Counterweight bass'][1]
    sub = tracks['Sub foundation'][1]
    require(bass['clips'] == old_tracks['Counterweight bass'][1]['clips'] and bass['pan'] == sub['pan'] == 0,
            'The rework moved an original bass note or its pitch bend')
    require(len(sub['clips']) == len(bass['clips']) and
            all((low['beat'], low['length'], low.get('midiControls')) ==
                (played['beat'], played['length'], played.get('midiControls'))
                for low, played in zip(sub['clips'], bass['clips'])),
            'The sine left Counterweight’s original pocket')
    played, foundation = notes(bass), notes(sub)
    require(len(played) == len(foundation) and all(
        when == start and dict(note, pitch=note['pitch'] - (12 if note['pitch'] > 39 else 0)) == low
        for (when, note), (start, low) in zip(played, foundation)), 'The added sine has a different performance')
    require(next(beat for beat, _ in played if beat >= LOOP[0]) == LOOP[0] + .5 and
            not any(192. <= beat < 264. for beat, _ in played),
            'The returning bass no longer follows the original breakdown and offbeat entrance')
    macro, = [lane for lane in bass['parameterLanes'] if lane['parameterId'] == 'macro1']
    require([lane for lane in bass['parameterLanes'] if lane is not macro] ==
            old_tracks['Counterweight bass'][1]['parameterLanes'] and macro['enabled'] and
            macro['instanceId'] == bass['instrumentPlugin']['instanceId'] and
            sum(.90 < point['value'] and LOOP[0] < point['beat'] < LOOP[1] for point in macro['points']) >= 8,
            'The low saw needs the original cutoff and PM lanes plus its note-level opening')
    wall = tracks['Wall reflections'][1]
    send, = bass['sends']
    require(send['targetId'] == wall['id'] and send['gain'] == 0 and
            sum(point['value'] >= .9 for point in send['automation']) >= 8 and
            set(lane['parameterId'] for lane in wall['parameterLanes']) ==
            {'lateOrbitDepth', 'lateOrbitPeriod', 'lateOrbitPhase'}, 'The timed bass replies are missing')
    kit = project / 'Sources/Audio/Counterweight'
    require(len(list(kit.glob('*.wav'))) == 11, 'The collected Counterweight kit is incomplete')
    return dict(original_timing(original), bassNotes=len(played), bassPitchRange=[min(n['pitch'] for _, n in played),
                max(n['pitch'] for _, n in played)], chapters=guide(project, scene),
                sourceSHA256={path.name: sha(path) for path in sorted(kit.glob('*.wav'))})


def matching_playback(path, start, duration):
    filters = f'atrim=start={start:.9f}:duration={duration:.9f},asetpts=N/SR/TB,loudnorm=print_format=json'
    result = run(['ffmpeg', '-hide_banner', '-nostdin', '-nostats', '-i', path, '-af', filters,
                  '-f', 'null', '-']).stderr.decode()
    report, _ = json.JSONDecoder().raw_decode(result[result.rfind('{'):])
    return float(report['input_i']), float(report['input_tp'])


def make_pair(a, b, destination, target, frames=FRAMES):
    duration = frames / RATE
    reference = [matching_playback(path, 0., duration) for path in (a, b)]
    loudest_safe = min(target, *[loudness - peak - 2.2 for loudness, peak in reference])
    gains = [loudest_safe - loudness for loudness, _ in reference]
    pair(a, b, destination, duration, *gains)
    levels = [matching_playback(destination, start, duration) for start in (0., duration + .65)]
    require(abs(levels[0][0] - levels[1][0]) <= .16 and max(row[1] for row in levels) < -.8,
            f'Encoded A/B differs in loudness or clips: {levels}')
    return {'encodedLUFS': [row[0] for row in levels], 'encodedPeakDBTP': [row[1] for row in levels],
            'gainDB': gains, 'secondStartsSeconds': duration + .65}


def changes(a, b):
    before, after = (wav_samples(path, riff(path)) for path in (a, b))
    require(len(before) == len(after) == FRAMES * 2, 'The drop comparison changed timing')
    power = sum(value * value for value in after)
    difference = sum((a - b) ** 2 for a, b in zip(before, after)) / power
    mid_error = max(abs((before[n] + before[n + 1]) - (after[n] + after[n + 1])) * .5
                    for n in range(0, len(before), 2))
    return difference, mid_error


def orbit_directions(a, b):
    parked, moving = (wav_samples(path, riff(path)) for path in (a, b))
    loop_start = round(LOOP[0] * 60 * RATE / BPM)

    def transfer(start, end):
        frames = [round(beat * 60 * RATE / BPM) - loop_start for beat in (start, end)]
        dot = power = 0.
        for i in range(2 * frames[0], 2 * frames[1], 2):
            center = .5 * (parked[i] + parked[i + 1])
            to_right = .5 * ((moving[i + 1] - moving[i]) - (parked[i + 1] - parked[i]))
            dot += center * to_right
            power += center * center
        require(power > .001, 'A selected Halo beat window has no measurable reverb pickup')
        return dot / power

    results = [{'barBeat': bar, 'firstRightwardTransfer': transfer(bar + .68, bar + 1.31),
                'secondRightwardTransfer': transfer(bar + 2.68, bar + 3.31)} for bar in (292, 308, 324)]
    require(all(item['firstRightwardTransfer'] > .21 and item['secondRightwardTransfer'] < -.32 for item in results),
            f'The Halo reply lost its right-then-left movement: {results}')
    return results


def band_db(path, highpass=None, lowpass=None):
    filters = ([f'highpass=f={highpass}'] if highpass else []) + ([f'lowpass=f={lowpass}'] if lowpass else [])
    filters.append('astats=reset=0')
    result = run(['ffmpeg', '-nostdin', '-hide_banner', '-nostats', '-i', path, '-af', ','.join(filters),
                  '-f', 'null', '-']).stderr.decode()
    return float(re.findall(r'RMS level dB: ([-.\d]+)', result)[-1])


def bass_weight(before, after, gains):
    bands = ((45, 115), (115, 700), (1800, None))
    labels = ('45To115Hz', '115To700Hz', 'above1800Hz')
    return {label: (band_db(after, *bounds) + gains[1]) - (band_db(before, *bounds) + gains[0])
            for label, bounds in zip(labels, bands)}


def pocket_weight(before, after, gains, track):
    scale = 60 * RATE / BPM
    origin = round(LOOP[0] * scale)
    windows = []
    for at, note in notes(track):
        if not LOOP[0] <= at < LOOP[1] or note['length'] < .6:
            continue
        enter = at + .07
        leave = min(math.floor(enter) + .945, at + .43)
        if leave - enter >= .16:
            windows.append(tuple(2 * (round(beat * scale) - origin) for beat in (enter, leave)))
    require(len(windows) >= 20, 'The drop lost its longer offbeat bass pockets')

    def rms(path, low, high):
        raw = run(['ffmpeg', '-v', 'error', '-nostdin', '-i', path, '-af',
                   f'highpass=f={low},lowpass=f={high}', '-f', 'f32le', '-acodec', 'pcm_f32le', '-']).stdout
        samples = array('f')
        samples.frombytes(raw)
        if sys.byteorder == 'big':
            samples.byteswap()
        power = sum(sum(x * x for x in samples[one:last]) for one, last in windows)
        return 10 * math.log10(power / sum(last - one for one, last in windows))

    bands = ((45, 115), (115, 700))
    return {'noteWindows': len(windows), **{
        f'{lo}To{hi}Hz': (rms(after, lo, hi) + gains[1]) - (rms(before, lo, hi) + gains[0])
        for lo, hi in bands}}


def peak_in_kick_windows(path, gain):
    audio = wav_samples(path, riff(path))
    begin = round(LOOP[0] * 60 * RATE / BPM)
    peaks = []
    for beat in range(LOOP[0], LOOP[1]):
        start = 2 * (round(beat * 60 * RATE / BPM) - begin)
        end = start + 2 * round(.055 * RATE)
        peaks.append(max(abs(audio[n] + audio[n + 1]) * .5 for n in range(start, end, 2)))
    return median(peaks) * 10 ** (gain / 20)


def isolated_bass(app, main, tracks, work):
    dry = work / 'Low saw.wav'
    render(app, main, dry, tracks['Counterweight bass'][0])
    low, growl, air = (band_db(dry, *band) for band in ((None, 120), (120, 950), (2400, None)))
    require(growl > air + 13 and low > -42 and growl > -41,
            f'The isolated saw lost its low end or turned bright: {low}, {growl}, {air}')
    dry.unlink()
    rhythm = work / 'Low end.wav'
    render(app, main, rhythm, tracks['Low end'][0])
    level, peak = matching_playback(rhythm, 0., FRAMES / RATE)
    gain = min(-16. - level, -2. - peak)
    destination = work / f'{TITLE} - Bass groove.mp3'
    run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', rhythm,
         '-af', f'volume={gain:.4f}dB', '-c:a', 'libmp3lame', '-b:a', '320k',
         '-metadata', f'title={destination.stem}', destination])
    rhythm.unlink()
    encoded = measured(destination)
    require(-20.5 < encoded['integratedLUFS'] < -12 and encoded['truePeakDBTP'] < -.8,
            f'The isolated bass is too quiet or clips: {encoded}')
    return destination, {'below120HzDBFS': low, '120To950HzDBFS': growl, 'above2400HzDBFS': air,
                         'playback': encoded}


def groove_audition(app, project, original, scene, work, destination):
    instruments = {'Pneumatic kick', 'Rhythm', 'Counterweight bass', 'Sub foundation', 'Low end'}
    audio = []
    for side, model in (('Original', original), ('Low Ripple', scene)):
        edited = deepcopy(model)
        edited['loopStart'], edited['loopEnd'] = LOOP[0], GROOVE_END
        for track in edited['tracks']:
            track['mute'] = track['name'] not in instruments
        manifest = project / f'{side} kick and bass for audition.undercut'
        wave = work / f'{side} kick and bass.wav'
        require(not manifest.exists(), 'Choose a fresh kick and bass audition manifest')
        try:
            write(manifest, edited)
            render(app, manifest, wave)
        finally:
            manifest.unlink(missing_ok=True)
        require(riff(wave)['frames'] == GROOVE_FRAMES, 'The kick and bass audition changed timing')
        audio.append(wave)
    match = make_pair(*audio, destination, -15., frames=GROOVE_FRAMES)
    match.update({'loopBeats': [LOOP[0], GROOVE_END], 'framesPerVersion': GROOVE_FRAMES})
    for wave in audio:
        wave.unlink()
    return match


def comparisons(app, reference, project, main, old, still, tracks, work):
    a, b = work / 'Original.wav', work / 'New.wav'
    with renderable_revision(project, old) as prior:
        render(app, prior, a)
    original_pcm = pcm_hash(a, riff(a))
    if reference is not None:
        published = work / 'Published.wav'
        with TemporaryDirectory(prefix='approved-original-', dir=work) as scratch:
            approved = Path(scratch)
            copytree(reference.parent / 'Sources', approved / 'Sources')
            copied_manifest = approved / reference.name
            copy2(reference, copied_manifest)
            render(app, copied_manifest, published)
        require(pcm_hash(published, riff(published)) == original_pcm,
                'The archived original does not match the published chord revision')
        published.unlink()
    render(app, main, b)
    difference, _ = changes(a, b)
    require(difference > .035, f'The new bass is too quiet to change the full drop: {difference}')
    master_pair = work / f'{TITLE} - Original then Low Ripple.mp3'
    comparison = make_pair(a, b, master_pair, -14.)
    weights = bass_weight(a, b, comparison['gainDB'])
    pockets = pocket_weight(a, b, comparison['gainDB'], tracks['Counterweight bass'][1])
    kick_ratio = peak_in_kick_windows(b, comparison['gainDB'][1]) / peak_in_kick_windows(a, comparison['gainDB'][0])
    require(weights['45To115Hz'] > -.5 and weights['115To700Hz'] > .2 and weights['above1800Hz'] < -.75 and
            pockets['45To115Hz'] > -.5 and pockets['115To700Hz'] > .60 and kick_ratio > .86,
            f'The matched bass must hold its sub weight and add body offbeat: {weights}, {pockets}, {kick_ratio}')
    comparison['gainMatchedBandDifferenceDB'] = weights
    comparison['gainMatchedBassPocketDB'] = pockets
    comparison['gainMatchedKickPeakRatio'] = kick_ratio
    a.unlink()

    with renderable_revision(project, still) as parked:
        render(app, parked, a)
        parked_pcm = pcm_hash(a, riff(a))
        halo_full, _ = changes(a, b)
        a.unlink()
        b.unlink()
        render(app, parked, a, tracks['Wall reflections'][0])
        render(app, main, b, tracks['Wall reflections'][0])
    wet_change, mono_error = changes(a, b)
    require(halo_full > .00012 and wet_change > .075 and mono_error < .000025,
            f'The Halo reply is too quiet, or changes its mono signal: {halo_full}, {wet_change}, {mono_error}')
    directions = orbit_directions(a, b)
    halo_pair = work / f'{TITLE} - Halo return A-B.mp3'
    halo = make_pair(a, b, halo_pair, -17.)
    a.unlink()
    b.unlink()
    solo, bass = isolated_bass(app, main, tracks, work)
    groove = work / f'{TITLE} - Kick and bass A-B.mp3'
    groove_receipt = groove_audition(app, project, load(old), load(main), work, groove)
    return [master_pair, groove, solo, halo_pair], {
        'originalVsLowRipple': dict(comparison, relativeDifference=difference),
        'halo': dict(halo, wetRelativeDifference=wet_change, fullMixRelativeDifference=halo_full,
                     monoPeakError=mono_error, directions=directions),
        'isolatedBass': bass, 'kickAndBass': groove_receipt}, (original_pcm, parked_pcm)


def qualify(app, unpack, stage, reference):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in folders.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='counterweight-low-ripple-', dir=stage) as temp:
        work = Path(temp)
        app_hash = sha(app)
        project = work / TITLE
        run([app, '--create-demo', project, '--counterweight-low-ripple'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks = channels(scene)
        old, still = versions(project, scene)
        score = score_proof(project, scene, load(old), tracks)
        midi = check_midi(project, scene, app, work)
        previews, effects, history_pcm = comparisons(app, reference, project, main, old, still, tracks, work)

        wav = work / 'Master.wav'
        stereo = work / 'Stereo.json'
        run([app, '--render-project', main, '--output', wav, '--stereo-report', stereo])
        fmt, levels, stereo_data = riff(wav), measured(wav), load(stereo)
        frames = round(416 * 60 * RATE / BPM) + round(2.7 * RATE)
        require((fmt['format'], fmt['channels'], fmt['rate'], fmt['bits'], fmt['frames']) ==
                (1, 2, RATE, 24, frames), 'Counterweight changed its full-song delivery format')
        sections = {name: measured(wav, beat * 60 / BPM, length * 60 / BPM)
                    for name, beat, length in (('Gravity', 40, 32), ('Suspended', 212, 32),
                                                ('Windup', 264, 24), ('Counterweight', 288, 32))}
        require(-17 < levels['integratedLUFS'] < -9 and levels['truePeakDBTP'] <= -.65 and
                stereo_data['bassUnder120Hz']['monoLossDb'] < .26 and
                sections['Counterweight']['rmsDBFS'] > sections['Suspended']['rmsDBFS'] + 5,
                f'The master lost headroom, centered bass, or the breakdown contrast: {levels}, {sections}')
        master_pcm = pcm_hash(wav, fmt)
        mp3 = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', wav, '-c:a', 'libmp3lame',
             '-b:a', '320k', '-metadata', f'title={TITLE}', mp3])
        require(measured(mp3)['truePeakDBTP'] < 0, 'The encoded master clips')
        wav.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Working extract'
        run([unpack, 'extract', package, restored])
        restored_main = restored / 'Session.undercut'
        restored_history = versions(restored, load(restored_main))
        history = {}
        for label, before, restored_version, digest in zip(('original', 'orbitParked'), (old, still),
                                                           restored_history, history_pcm):
            require(sha(restored_version) == sha(before), f'The portable {label} version changed')
            with renderable_revision(restored, restored_version) as revision:
                render(app, revision, wav)
                require(pcm_hash(wav, riff(wav)) == digest, f'Moving the package changed the {label} drop')
            wav.unlink()
            history[label] = {'relativePath': before.relative_to(project).as_posix(),
                              'sha256': sha(before), 'dropPCM': digest}
        run([app, '--render-project', restored_main, '--output', wav])
        require(pcm_hash(wav, riff(wav)) == master_pcm and sha(app) == app_hash,
                'Portable restore or the application changed the master')
        wav.unlink()

        receipt = work / f'{TITLE} qualification.json'
        media = [mp3, *previews]
        write(receipt, {'appSHA256': app_hash, 'packageSHA256': sha(package), 'frames': frames,
                        'dropFrames': FRAMES, 'master': levels, 'masterStereo': stereo_data, 'masterPCM': master_pcm,
                        'sections': sections, 'identicalPortableRecall': True,
                        'identicalPublishedOriginalDrop': reference is not None, 'history': history,
                        'score': score, 'midi': midi, 'effects': effects,
                        'listeningSHA256': {path.name: sha(path) for path in media}})
        outputs = [(path, folders['Listening examples'] / path.name) for path in media]
        outputs += [(package, folders['Example Projects'] / package.name),
                    (receipt, folders['Qualification'] / receipt.name)]
        require(not any(destination.exists() for _, destination in outputs), 'Choose new Counterweight outputs')
        for path, destination in outputs:
            path.rename(destination)
    print(f'Passed {frames:,} Counterweight master frames, original performance and kit, low saw groove, '
          'Halo motion, matched comparisons and three identical portable recalls.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    parser.add_argument('--original', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve(),
            args.original.resolve() if args.original else None)
