#!/usr/bin/env python3
"""Render Slip Angle and verify the editable saw, throws and stereo transient treatment."""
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


TITLE = 'Slip Angle'
BPM = 127
RATE = 48000
LOOP = (128, 160)
TAIL = 2.45
FRAMES = round(LOOP[1] * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)
CLOSED = 'Corner saw held closed.undercut'
MIRROR = 'Wing mirrors start on the opposite side.undercut'
LINKED = 'Skid shells fully linked.undercut'


def score_and_channels(project, scene):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 64, BPM, *LOOP), 'The drop markers or its musical form changed')
    tracks = {track['name']: (index + 1, track) for index, track in enumerate(scene['tracks'])}
    kick, floor, saw, conga, bus, echo, shell = [tracks[key][1] for key in
        ('Heel kick', 'D floor', 'Corner saw', 'Inside drum', 'Traction bus', 'Wing mirrors', 'Skid shells')]
    off_grid = sum(.012 < abs(at - round(at * 4) / 4) < .124 for at, _ in notes(floor))
    require(len(kick['clips']) >= 220 and off_grid >= 166 and len(conga['clips']) > 180 and
            kick['pan'] == floor['pan'] == 0 and floor['outputId'] == saw['outputId'] == bus['id'] and
            all(strip['inserts'][0]['sidechainTrackId'] == kick['id'] for strip in (bus, echo)),
            'The center, independent bass performance or syncopated drums are missing')
    require(len(list((project / 'Sources/Audio/Slip Angle kit').glob('*.wav'))) == 6,
            'The original six percussion sources are missing')
    lanes = {lane['parameterId']: lane['points'] for lane in saw['parameterLanes']}
    require(all(max(point['value'] for point in lanes[name]) > .9
                for name in ('rippleSaw', 'layerBFilterPoleMorph')), 'The two independent saw envelopes are missing')
    send = next(send for send in shell['sends'] if send['targetId'] == echo['id'])
    starts = []
    for bar in range(32, 40):
        launch = 4 * bar + 2.719
        positions = [p['value'] for p in send['balanceAutomation'] if launch - .04 <= p['beat'] <= launch + .24]
        levels = [p['value'] for p in send['automation'] if launch - .04 <= p['beat'] <= launch + .24]
        require(max(levels, default=0) >= .6 and any(abs(v - .5) >= .45 for v in positions),
                'A thrown shell lost its level or stereo entry')
        starts.append(max(positions, key=lambda value: abs(value - .5)) < .5)
    require(all(a != b for a, b in zip(starts, starts[1:])), 'The written stereo entry did not alternate')
    return tracks, starts, {'kickHits': len(kick['clips']), 'insideDrumHits': len(conga['clips']),
                            'offGridBassNotes': off_grid, 'chapters': guide(project, scene)}


def crest_settings(project, crest):
    require(crest['identifier'] == 'transient' and not crest['bypass'], 'Select the active Crest on Skid shells')
    states = [slot_state({**crest, 'state': crest[key]}, project) for key in ('settingsA', 'state')]
    controls = []
    for state in states:
        magic, length = unpack_from('<II', state)
        require(magic == 0x21324356 and length + 9 == len(state), 'The saved effect state is malformed')
        xml = ET.fromstring(state[8:8 + length])
        controls.append({param.attrib['id']: float(param.attrib['value']) for param in xml.findall('PARAM')})
    a, b = (values.pop('stereoLink') for values in controls)
    require(abs(a - 100) < .001 and abs(b - 12) < .001 and controls[0] == controls[1],
            'The saved comparison must change only the transient stereo link')
    return {'device': 'Skid shells / Crest Transient', 'stereoLinkA': a, 'stereoLinkB': b,
            'settingsASHA256': sha256(states[0]).hexdigest(), 'activeSHA256': sha256(states[1]).hexdigest()}


def alternate_sessions(project, scene, tracks):
    closed, mirror, linked = (deepcopy(scene) for _ in range(3))
    saw = closed['tracks'][tracks['Corner saw'][0] - 1]
    saw['parameterLanes'] = [lane for lane in saw['parameterLanes']
                             if lane['parameterId'] not in ('rippleSaw', 'layerBFilterPoleMorph')]
    shell = mirror['tracks'][tracks['Skid shells'][0] - 1]
    send = next(send for send in shell['sends'] if send['targetId'] == tracks['Wing mirrors'][1]['id'])
    for point in send['balanceAutomation']:
        point['value'] = 1 - point['value']
        if point.get('incomingValue', -1.) >= 0:
            point['incomingValue'] = 1 - point['incomingValue']
    crest = linked['tracks'][tracks['Skid shells'][0] - 1]['inserts'][0]
    crest['state'], crest['settingsA'] = crest['settingsA'], crest['state']
    for filename, version in ((CLOSED, closed), (MIRROR, mirror), (LINKED, linked)):
        write(project / filename, version)


def energy_at(stereo, beat, duration):
    begin = round((beat - LOOP[0]) * RATE * 60 / BPM)
    end = begin + round(duration * RATE * 60 / BPM)
    return [sum(sample * sample for sample in stereo[2 * begin + ch:2 * end:2]) for ch in range(2)]


def echo_attacks(before, after, starts):
    times = [ms * .001 * BPM / 60 for ms in (104, 158)]
    attacks = []
    for bar, left in zip(range(32, 40), starts):
        beat = 4 * bar + 2.719
        first, second = (0, 1) if left else (1, 0)
        direct = energy_at(after, beat + times[first] + .013, .089)
        mirrored = energy_at(before, beat + times[second] + .013, .089)
        reply = energy_at(after, beat + sum(times) + .013, .089)
        require(direct[first] > max(.0001, 8 * direct[second]) and
                mirrored[second] > max(.0001, 8 * mirrored[first]) and reply[second] > max(.0001, 2.7 * reply[first]),
                f'The mirrors did not trade both sides for bar {bar + 1} ({direct}, {mirrored}, {reply})')
        attacks.append({'firstSide': 'left' if left else 'right', 'firstPower': direct,
                        'mirroredFirstPower': mirrored, 'replyPower': reply})
    return attacks


def comparisons(app, main, tracks, starts, scratch):
    a, b = scratch / 'Before.wav', scratch / 'After.wav'
    media, effects = [], {}
    cases = ((CLOSED, 'Corner saw', 'Saw opening', .035),
             (MIRROR, 'Wing mirrors', 'Alternating throws', .2),
             (LINKED, 'Skid shells', 'Stereo transient link', .0015))
    for alternate, strip, name, minimum in cases:
        render(app, main.parent / alternate, a, tracks[strip][0])
        render(app, main, b, tracks[strip][0])
        x, y = (wav_samples(file, riff(file)) for file in (a, b))
        require(len(x) == len(y) == 2 * FRAMES, f'{name} shifted loop timing')
        energy = sum(v * v for v in y)
        require(energy > .001, f'{name} removed its input')
        difference = sum((before - after) ** 2 for before, after in zip(x, y)) / energy
        require(difference > minimum, f'{name} did not separate ({difference:.7f})')
        proof = {'relativeDifference': difference, 'frames': FRAMES, 'afterPCM': pcm_hash(b, riff(b))}
        if alternate == MIRROR:
            proof['firstSpeakers'] = echo_attacks(x, y, starts)
        if alternate == LINKED:
            total_x = [sum(v * v for v in x[ch::2]) for ch in (0, 1)]
            total_y = [sum(v * v for v in y[ch::2]) for ch in (0, 1)]
            proof.update({'linkedSidePower': total_x, 'independentSidePower': total_y})
        loudness = [measured(file) for file in (a, b)]
        gain = loudness[0]['integratedLUFS'] - loudness[1]['integratedLUFS']
        level = min(10., 10. - gain, -2. - loudness[0]['truePeakDBTP'], -2. - loudness[1]['truePeakDBTP'] - gain)
        output = scratch / f'{TITLE} - {name} A-B.mp3'
        pair(a, b, output, FRAMES / RATE, level, level + gain)
        proof['levelMatchDB'] = gain
        effects[name] = proof
        media.append(output)
        a.unlink()
        b.unlink()
    render(app, main, b, tracks['D floor'][0])
    digest = pcm_hash(b, riff(b))
    require(measured(b)['rmsDBFS'] > -58., 'The independent sub is inaudible')
    for alternate in (CLOSED, LINKED):
        render(app, main.parent / alternate, a, tracks['D floor'][0])
        require(digest == pcm_hash(a, riff(a)), 'The comparison changed the independent D floor')
        a.unlink()
    b.unlink()
    return media, effects


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in folders.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='slip-angle-', dir=stage) as directory:
        work = Path(directory)
        project = work / TITLE
        run([app, '--create-demo', project, '--slip-angle'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks, starts, score = score_and_channels(project, scene)
        require(scene['version'] == 21, 'The stored Crest pair did not select session version 21')
        states = crest_settings(project, tracks['Skid shells'][1]['inserts'][0])
        midi = check_midi(project, scene, app, work)
        alternate_sessions(project, scene, tracks)
        media, effects = comparisons(app, main, tracks, starts, work)
        master, report = work / 'Master.wav', work / 'Stereo.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', report])
        fmt, stereo = riff(master), load(report)
        frames = round(256 * 60 * RATE / BPM) + round(TAIL * RATE)
        require((fmt['format'], fmt['frames'], fmt['channels'], fmt['rate'], fmt['bits']) ==
                (1, frames, 2, RATE, 24), 'The full master changed its length or format')
        levels, pcm = measured(master), pcm_hash(master, fmt)
        gap, drop = (measured(master, beat * 60 / BPM, length * 60 / BPM) for beat, length in ((112, 12), (128, 32)))
        require(-17.5 < levels['integratedLUFS'] < -9. and levels['truePeakDBTP'] <= -.7 and
                stereo['bassUnder120Hz']['monoLossDb'] < .25 and drop['rmsDBFS'] > gap['rmsDBFS'] + 6.,
                f'Slip Angle lost its headroom, mono anchor or musical contrast ({levels}, {gap}, {drop})')
        full = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame',
             '-b:a', '320k', '-metadata', f'title={TITLE}', full])
        require(measured(full)['truePeakDBTP'] < 0., 'The encoded master clips')
        media.append(full)
        master.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Restored'
        run([unpack, 'extract', package, restored])
        require(all((restored / name).is_file() for name in (CLOSED, MIRROR, LINKED)), 'The alternate mixes did not transfer')
        recalled = load(restored / main.name)
        crest = recalled['tracks'][tracks['Skid shells'][0] - 1]['inserts'][0]
        require(recalled['version'] == 21 and crest_settings(restored, crest) == states,
                'Working extraction changed the stored Crest comparison')
        run([app, '--render-project', restored / main.name, '--output', master])
        require(pcm == pcm_hash(master, riff(master)), 'Working extraction changed the musical master')
        proof = work / f'{TITLE} qualification.json'
        write(proof, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'masterPCM': pcm, 'frames': frames,
                      'master': levels, 'masterStereo': stereo, 'sections': {'Break': gap, 'Drop': drop},
                      'floorPCMUnchanged': True, 'identicalPortableRecall': True, 'effects': effects,
                      'settingsAB': states, 'score': score, 'midi': midi,
                      'listeningSHA256': {file.name: sha(file) for file in media}})
        outputs = [(file, folders['Listening examples'] / file.name) for file in media]
        outputs += [(package, folders['Example Projects'] / package.name),
                    (proof, folders['Qualification'] / proof.name)]
        require(not any(path.exists() for _, path in outputs), 'Choose new Slip Angle outputs')
        for file, path in outputs:
            file.rename(path)
    print(f'Passed the {frames:,}-frame Slip Angle master, saw opening, alternating mirrors, Crest and portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('stage', type=Path)
    opts = cli.parse_args()
    qualify(opts.app.resolve(), opts.unpack.resolve(), opts.stage.resolve())
