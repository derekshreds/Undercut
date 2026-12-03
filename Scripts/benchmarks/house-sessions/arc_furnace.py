#!/usr/bin/env python3
"""Render and qualify the editable Arc Furnace masters and alternate mixes."""
import argparse
from copy import deepcopy
from hashlib import sha256
from pathlib import Path
from struct import unpack_from
from tempfile import TemporaryDirectory
import xml.etree.ElementTree as ET

from originals import notes
from swing_edit import render, wav_samples
from turnaround import pair
from verify import check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, slot_state, write


TITLE = 'Arc Furnace'
BPM = 126
RATE = 48000
LOOP = (128, 160)
TAIL = 2.6
FRAMES = round(LOOP[1] * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)
CLOSED = 'Arc saw held closed.undercut'
MIRROR = 'Split rail starts on the opposite side.undercut'
FLAT = 'Hot rail drive focus at zero.undercut'


def tracks_and_score(project, scene):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 64, BPM, *LOOP), 'Arc Furnace lost the drop markers or its musical form')
    tracks = {track['name']: (index + 1, track) for index, track in enumerate(scene['tracks'])}
    kick, floor, saw, induction, relay, echo, chamber, rail = [
        tracks[name][1] for name in ('Chamber kick', 'F-sharp foot', 'Arc saw', 'Induction bus',
                                     'Relay strokes', 'Split rail', 'Fume chamber', 'Hot rail')]
    off_grid = sum(.012 < abs(at - round(at * 4) / 4) < .124 for at, _ in notes(floor))
    require(len(kick['clips']) >= 220 and off_grid >= 164 and kick['pan'] == floor['pan'] == 0 and
            saw['outputId'] == floor['outputId'] == induction['id'] and
            all(strip['inserts'][0]['sidechainTrackId'] == kick['id'] for strip in (induction, echo, chamber)),
            'The rolling bass, centered kick or independent key routing is missing')
    require(len(list((project / 'Sources/Audio/Furnace kit').glob('*.wav'))) == 6,
            'The original drum and relay sources are missing')
    require(rail['inserts'][1]['identifier'] == 'saturator' and
            any(send['targetId'] == rail['id'] and send['gain'] > .5 for send in relay['sends']),
            'The relay no longer feeds the separately saturated short return')
    newest = {lane['parameterId']: lane['points'] for lane in saw['parameterLanes']}
    require(all(max(point['value'] for point in newest[name]) > .9
                for name in ('rippleSaw', 'layerBFilterPoleMorph')),
            'The wide saw shape or slope envelope is missing')
    send = next(send for send in relay['sends'] if send['targetId'] == echo['id'])
    first_sides = []
    for bar in range(32, 40):
        launch = 4 * bar + 2.903
        levels = [point['value'] for point in send['automation'] if launch - .045 <= point['beat'] < launch + .24]
        positions = [point['value'] for point in send['balanceAutomation'] if launch - .045 <= point['beat'] < launch + .24]
        require(max(levels, default=0.) > .6 and any(abs(side - .5) > .44 for side in positions),
                'A thrown relay stroke lost its level or written entry channel')
        first_sides.append(max(positions, key=lambda side: abs(side - .5)) < .5)
    require(all(a != b for a, b in zip(first_sides, first_sides[1:])), 'The rail throws no longer alternate')
    return tracks, first_sides, {'kickHits': len(kick['clips']), 'offGridBassNotes': off_grid,
                                 'chapters': guide(project, scene)}


def alloy_settings(project, alloy):
    variants = [slot_state({**alloy, 'state': alloy[key]}, project) for key in ('settingsA', 'state')]
    controls = []
    for state in variants:
        magic, length = unpack_from('<II', state)
        require(magic == 0x21324356 and length + 9 == len(state), 'The saved effect state is malformed')
        root = ET.fromstring(state[8:8 + length])
        controls.append({param.attrib['id']: float(param.attrib['value']) for param in root.findall('PARAM')})
    a, b = (values.pop('driveFocus') for values in controls)
    require(controls[0] == controls[1] and abs(a) < .001 and abs(b - 9.) < .001,
            'Only drive focus should differ between the two saved Hot rail settings')
    return {'device': 'Hot rail / Alloy Saturator', 'focusA': a, 'focusB': b,
            'settingsASHA256': sha256(variants[0]).hexdigest(), 'activeSHA256': sha256(variants[1]).hexdigest()}


def alternates(project, scene, tracks):
    closed, mirror, flat = (deepcopy(scene) for _ in range(3))
    saw = closed['tracks'][tracks['Arc saw'][0] - 1]
    saw['parameterLanes'] = [lane for lane in saw['parameterLanes']
                             if lane['parameterId'] not in ('rippleSaw', 'layerBFilterPoleMorph')]
    relay = mirror['tracks'][tracks['Relay strokes'][0] - 1]
    send = next(send for send in relay['sends'] if send['targetId'] == tracks['Split rail'][1]['id'])
    for point in send['balanceAutomation']:
        point['value'] = 1. - point['value']
        if point.get('incomingValue', -1.) >= 0.:
            point['incomingValue'] = 1. - point['incomingValue']
    alloy = flat['tracks'][tracks['Hot rail'][0] - 1]['inserts'][1]
    alloy['state'], alloy['settingsA'] = alloy['settingsA'], alloy['state']
    for name, version in ((CLOSED, closed), (MIRROR, mirror), (FLAT, flat)):
        write(project / name, version)


def energy_at(stereo, beat, duration):
    begin = round((beat - LOOP[0]) * RATE * 60 / BPM)
    end = begin + round(duration * RATE * 60 / BPM)
    return [sum(sample * sample for sample in stereo[2 * begin + ch:2 * end:2]) for ch in range(2)]


def verify_echo(before, after, first_sides):
    lag = [ms * .001 * BPM / 60 for ms in (112, 169)]
    audible = []
    for bar, left in zip(range(32, 40), first_sides):
        start = 4 * bar + 2.903
        first, second = (0, 1) if left else (1, 0)
        direct = energy_at(after, start + lag[first] + .018, .080)
        mirrored = energy_at(before, start + lag[second] + .018, .080)
        reply = energy_at(after, start + sum(lag) + .018, .080)
        require(direct[first] > max(.0001, 9 * direct[second]) and
                mirrored[second] > max(.0001, 9 * mirrored[first]) and reply[second] > max(.0001, 3 * reply[first]),
                f'Both clocked speakers did not answer correctly in bar {bar + 1}')
        audible.append({'firstSide': 'left' if left else 'right', 'firstPower': direct,
                        'mirroredFirstPower': mirrored, 'replyPower': reply})
    return audible


def auditions(app, main, tracks, first_sides, scratch):
    a, b = scratch / 'Before.wav', scratch / 'After.wav'
    previews, effects = [], {}
    for alternate, strip, label, minimum in ((CLOSED, 'Arc saw', 'Saw opening', .035),
                      (MIRROR, 'Split rail', 'Alternating throws', .2),
                      (FLAT, 'Hot rail', 'Focused saturation', .0015)):
        render(app, main.parent / alternate, a, tracks[strip][0])
        render(app, main, b, tracks[strip][0])
        before, after = (wav_samples(file, riff(file)) for file in (a, b))
        require(len(before) == len(after) == 2 * FRAMES, f'{label} shifted position or length')
        power = sum(y * y for y in after)
        require(power > .001, f'{label} removed its feed')
        relative = sum((x - y) ** 2 for x, y in zip(before, after)) / power
        require(relative > minimum, f'{label} did not read clearly ({relative:.6f})')
        proof = {'relativeDifference': relative, 'frames': FRAMES, 'afterPCM': pcm_hash(b, riff(b))}
        if alternate == MIRROR:
            proof['firstSpeakers'] = verify_echo(before, after, first_sides)
        levels = [measured(file) for file in (a, b)]
        if alternate == FLAT:
            proof['peakBefore'] = levels[0]['truePeakDBTP']
            proof['peakAfter'] = levels[1]['truePeakDBTP']
            require(max(proof['peakBefore'], proof['peakAfter']) < 0., 'The focused relay return clips')
        out = scratch / f'{TITLE} - {label} A-B.mp3'
        match = levels[0]['integratedLUFS'] - levels[1]['integratedLUFS']
        scale = min(10., 10. - match, -2. - levels[0]['truePeakDBTP'], -2. - levels[1]['truePeakDBTP'] - match)
        pair(a, b, out, FRAMES / RATE, scale, scale + match)
        proof['levelMatchDB'] = match
        effects[label] = proof
        previews.append(out)
        a.unlink()
        b.unlink()

    for alternate in (CLOSED, FLAT):
        render(app, main.parent / alternate, a, tracks['F-sharp foot'][0])
        render(app, main, b, tracks['F-sharp foot'][0])
        require(pcm_hash(a, riff(a)) == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -55.,
                'The synth and relay edits changed the independent bass')
        a.unlink()
        b.unlink()
    return previews, effects


def qualify(app, unpack, stage):
    shelves = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for shelf in shelves.values():
        shelf.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='arc-furnace-', dir=stage) as scratch:
        work = Path(scratch)
        project = work / TITLE
        run([app, '--create-demo', project, '--arc-furnace'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks, first_sides, score = tracks_and_score(project, scene)
        require(scene['version'] == 21, 'The device comparison did not use the supported session version')
        settings_ab = alloy_settings(project, tracks['Hot rail'][1]['inserts'][1])
        midi = check_midi(project, scene, app, work)
        alternates(project, scene, tracks)
        previews, effects = auditions(app, main, tracks, first_sides, work)

        wave, stereo = work / 'Arc.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', wave, '--stereo-report', stereo])
        audio, folding = riff(wave), load(stereo)
        frames = round(256 * 60 * RATE / BPM) + round(TAIL * RATE)
        require((audio['format'], audio['frames'], audio['channels'], audio['rate'], audio['bits']) ==
                (1, frames, 2, RATE, 24), 'The full Arc Furnace master changed its loop, tail or encoding')
        pcm, levels = pcm_hash(wave, audio), measured(wave)
        gap, drop = (measured(wave, beat * 60 / BPM, duration * 60 / BPM) for beat, duration in ((112, 12), (128, 32)))
        require(-17.5 < levels['integratedLUFS'] < -9. and levels['truePeakDBTP'] <= -.7 and
                folding['bassUnder120Hz']['monoLossDb'] < .25 and drop['rmsDBFS'] > gap['rmsDBFS'] + 6.,
                f'Arc Furnace lost its headroom, low anchor or break-to-drop contrast ({levels}, {gap}, {drop})')
        full = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-nostdin', '-i', wave, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', f'title={TITLE}', full])
        require(measured(full)['truePeakDBTP'] < 0., 'The encoded master overshot zero')
        previews.append(full)
        wave.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        recalled = work / 'Recalled'
        run([unpack, 'extract', package, recalled])
        require(all((recalled / alternate).is_file() for alternate in (CLOSED, MIRROR, FLAT)),
                'The alternate editable sessions did not transfer')
        recalled_scene = load(recalled / main.name)
        recalled_alloy = recalled_scene['tracks'][tracks['Hot rail'][0] - 1]['inserts'][1]
        require(recalled_scene['version'] == 21 and alloy_settings(recalled, recalled_alloy) == settings_ab,
                'Portable transfer changed the stored device comparison')
        run([app, '--render-project', recalled / main.name, '--output', wave])
        require(pcm_hash(wave, riff(wave)) == pcm, 'Portable recall changed the full master')
        proof = work / f'{TITLE} qualification.json'
        write(proof, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'masterPCM': pcm, 'frames': frames,
                      'master': levels, 'masterStereo': folding, 'sections': {'Break': gap, 'Drop': drop},
                      'identicalPortableRecall': True, 'floorPCMUnchanged': True, 'score': score, 'midi': midi,
                      'effects': effects, 'settingsAB': settings_ab,
                      'listeningSHA256': {file.name: sha(file) for file in previews}})
        out = [(file, shelves['Listening examples'] / file.name) for file in previews]
        out += [(package, shelves['Example Projects'] / package.name),
                (proof, shelves['Qualification'] / proof.name)]
        require(not any(target.exists() for _, target in out), 'Choose new Arc Furnace outputs')
        for source, target in out:
            source.rename(target)
    print(f'Passed the {frames:,}-frame Arc Furnace master, rolling bass, saw, alternating throws, Alloy focus and portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('stage', type=Path)
    args = cli.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
