#!/usr/bin/env python3
"""Check Soft Relay's full master, three-bar performance, texture macro and alternating stereo clocks."""
import argparse
from copy import deepcopy
from pathlib import Path
from struct import unpack_from
from tempfile import TemporaryDirectory
import xml.etree.ElementTree as ET

from originals import notes
from slip_angle_width import renderable_revision
from swing_edit import render, wav_samples
from turnaround import pair
from verify import check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, slot_state, write


TITLE = 'Soft Relay'
BPM = 130
RATE = 48000
LOOP = (144, 176)
FRAMES = round(LOOP[1] * 60 * RATE / BPM) - round(LOOP[0] * 60 * RATE / BPM)
MIRRORED = 'Crossed clocks start on the opposite side.undercut'


def clocks(tracks):
    gates = tracks['Gate ticks'][1]
    echo = tracks['Crossed clocks'][1]
    route = next(send for send in gates['sends'] if send['targetId'] == echo['id'])
    hits = [clip['beat'] for clip in gates['clips'] if LOOP[0] <= clip['beat'] < LOOP[1]]
    sides = []
    for beat in hits:
        balance = [p['value'] for p in route['balanceAutomation'] if beat - .032 <= p['beat'] <= beat + .24]
        gain = [p['value'] for p in route['automation'] if beat - .032 <= p['beat'] <= beat + .24]
        start = max(balance, key=lambda value: abs(value - .5), default=.5)
        require(max(gain, default=0) >= .7 and abs(start - .5) > .45,
                'An authored gate tick lost its throw gain or starting side')
        sides.append(start < .5)
    require(len(hits) == 8 and all(a != b for a, b in zip(sides, sides[1:])),
            'The eight drop throws must alternate stereo entry')
    return route, list(zip(hits, sides))


def score(project, scene):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 80, BPM, *LOOP), 'Soft Relay lost its tempo or drop markers')
    tracks = {strip['name']: (index + 1, strip) for index, strip in enumerate(scene['tracks'])}
    kick, floor, hook, wood, bass_bus, space = (tracks[name][1] for name in
        ('Rubber foot', 'E-flat floor', 'Relay teeth', 'Wood pocket', 'Drive bus', 'Blue chamber'))
    off_grid = sum(.013 < abs(at - round(at * 4) / 4) for at, _ in notes(floor))
    groove = sum(.015 < abs(clip['beat'] - round(clip['beat'] * 4) / 4) for clip in wood['clips'])
    require(kick['pan'] == floor['pan'] == 0 and floor['outputId'] == hook['outputId'] == bass_bus['id'] and
            bass_bus['inserts'][0]['sidechainTrackId'] == space['inserts'][0]['sidechainTrackId'] == kick['id'] and
            len(kick['clips']) >= 275 and off_grid >= 185 and groove >= 180,
            'The centered low end or the microtimed percussion/pocket is missing')
    kit = project / 'Sources/Audio/Soft Relay kit'
    require(len(list(kit.glob('*.wav'))) == 6, 'The original percussion kit is missing')
    phrase = [[(round(at - (LOOP[0] + 4 * bar), 3), note['pitch'])
               for at, note in notes(hook) if LOOP[0] + 4 * bar <= at < LOOP[0] + 4 * (bar + 1)]
              for bar in range(8)]
    require(len({tuple(bar) for bar in phrase}) == 3 and phrase[:5] == phrase[3:],
            'The three-bar answer no longer wraps across the four-bar pulse')
    lanes = {lane['parameterId']: lane for lane in hook['parameterLanes']}
    require(all(lanes[name]['enabled'] for name in ('rippleSaw', 'macro1')) and
            max(p['value'] for p in lanes['macro1']['points'] if LOOP[0] <= p['beat'] < LOOP[1]) >= .95,
            'The rise must automate Ripple Saw independently from the texture Macro')
    state = slot_state(hook['instrumentPlugin'], project)
    magic, count = unpack_from('<II', state)
    require(magic == 0x21324356 and len(state) >= count + 8, 'Vector state header is invalid')
    parameters = {item.attrib['id']: float(item.attrib['value'])
                  for item in ET.fromstring(state[8:8 + count]).findall('PARAM')}
    patch_map = {f'route{slot}{parameter}': value for slot, target, depth in ((1, 1, 78), (2, 2, 72))
                 for parameter, value in (('MacroSource', 1), ('TextureTarget', target), ('Depth', depth))}
    require(all(abs(parameters.get(parameter, -999) - value) < .001 for parameter, value in patch_map.items()),
            'Macro 1 lost its oscillator level or stereo destination')
    return tracks, {'kickHits': len(kick['clips']), 'offGridBassNotes': off_grid, 'offGridWoodHits': groove,
                    'phrase': phrase[:3], 'macroRoutes': patch_map, 'chapters': guide(project, scene)}


def prior(project, current):
    versions = list((project / 'Versions/Session.undercut saves').glob('*.undercutversion'))
    require(len(versions) == 1 and 'Before opening the relay' in versions[0].stem,
            'The named Previous saves comparison is missing')
    original = deepcopy(current)
    hook = next(track for track in original['tracks'] if track['name'] == 'Relay teeth')
    hook['parameterLanes'] = [lane for lane in hook['parameterLanes'] if lane['parameterId'] != 'macro1']
    require(original == load(versions[0]), 'The earlier save changed the arrangement, devices or other automation')
    return versions[0]


def band(at, end):
    return (round((point - LOOP[0]) * 60 * RATE / BPM) for point in (at, end))


def stereo_energy(samples, begin, end):
    middle = sides = 0.
    for left, right in zip(samples[2 * begin:2 * end:2], samples[2 * begin + 1:2 * end:2]):
        middle += (left + right) ** 2
        sides += (left - right) ** 2
    require(middle > .001, 'The lead lost its mid signal')
    return sides / middle


def matched(a, b, output):
    readings = [measured(path) for path in (a, b)]
    target = min(row['integratedLUFS'] for row in readings)
    gains = [target - row['integratedLUFS'] for row in readings]
    safe = min(9., -2. - max(row['truePeakDBTP'] + gain for row, gain in zip(readings, gains)))
    pair(a, b, output, FRAMES / RATE, gains[0] + safe, gains[1] + safe)
    return gains


def energy_at(samples, beat, length):
    begin, end = band(beat, beat + length)
    return [sum(sample * sample for sample in samples[2 * begin + side:2 * end:2]) for side in range(2)]


def echo_envelope(current, opposite, entries):
    periods = (1. / 3., .75)
    measured_entries = []
    for position, left in entries:
        first, other = (0, 1) if left else (1, 0)
        current_first = energy_at(current, position + periods[first] + .014, .083)
        mirror_first = energy_at(opposite, position + periods[other] + .014, .083)
        answer = energy_at(current, position + sum(periods) + .014, .083)
        require(current_first[first] > max(.001, 5 * current_first[other]) and
                mirror_first[other] > max(.001, 5 * mirror_first[first]) and
                answer[other] > max(.00005, 2.1 * answer[first]),
                f'The return lost a timed opposite-speaker reply at beat {position:.3f}: '
                f'{current_first}, {mirror_first}, {answer}')
        measured_entries.append({'beat': position, 'speaker': 'left' if left else 'right',
                                 'firstEnergy': current_first, 'mirroredFirstEnergy': mirror_first,
                                 'replyEnergy': answer})
    return measured_entries


def compare(app, main, earlier, mirror, tracks, entries, scratch):
    a, b = scratch / 'A.wav', scratch / 'B.wav'
    lead_path, clock_path = (scratch / f'{TITLE} - {title} A-B.mp3'
                             for title in ('Vector texture', 'Crossed clocks'))
    effects = {}
    for original, name, index, preview in ((earlier, 'Vector texture macro', tracks['Relay teeth'][0], lead_path),
                                           (mirror, 'Alternating stereo clocks', tracks['Crossed clocks'][0],
                                            clock_path)):
        render(app, original, a, index)
        render(app, main, b, index)
        pcm = [wav_samples(path, riff(path)) for path in (a, b)]
        require(all(len(samples) == FRAMES * 2 for samples in pcm), f'{name} changed loop duration')
        before, current = pcm
        energy = sum(x * x for x in current)
        require(energy > .01, f'{name} has no audible signal')
        separation = sum((x - y) ** 2 for x, y in zip(before, current)) / energy
        details = {'relativeDifference': separation, 'afterPCM': pcm_hash(b, riff(b))}
        if index == tracks['Relay teeth'][0]:
            begin, end = band(158., 175.9)
            old_width, new_width = (stereo_energy(samples, begin, end) for samples in pcm)
            require(separation > .014 and new_width > old_width * 1.16,
                    f'The new macro did not open an audible stereo layer ({separation:.5f}, '
                    f'{old_width:.6f}, {new_width:.6f})')
            details['oldSideToMid'], details['newSideToMid'] = old_width, new_width
        else:
            require(separation > .15, 'The two timing routes do not separate')
            details['timedReplies'] = echo_envelope(current, before, entries)
        details['listeningAdjustmentDB'] = matched(a, b, preview)
        effects[name] = details
        a.unlink()
        b.unlink()
    for manifest, output in ((earlier, a), (main, b)):
        render(app, manifest, output, tracks['E-flat floor'][0])
    digest = pcm_hash(b, riff(b))
    require(digest == pcm_hash(a, riff(a)) and measured(b)['rmsDBFS'] > -62.,
            'The macro changed or removed the separate low bass')
    a.unlink()
    b.unlink()
    return [lead_path, clock_path], effects, digest


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in folders.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='soft-relay-', dir=stage) as temporary:
        scratch = Path(temporary)
        project = scratch / TITLE
        run([app, '--create-demo', project, '--soft-relay'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks, authored = score(project, scene)
        midi = check_midi(project, scene, app, scratch)
        historical = prior(project, scene)
        mirrored = deepcopy(scene)
        mirror_tracks = {track['name']: (index + 1, track) for index, track in enumerate(mirrored['tracks'])}
        route, hits = clocks(mirror_tracks)
        for point in route['balanceAutomation']:
            point['value'] = 1. - point['value']
            if point.get('incomingValue', -1.) >= 0.:
                point['incomingValue'] = 1. - point['incomingValue']
        mirror = project / MIRRORED
        write(mirror, mirrored)
        with renderable_revision(project, historical) as earlier:
            previews, effects, floor = compare(app, main, earlier, mirror, tracks, hits, scratch)
            prior_wave = scratch / 'Saved drop.wav'
            render(app, earlier, prior_wave)
            history_pcm = pcm_hash(prior_wave, riff(prior_wave))
            prior_wave.unlink()
        master, stereo = scratch / 'Master.wav', scratch / 'Stereo.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', stereo])
        layout = riff(master)
        frames = round(320 * 60 * RATE / BPM) + round(2.65 * RATE)
        require((layout['format'], layout['bits'], layout['frames'], layout['rate'], layout['channels']) ==
                (1, 24, frames, RATE, 2), 'The 80-bar master changed length or delivery format')
        levels, stereo_stats = measured(master), load(stereo)
        section = {name: measured(master, start * 60 / BPM, duration * 60 / BPM)
                   for name, start, duration in (('Intro', 0, 24), ('Bridge', 114, 22), ('Drop', 144, 32),
                                                 ('Mix out', 296, 24))}
        require(-18. < levels['integratedLUFS'] < -9. and levels['truePeakDBTP'] <= -.7 and
                stereo_stats['bassUnder120Hz']['monoLossDb'] < .30 and
                section['Drop']['rmsDBFS'] > section['Bridge']['rmsDBFS'] + 5.,
                f'The master lost its headroom, low center or break impact ({levels}, {section})')
        digest = pcm_hash(master, layout)
        listening = scratch / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame',
             '-b:a', '320k', '-metadata', f'title={TITLE}', listening])
        require(measured(listening)['truePeakDBTP'] < 0., 'The encoded master has intersample clipping')
        master.unlink()

        package = scratch / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        extracted = scratch / 'Restored'
        run([unpack, 'extract', package, extracted])
        require(sha(extracted / MIRRORED) == sha(mirror), 'The alternate stereo route did not transfer')
        restored = extracted / main.name
        old = prior(extracted, load(restored))
        require(sha(old) == sha(historical), 'Working extraction changed the earlier mix')
        with renderable_revision(extracted, old) as earlier:
            recalled_drop = scratch / 'Restored saved drop.wav'
            render(app, earlier, recalled_drop)
            require(pcm_hash(recalled_drop, riff(recalled_drop)) == history_pcm,
                    'The extracted earlier mix changed the captured drop')
            recalled_drop.unlink()
        run([app, '--render-project', restored, '--output', master])
        require(pcm_hash(master, riff(master)) == digest, 'Working extraction changed the full musical master')
        master.unlink()
        media = [listening, *previews]
        proof = scratch / f'{TITLE} qualification.json'
        write(proof, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'frames': frames,
                      'master': levels, 'masterPCM': digest, 'masterStereo': stereo_stats, 'sections': section,
                      'identicalPortableRecall': True, 'floorPCMUnchanged': True, 'floorPCM': floor,
                      'effects': effects, 'score': authored, 'midi': midi,
                      'history': {'relativePath': historical.relative_to(project).as_posix(), 'sha256': sha(historical),
                                  'dropPCM': history_pcm, 'identicalPortableRecall': True},
                      'listeningSHA256': {path.name: sha(path) for path in media}})
        outputs = [(file, folders['Listening examples'] / file.name) for file in media]
        outputs += [(package, folders['Example Projects'] / package.name),
                    (proof, folders['Qualification'] / proof.name)]
        require(not any(path.exists() for _, path in outputs), 'Choose new Soft Relay outputs')
        for file, target in outputs:
            file.rename(target)
    print(f'Passed {frames:,} Soft Relay master frames, the three-bar performance, Vector texture, '
          'eight stereo replies, and full and previous-save portable recall.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
