#!/usr/bin/env python3
"""Produce and verify Empty Lift's stereo timing study on the native DAW."""
import argparse
from copy import deepcopy
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, load, measured, pcm_hash, require, riff, run, sha, write

TITLE = 'Empty Lift - Timing Desk'
BASE = 'Pocket before timing edits.undercut'
SAW = 'Key-tracked saw only.undercut'
PLATE = 'Clocked plate only.undercut'


def audition(a, b, output, boost_limit=10.):
    stats_a, stats_b = measured(a), measured(b)
    boost = min(boost_limit, -2. - max(stats_a['truePeakDBTP'], stats_b['truePeakDBTP']))
    info_a, info_b = riff(a), riff(b)
    require(info_a['frames'] == info_b['frames'], f'Unaligned audio in {output.stem}')
    return pair(a, b, output, info_b['frames'] / info_b['rate'], boost)


def distance(a, b):
    first, second = (wav_samples(file, riff(file)) for file in (a, b))
    energy = sum(y * y for y in second)
    require(len(first) == len(second) and energy > 1.e-6, 'Comparison lost audio or timing')
    return sum((x - y) ** 2 for x, y in zip(first, second)) / energy


def author(app, project):
    run([app, '--create-demo', project, '--empty-lift'])
    main = project / 'Session.undercut'
    scene = load(main)
    require((scene['bpm'], scene['loopStart'], scene['loopEnd']) == (132, 128, 160), 'Empty Lift timing changed')
    indices = {t['name']: i for i, t in enumerate(scene['tracks'])}
    scene['name'] = TITLE
    scene['loopEnabled'] = True
    # Keep the sub centered. Raise the fixed cutoff on both sides of the comparison so the
    # tracked layer still opens through the existing Unfold macro, even on the low bass notes.
    bass, brush, plate, levers, echoes = (indices[name] for name in
                                           ('Relay bass', 'Cable brushes', 'Concrete landing', 'Levers', 'Lever echoes'))
    change_parameter(scene['tracks'][bass]['instrumentPlugin'], project, 'layerBCutoff', 415., 610.)
    source_send = deepcopy(scene['tracks'][levers]['sends'][0])
    require(source_send['targetId'] == scene['tracks'][echoes]['id'] and len(source_send['automation']) > 40,
            'Reference stereo delay throws changed')
    source_send['targetId'] = scene['tracks'][plate]['id']
    for point in source_send['automation']:
        point['value'] *= .44
    scene['tracks'][levers]['sends'].append(source_send)
    base = project / BASE
    write(base, scene)
    tracked = deepcopy(scene)
    change_parameter(tracked['tracks'][bass]['instrumentPlugin'], project, 'layerBFilterKeyTrack', 0., 78.)
    write(project / SAW, tracked)
    clocked = deepcopy(scene)
    change_parameter(clocked['tracks'][plate]['inserts'][0], project, 'preDelaySync', 0., 3.)
    write(project / PLATE, clocked)
    change_parameter(tracked['tracks'][plate]['inserts'][0], project, 'preDelaySync', 0., 3.)
    write(main, tracked)

    work_app = [app, '--slip-audio']
    before = main
    edits = []
    for i, clip in enumerate(tracked['tracks'][brush]['clips']):
        if 128. <= clip['beat'] < 160.:
            delta = (14, 21, 11)[len(edits) % 3]
            output = project / f'.timing-{i}.undercut'
            run([*work_app, before, '--track', brush + 1, '--clip', i + 1, '--ms', delta, '--output', output])
            if before != main:
                before.unlink()
            before = output
            edits.append((i, delta))
    require(len(edits) >= 5, 'Expected repeated brush strokes through the drop')
    before.replace(main)
    final = load(main)
    source_tracks = (state['tracks'][brush] for state in (tracked, final))
    original, slipped = (track['clips'] for track in source_tracks)
    edit_map = dict(edits)
    require(len(original) == len(slipped), 'Source slip changed the number of regions')
    for i, (a, b) in enumerate(zip(original, slipped)):
        expected = {**a, 'offset': a['offset'] + edit_map.get(i, 0) / 1000.}
        require(expected.keys() == b.keys() and abs(expected['offset'] - b['offset']) < 1.e-9 and
                all(expected[key] == b[key] for key in expected if key != 'offset'),
                'Source slip edited the timeline, source identity or fades')
    invalid = project / 'Invalid slip.undercut'
    denied = subprocess.run([str(x) for x in [*work_app, main, '--track', brush + 1, '--clip', edits[0][0] + 1,
                                               '--ms', 600, '--output', invalid]], capture_output=True, text=True)
    require(denied.returncode == 1 and 'available audio' in denied.stderr and not invalid.exists(),
            'Slip beyond the recording silently published a project')
    notes = project / 'Guides/Production.json'
    guide = load(notes)
    guide['name'] = TITLE
    guide['chapters'][3]['body'] += (
        ' In the eight-bar loop, use the sibling edits to compare the tracked Relay saw and clocked plate. '
        'The cable brushes have small source slips within the same regions. The Lever echoes still trade sides.')
    write(notes, guide)
    return base, main, (bass + 1, brush + 1, plate + 1, echoes + 1), edits


def qualify(app, unpack, out):
    deliver = {name: out / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for path in deliver.values():
        path.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='empty-lift-timing-', dir=out) as temp:
        work = Path(temp)
        project = work / TITLE
        base, main, (bass, brush, plate, echoes), edits = author(app, project)
        a, b = work / 'Before.wav', work / 'After.wav'
        effects = {}
        listening = {}
        for label, alternate, stem, min_distance in (
                ('Saw key tracking', project / SAW, bass, .01),
                ('Clocked plate', project / PLATE, plate, .06),
                ('Cable brush slips', main, brush, .06),
                ('Pocket before and after', main, None, .001)):
            render(app, base, a, stem)
            render(app, alternate, b, stem)
            difference = distance(a, b)
            require(difference >= min_distance, f'{label} had insufficient audible difference ({difference:.6f})')
            effects[label] = difference
            if stem is None:
                before_pcm, after_pcm = pcm_hash(a, riff(a)), pcm_hash(b, riff(b))
                master = measured(b)
                frames = riff(b)['frames']
                require(frames == round(32 * 60 / 132 * 48000) and master['truePeakDBTP'] <= -.7,
                        f'Unexpected listening loop length or output peak ({frames}, {master})')
            if stem in (None, bass, plate):
                preview = work / f'{TITLE} - {label}.mp3'
                listening[preview.name] = audition(a, b, preview)
            a.unlink()
            b.unlink()
        echo = work / 'Alternating echo return.wav'
        render(app, main, echo, echoes)
        echo_info = riff(echo)
        samples = wav_samples(echo, echo_info)
        energy = sum(x * x for x in samples)
        require(energy > 1.e-6, 'The groove delay return is silent')
        side_share = sum((l - r) ** 2 for l, r in zip(samples[::2], samples[1::2])) / (2 * energy)
        require(side_share > .18, 'The groove delay return lost its stereo spread')
        wet = work / f'{TITLE} - Alternating echo return.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', echo, '-af',
             f"volume={min(12., -2. - measured(echo)['truePeakDBTP']):.3f}dB",
             '-c:a', 'libmp3lame', '-b:a', '320k', wet])
        require(measured(wet)['truePeakDBTP'] < 0., 'The isolated stereo echo MP3 clips')
        listening[wet.name] = sha(wet)
        pack = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', pack])
        run([unpack, 'verify', pack])
        restored = work / 'Restored'
        run([unpack, 'extract', pack, restored])
        for filename in (BASE, SAW, PLATE):
            require((restored / filename).is_file(), f'Alternate session {filename} failed to transfer')
        render(app, restored / main.name, a)
        require(pcm_hash(a, riff(a)) == after_pcm, 'Portable replay changed the timing study')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(pack), 'frames': frames,
                       'beforePCM': before_pcm, 'masterPCM': after_pcm, 'master': master,
                       'identicalPortableRecall': True, 'relativeDifferences': effects, 'echoSideEnergyFraction': side_share,
                       'plateRelativePredelayMs': 60_000 / 132 * .1875,
                       'slips': [{'clip': i + 1, 'milliseconds': delta} for i, delta in edits], 'listeningSHA256': listening})
        files = [(work / name, deliver['Listening examples'] / name) for name in listening]
        files += [(pack, deliver['Example Projects'] / pack.name), (report, deliver['Qualification'] / report.name)]
        require(not any(target.exists() for _, target in files), 'Choose new listening, archive and report destinations')
        for file, target in files:
            file.rename(target)
    print(f'Passed the {frames:,}-frame Empty Lift Timing Desk, stereo returns and portable recall.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.output.resolve())
