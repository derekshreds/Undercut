#!/usr/bin/env python3
"""Verify Counterweight's manual stereo movement and RMS drum-bus comparison."""
import argparse
from copy import deepcopy
import math
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
from uuid import uuid4

from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, factory_slot, load, measured, pcm_hash, require, riff, run, sha, write

BEATS = (288, 320)
TEMPO = 126


def phrase_curve(initial):
    knots = [{'beat': 0., 'value': initial}, {'beat': 288., 'value': initial}]
    for beat in range(*BEATS):
        left = beat % 2 == 0
        knots.append({'beat': beat + .39, 'value': .17 if left else .83,
                      'curve': 'bezier', 'handle1': .11, 'handle2': .86})
        knots.append({'beat': beat + .91, 'value': .31 if left else .69,
                      'curve': 'bezier', 'handle1': .17, 'handle2': .84})
    knots.append({'beat': 320., 'value': initial})
    return knots


def curve_registers(points):
    # Session writes its float controls with the full stored precision on transfer.
    fields = {'value', 'handle1', 'handle2', 'incoming'}
    return [{key: struct.pack('<f', value) if key in fields else value for key, value in point.items()}
            for point in points]


def arrange(app, work, preset):
    project = work / 'Counterweight - Stereo desk'
    run([app, '--create-demo', project, '--counterweight'])
    static = project / 'Session.undercut'
    scene = load(static)
    require(scene['bpm'] == TEMPO and scene['bars'] == 104, 'Unexpected Counterweight arrangement')
    scene['name'] = 'Counterweight - Stereo desk'
    scene['loopStart'], scene['loopEnd'] = BEATS
    tracks = {track['name']: (i + 1, track) for i, track in enumerate(scene['tracks'])}
    hat_index, hats = tracks['Washers']
    drums_index, drums = tracks['Rhythm']
    bass_index, _ = tracks['Low end']
    comp = factory_slot(preset, 'ABCDEF019182FAEB5367487350727331', 'compressor', 'PressCompressor')
    drums['inserts'][0] = comp
    write(static, scene)

    pans = project / 'Counterweight - Pan and RMS.undercut'
    hats['panAutomation'] = phrase_curve(.5 + hats['pan'] * .5)
    scene['version'] = 19
    write(pans, scene)
    peak = project / 'Counterweight - Pan and Peak.undercut'
    peak_scene = deepcopy(scene)
    change_parameter(peak_scene['tracks'][drums_index - 1]['inserts'][0], project, 'detectorMode', 1., 0.)
    write(peak, peak_scene)

    guide = load(project / 'Guides/Production.json')
    guide['name'] = scene['name']
    write(project / 'Guides/Production.json', guide)
    guide['manifest'] = pans.name
    guide['chapters'] += [
        {'id': uuid4().hex, 'title': 'Move the Washers',
         'body': 'Alternate washer hits move left and right in the first eight bars of the drop. The kick, bass and saw keep the center. Show control opens the hand-drawn pan curve.',
         'startBeat': BEATS[0], 'endBeat': BEATS[1], 'tracks': [hats['id']], 'focusTrack': hats['id'],
         'instance': '', 'parameter': 'track:pan'},
        {'id': uuid4().hex, 'title': 'Hear the drum bus breathe',
         'body': 'Press follows average power in RMS mode. Listen to the air after the kick and clap, then switch Detector to Peak on the same passage.',
         'startBeat': BEATS[0], 'endBeat': BEATS[1], 'tracks': [drums['id']],
         'focusTrack': drums['id'], 'instance': comp['instanceId'], 'parameter': 'detectorMode'},
    ]
    write(project / 'Guides' / (pans.stem + ' - Production.json'), guide)
    return static, pans, peak, hat_index, drums_index, bass_index


def balance_direction(file):
    samples = wav_samples(file, riff(file))
    stereo_levels = []
    for beat in range(20):
        first = round((beat + .51) * 60 / TEMPO * 48000)
        end = round((beat + .62) * 60 / TEMPO * 48000)
        channel = [sum(samples[2 * at + ch] ** 2 for at in range(first, end)) for ch in (0, 1)]
        stereo_levels.append(10 * math.log10((channel[1] + 1e-18) / (channel[0] + 1e-18)))
    return stereo_levels


def compare(app, static, pans, peak, hats, drums, bass, work):
    a, b = work / 'A.wav', work / 'B.wav'
    duration = (BEATS[1] - BEATS[0]) * 60 / TEMPO
    render(app, static, a, hats)
    render(app, pans, b, hats)
    base, stepped = balance_direction(a), balance_direction(b)
    differences = [new - old for old, new in zip(base, stepped)]
    strong = sum((change < -2.5 if i % 2 == 0 else change > 2.5) for i, change in enumerate(differences))
    require(strong >= 16, f'Expected alternating left/right energy from washers: {differences}')
    a.unlink()
    b.unlink()
    render(app, static, a, bass)
    render(app, pans, b, bass)
    require(pcm_hash(a, riff(a)) == pcm_hash(b, riff(b)), 'Dry low-end group moved when editing a percussion channel')
    a.unlink()
    b.unlink()

    render(app, static, a)
    render(app, pans, b)
    panning = work / 'Counterweight - Static then moving pan.mp3'
    full_pcm = pcm_hash(b, riff(b))
    require(pcm_hash(a, riff(a)) != full_pcm, 'Pan automation did not reach the mix')
    pan_sha = pair(a, b, panning, duration)
    a.unlink()
    b.unlink()
    render(app, peak, a, drums)
    render(app, pans, b, drums)
    require(pcm_hash(a, riff(a)) != pcm_hash(b, riff(b)), 'Detector selection did not change the actual drum sound')
    detector = work / 'Counterweight - Press Peak then RMS.mp3'
    metrics = [measured(wave) for wave in (a, b)]
    target = min(item['integratedLUFS'] for item in metrics)
    offsets = [target - item['integratedLUFS'] for item in metrics]
    boost = min(5., -2. - max(item['truePeakDBTP'] + offset for item, offset in zip(metrics, offsets)))
    detector_sha = pair(a, b, detector, duration, offsets[0] + boost, offsets[1] + boost)
    a.unlink()
    b.unlink()
    return {file: digest for file, digest in ((panning, pan_sha), (detector, detector_sha))}, full_pcm, strong, metrics


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('output', type=Path)
    args = cli.parse_args()
    output = args.output.resolve()
    projects, listening, receipts = (output / name for name in ('Example Projects', 'Listening examples', 'Qualification'))
    for folder in (projects, listening, receipts):
        folder.mkdir(parents=True, exist_ok=True)
    pack = projects / 'Counterweight - Stereo desk.undercutpack'
    receipt = receipts / 'Counterweight Stereo Desk qualification.json'
    require(not pack.exists() and not receipt.exists(), 'Choose new stereo study files')
    with TemporaryDirectory(prefix='stereo-desk-', dir=output) as scratch:
        work = Path(scratch)
        preset = output / 'Factory presets/Press Compressor/06 RMS glue.vstpreset'
        static, pans, peak, hat_index, drum_index, bass_index = arrange(args.app, work, preset)
        files, pcm, strong, metrics = compare(args.app, static, pans, peak, hat_index, drum_index, bass_index, work)
        collected = work / pack.name
        run([args.app, '--pack-project', pans, '--working', '--output', collected])
        run([args.unpack, 'verify', collected])
        restored = work / 'Restored'
        run([args.unpack, 'extract', collected, restored])
        native = restored / pans.name
        require((restored / static.name).is_file() and (restored / peak.name).is_file() and
                curve_registers(load(native)['tracks'][hat_index - 1]['panAutomation']) ==
                curve_registers(load(pans)['tracks'][hat_index - 1]['panAutomation']),
                'Portable transfer lost an arrangement or its pan points')
        audio = work / 'Portable replay.wav'
        render(args.app, native, audio)
        require(pcm_hash(audio, riff(audio)) == pcm, 'Portable mix does not reproduce the movement')
        proof = work / receipt.name
        write(proof, {'appSHA256': sha(args.app), 'presetSHA256': sha(preset), 'packageSHA256': sha(collected),
                      'listeningSHA256': {file.name: digest for file, digest in files.items()},
                      'rightLeftWasherHits': strong, 'identicalBassPCM': True, 'identicalPortableMixPCM': pcm,
                      'drumBusPeakThenRMS': metrics})
        require(not any((listening / file.name).exists() for file in files), 'Choose new listening files')
        for file in files:
            file.rename(listening / file.name)
        collected.rename(pack)
        proof.rename(receipt)
    print(f'Passed stereo motion on {strong}/20 washer hits and sample-exact portable Counterweight recall.')


if __name__ == '__main__':
    main()
