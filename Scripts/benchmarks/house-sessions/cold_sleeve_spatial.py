#!/usr/bin/env python3
"""Verify an editable Cold Sleeve mix with reflected space and mirrored automation."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from uuid import uuid4

from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, factory_slot, guide, load, measured, pcm_hash, require, riff, run, sha, write

TITLE = 'Cold Sleeve - Spatial Desk'
ORIGINAL = 'Original glass pin motion.undercut'
LEFT = 'Early reflections left.undercut'
FULL = 'Full-band transient detector.undercut'
FRAMES = 714418


def author(app, project, presets):
    run([app, '--create-demo', project, '--cold-sleeve'])
    main = project / 'Session.undercut'
    scene = load(main)
    scene['name'] = TITLE
    scene['loopEnabled'] = True
    require((scene['loopStart'], scene['loopEnd']) == (144, 176), 'The Cold Sleeve drop moved')
    tracks = {t['name']: i for i, t in enumerate(scene['tracks'])}
    pins, room, drums = (tracks[name] for name in ('Glass pins', 'Lining plate', 'Inner frame'))
    source = project / 'Sources/Audio/Sleeve kit/Pedal A.wav'
    original_audio = sha(source)
    halo = scene['tracks'][room]['inserts'][0]
    change_parameter(halo, project, 'balance', 83., 28.)
    change_parameter(halo, project, 'width', 110., 100.)
    change_parameter(halo, project, 'earlyPan', 0., 68.)
    crest = factory_slot(presets / 'Crest Transient/01 Percussion Focus.vstpreset',
                         'ABCDEF019182FAEB5367487343727331', 'transient', 'CrestTransient')
    for control, old, new in (('attack', 4., 5.2), ('mix', 100., 65.), ('detectorHP', 0., 145.)):
        change_parameter(crest, project, control, old, new)
    scene['tracks'][drums]['inserts'].insert(0, crest)
    before = project / ORIGINAL
    write(before, scene)
    main.unlink()
    run([app, '--mirror-loop-pan', before, '--track', pins + 1, '--output', main])
    after = load(main)
    before_strips, after_strips = scene['tracks'], after['tracks']
    require(len(before_strips) == len(after_strips) and all(a == b for i, (a, b) in
            enumerate(zip(before_strips, after_strips)) if i != pins),
            'Mirroring the loop edited another channel')
    a, b = before_strips[pins], after_strips[pins]
    require(a.keys() == b.keys() and all(a[k] == b[k] for k in a if k != 'panAutomation') and
            a['panAutomation'] != b['panAutomation'] and sha(source) == original_audio,
            'Mirroring touched settings or samples outside the pan curve')
    for index, parameter, new, old, name in ((room, 'earlyPan', 68., -68., LEFT),
                                              (drums, 'detectorHP', 145., 0., FULL)):
        variant = deepcopy(after)
        change_parameter(variant['tracks'][index]['inserts'][0], project, parameter, new, old)
        write(project / name, variant)
    guide_file = project / 'Guides/Production.json'
    notes = load(guide_file)
    notes['name'] = TITLE
    notes['summary'] = ('The Cold Sleeve drop with an isolated early-reflection pan, a mirrored hat envelope, '
                        'and a high-passed transient detector on the drum bus.')
    notes['chapters'][1].update(title='Shape the front of the percussion', focusTrack=after_strips[drums]['id'],
                                instance=crest['instanceId'], parameter='detectorHP',
                                body='Crest’s detector high-pass responds less to low kick energy. Compare the full-band version to hear the difference.')
    notes['chapters'][1]['tracks'].append(after_strips[drums]['id'])
    notes['chapters'][2].update(title='Move the early field',
                                body='Halo moves the first reflections to the right while the later decay stays in place. Compare the left version.',
                                parameter='earlyPan')
    notes['chapters'].insert(4, {'id': uuid4().hex, 'title': 'Mirror the pins', 'startBeat': 144, 'endBeat': 176,
                                'body': 'Mirror pan in loop reverses the left and right motion of the glass pins for this passage.',
                                'tracks': [b['id']], 'focusTrack': b['id'], 'instance': '', 'parameter': 'track:pan'})
    write(guide_file, notes)
    return main, after, (pins + 1, room + 1, drums + 1)


def compare(before, after, mp3, min_difference):
    bounds = [riff(file) for file in (before, after)]
    require(all(info['frames'] == FRAMES for info in bounds), 'The comparison moved the loop markers')
    a, b = (wav_samples(file, info) for file, info in zip((before, after), bounds))
    energy = sum(s * s for s in b)
    require(energy > 1.e-5, 'A comparison lost its source program')
    difference = sum((x - y) ** 2 for x, y in zip(a, b)) / energy
    require(difference > min_difference, f'An edit did not separate audibly ({difference:.8f})')
    mono = max(abs((a[i] + a[i + 1]) - (b[i] + b[i + 1])) for i in range(0, len(a), 2)) * .5
    gain = min(10., -2. - max(measured(wav)['truePeakDBTP'] for wav in (before, after)))
    pair(before, after, mp3, FRAMES / bounds[0]['rate'], gain)
    return {'relativeDifference': difference, 'monoResidualFS': mono}


def qualify(app, unpack, presets, release):
    destinations = {name: release / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in destinations.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='cold-spatial-', dir=release) as temporary:
        work = Path(temporary)
        project = work / TITLE
        main, scene, (pins, room, drums) = author(app, project, presets)
        score = guide(project, scene)
        a, b = work / 'Before.wav', work / 'After.wav'
        comparisons, previews = {}, {}
        for variant, stem, label, threshold in ((ORIGINAL, pins, 'Glass pin pan A-B', .02),
                                                (LEFT, room, 'Early reflections left then right', .10),
                                                (FULL, drums, 'Transient detector A-B', .0001)):
            render(app, project / variant, a, stem)
            render(app, main, b, stem)
            excerpt = work / f'{TITLE} - {label}.mp3'
            comparisons[label] = compare(a, b, excerpt, threshold)
            previews[excerpt.name] = sha(excerpt)
            a.unlink()
            b.unlink()
        require(comparisons['Early reflections left then right']['monoResidualFS'] < .00001,
                'Moving the reflections changed the plate’s mono fold')
        render(app, main, b)
        pcm = pcm_hash(b, riff(b))
        archive = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', archive])
        run([unpack, 'verify', archive])
        restored = work / 'Restored'
        run([unpack, 'extract', archive, restored])
        require(all((restored / name).is_file() for name in (ORIGINAL, LEFT, FULL)), 'An editable comparison was lost')
        render(app, restored / main.name, a)
        require(pcm_hash(a, riff(a)) == pcm, 'Working transfer changed the spatial edit')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(archive), 'masterPCM': pcm, 'frames': FRAMES,
                       'identicalPortableRecall': True, 'effects': comparisons, 'chapters': score,
                       'listeningSHA256': previews})
        outputs = [(work / name, destinations['Listening examples'] / name) for name in previews]
        outputs += [(archive, destinations['Example Projects'] / archive.name),
                    (report, destinations['Qualification'] / report.name)]
        require(not any(target.exists() for _, target in outputs), 'Choose new Spatial Desk outputs')
        for file, target in outputs:
            file.rename(target)
    print(f'Passed three aligned Spatial Desk comparisons and {FRAMES:,}-frame portable recall.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('presets', type=Path)
    parser.add_argument('release', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.presets.resolve(), args.release.resolve())
