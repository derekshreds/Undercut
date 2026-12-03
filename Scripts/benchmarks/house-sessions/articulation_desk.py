#!/usr/bin/env python3
"""Qualify MIDI lengths, Vector macro response and Orbit stereo phase on Service Entrance."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from uuid import uuid4

from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, load, measured, pcm_hash, require, riff, run, sha, write


def prepare(app, scratch):
    project = scratch / 'Service Entrance - Articulation desk'
    run([app, '--create-demo', project, '--service-entrance'])
    original = project / 'Session.undercut'
    scene = load(original)
    scene['name'] = 'Service Entrance - Articulation desk'
    tracks = {t['name']: (i + 1, t) for i, t in enumerate(scene['tracks'])}
    rail_index, rail = tracks['Rail bass']
    chord_index, chord = tracks['Wire chords']
    change_parameter(rail['instrumentPlugin'], project, 'macro1Curve', 0., 65.)
    effect = chord['inserts'][0]
    for name, old, new in (('spread', 100., 0.), ('stereoAlternate', 1., 0.), ('syncDivision', 10., 8.),
                           ('phaseLock', 0., 1.), ('stereoPhase', 0., 90.)):
        change_parameter(effect, project, name, old, new)
    write(original, scene)
    number, original_clip = next((i + 1, c) for i, c in enumerate(rail['clips']) if c['name'] == 'Blue strip')
    args = [app, '--articulate-midi', original, '--track', rail_index, '--clip', number]
    gated = project / 'Service Entrance - Articulation.undercut'
    legato = project / 'Service Entrance - Legato alternate.undercut'
    run(args + ['--gate', '70%', '--output', gated])
    run(args + ['--legato', '--output', legato])
    draft = load(gated)
    tightened, joined = (load(file)['tracks'][rail_index - 1]['clips'][number - 1] for file in (gated, legato))
    require(original_clip['id'] == tightened['id'] == joined['id'], 'Articulation lost the edited clip identity')
    a, b, c = (clip['notes'] for clip in (original_clip, tightened, joined))
    require(len(a) == len(b) == len(c) and len(a) >= 50, 'Gate or Legato removed MIDI notes')
    def part_without_length(note):
        return {key: value for key, value in note.items() if key != 'length'}
    require(all(part_without_length(x) == part_without_length(y) == part_without_length(z) and
                abs(.70 * x['length'] - y['length']) < 1.e-8 for x, y, z in zip(a, b, c)),
            'MIDI articulation changed note attacks, velocity, or identity')
    require(sum(z['length'] > x['length'] + .02 for x, z in zip(a, c)) >= 35,
            'The legato sibling lacks the joined phrasing')

    linear = project / 'Service Entrance - Linear macro.undercut'
    linear_scene = deepcopy(draft)
    change_parameter(linear_scene['tracks'][rail_index - 1]['instrumentPlugin'], project, 'macro1Curve', 65., 0.)
    write(linear, linear_scene)
    zero = project / 'Service Entrance - Zero stereo phase.undercut'
    same_phase = deepcopy(draft)
    change_parameter(same_phase['tracks'][chord_index - 1]['inserts'][0], project, 'stereoPhase', 90., 0.)
    write(zero, same_phase)

    guide_path = project / 'Guides/Production.json'
    guide = load(guide_path)
    guide['name'] = scene['name']
    write(guide_path, guide)
    guide['manifest'] = gated.name
    guide['chapters'].extend([
        {'id': uuid4().hex, 'title': 'Tighten the rail',
         'body': 'Rail bass has shorter gates in Blue strip. Open the notes and use Length to try a different articulation. The independent sub keeps its original length. The alternate manifest has longer legato notes.',
         'startBeat': 128, 'endBeat': 160, 'tracks': [rail['id']], 'focusTrack': rail['id'],
         'instance': '', 'parameter': 'clip:notes'},
        {'id': uuid4().hex, 'title': 'Offset the right sweep',
         'body': 'Orbit Chorus moves the right wet sweep a quarter cycle ahead of the left. The effect follows a quarter-note division and stays on the grid through seeks and loops.',
         'startBeat': 128, 'endBeat': 160, 'tracks': [chord['id']], 'focusTrack': chord['id'],
         'instance': effect['instanceId'], 'parameter': 'stereoPhase'},
    ])
    write(project / 'Guides' / (gated.stem + ' - Production.json'), guide)
    return original, gated, linear, zero, rail_index, chord_index, len(a)


def comparisons(app, original, gated, linear, zero, rail, chord, scratch):
    first, second = scratch / 'A.wav', scratch / 'B.wav'
    outputs = {}
    for title, before, stem in (('Original then shorter gates', original, None),
                                ('Linear then early macro', linear, rail),
                                ('Zero then 90 degree chorus phase', zero, chord)):
        render(app, before, first, stem)
        render(app, gated, second, stem)
        info_a, info_b = riff(first), riff(second)
        require(info_a['frames'] == info_b['frames'] and pcm_hash(first, info_a) != pcm_hash(second, info_b),
                f'{title} did not change the same rendered audio span')
        if before == original:
            master_pcm = pcm_hash(second, info_b)
        if before == zero:
            a, b = wav_samples(first, info_a), wav_samples(second, info_b)
            left = max(abs(x - y) for x, y in zip(a[::2], b[::2]))
            right = max(abs(x - y) for x, y in zip(a[1::2], b[1::2]))
            require(left <= 1.e-7 and right > 1.e-5,
                    f'Right chorus control moved the left channel or had no effect: {left}, {right}')
        preview = scratch / f'Service Entrance - {title}.mp3'
        boost = min(8., -2. - max(measured(wave)['truePeakDBTP'] for wave in (first, second)))
        outputs[preview] = pair(first, second, preview, 32 * 60 / 128, boost)
        first.unlink()
        second.unlink()
    return outputs, master_pcm, left, right


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    root = args.output.resolve()
    projects, listening, reports = (root / name for name in ('Example Projects', 'Listening examples', 'Qualification'))
    for folder in (projects, listening, reports):
        folder.mkdir(parents=True, exist_ok=True)
    pack = projects / 'Service Entrance - Articulation desk.undercutpack'
    report = reports / 'Service Entrance Articulation qualification.json'
    require(not pack.exists() and not report.exists(), 'Choose new Articulation desk outputs')
    with TemporaryDirectory(prefix='articulation-', dir=root) as folder:
        scratch = Path(folder)
        original, gated, linear, zero, rail, chord, notes = prepare(args.app, scratch)
        files, master, left, right = comparisons(args.app, original, gated, linear, zero, rail, chord, scratch)
        collected = scratch / pack.name
        run([args.app, '--pack-project', gated, '--working', '--output', collected])
        run([args.unpack, 'verify', collected])
        restored = scratch / 'Restored'
        run([args.unpack, 'extract', collected, restored])
        recall = scratch / 'Portable.wav'
        render(args.app, restored / gated.name, recall)
        require(pcm_hash(recall, riff(recall)) == master and
                (restored / 'Service Entrance - Legato alternate.undercut').is_file(),
                'Portable recall lost the edited sound or alternate')
        require(not any((listening / p.name).exists() for p in files), 'Choose new listening files')
        result = scratch / report.name
        write(result, {'appSHA256': sha(args.app), 'packageSHA256': sha(collected), 'changedNoteGates': notes,
                       'preservedNoteAttacks': True, 'portableMasterPCM': master,
                       'stereoPhaseLeftDeltaFS': left, 'stereoPhaseRightDeltaFS': right,
                       'listeningSHA256': {file.name: digest for file, digest in files.items()}})
        for file in files:
            file.rename(listening / file.name)
        collected.rename(pack)
        result.rename(report)
    print(f'Passed {notes} MIDI note gates, legato alternate, macro and stereo auditions, and exact portable recall.')


if __name__ == '__main__':
    main()
