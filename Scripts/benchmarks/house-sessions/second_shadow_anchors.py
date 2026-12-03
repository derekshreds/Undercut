#!/usr/bin/env python3
"""Qualify Echo low-band mono and Orbit's wet width anchor on Second Shadow."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from service_entrance import filtered
from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, guide, load, measured, pcm_hash, require, riff, run, sha, write

TITLE = 'Second Shadow - Anchored Field'
ECHO_WIDE = 'Echo low end in stereo.undercut'
ORBIT_WIDE = 'Full-band chorus widening.undercut'
WIDE = 'Both anchors off.undercut'
FRAMES = 720000


def author(app, project):
    run([app, '--create-demo', project, '--second-shadow'])
    main = project / 'Session.undercut'
    scene = load(main)
    scene['name'] = TITLE
    scene['loopEnabled'] = True
    require((scene['loopStart'], scene['loopEnd'], scene['bpm']) == (128, 160, 128), 'The drop changed')
    tracks = {t['name']: i for i, t in enumerate(scene['tracks'])}
    echo, chorus, floor, saw = (tracks[name] for name in ('Ribbon throw', 'High window chords', 'F-sharp floor', 'Shadow saw'))
    send = {'targetId': scene['tracks'][echo]['id'], 'gain': .23, 'preFader': False, 'enabled': True, 'automation': []}
    scene['tracks'][saw].setdefault('sends', []).append(send)
    delay = scene['tracks'][echo]['inserts'][0]
    for control, old, new in (('lowCut', 316., 107.), ('bassMonoHz', 0., 222.)):
        change_parameter(delay, project, control, old, new)
    orbit = scene['tracks'][chorus]['inserts'][0]
    for control, old, new in (('lowCut', 346., 109.), ('wetWidth', 125., 148.),
                              ('mix', 34., 48.), ('wetWidthAnchor', 0., 304.)):
        change_parameter(orbit, project, control, old, new)
    write(main, scene)
    echo_off = (echo, 'bassMonoHz', 222.)
    orbit_off = (chorus, 'wetWidthAnchor', 304.)
    for filename, edits in ((ECHO_WIDE, (echo_off,)), (ORBIT_WIDE, (orbit_off,)), (WIDE, (echo_off, orbit_off))):
        version = deepcopy(scene)
        for index, parameter, value in edits:
            change_parameter(version['tracks'][index]['inserts'][0], project, parameter, value, 0.)
        write(project / filename, version)
    notes_file = project / 'Guides/Production.json'
    notes = load(notes_file)
    notes['name'] = TITLE
    notes['summary'] = ('An eight-bar drop with the echo’s low end centered and the chorus widening '
                        'reserved for the higher wet signal. The separate F-sharp floor keeps its original part.')
    notes['chapters'][1].update(
        title='Center the low repeats', parameter='bassMonoHz', startBeat=128, endBeat=160,
        tracks=[scene['tracks'][i]['id'] for i in (saw, tracks['Rail clips'], echo)],
        body='Ribbon throws and the new Shadow saw send share the delay. Bass mono centers its lower wet signal.')
    notes['chapters'][-1].update(
        title='Widen the upper chorus', parameter='wetWidthAnchor', startBeat=128, endBeat=160,
        tracks=[scene['tracks'][chorus]['id']],
        body='Move the wet width anchor to keep the original lower chorus width while bringing out higher stereo reflections.')
    write(notes_file, notes)
    return main, scene, echo + 1, chorus + 1, floor + 1


def side_power(file, band='lowpass', cutoff=142):
    return sum((l - r) ** 2 for l, r in filtered(file, band, cutoff))


def compare(app, main, version, work, stem, label, threshold):
    a, b = work / 'Before.wav', work / 'After.wav'
    render(app, main.parent / version, a, stem)
    render(app, main, b, stem)
    info = riff(a), riff(b)
    require(all(fmt['frames'] == FRAMES for fmt in info), 'A stereo treatment moved the loop timing')
    first, second = (wav_samples(file, fmt) for file, fmt in zip((a, b), info))
    energy = sum(y * y for y in second)
    require(energy > 1.e-5, f'{label} lost the source program')
    delta = sum((x - y) ** 2 for x, y in zip(first, second)) / energy
    require(delta > threshold, f'{label} did not separate ({delta:.8f})')
    mid = max(abs((first[i] + first[i + 1]) - (second[i] + second[i + 1]))
              for i in range(0, len(first), 2)) * .5
    require(mid < .00001, f'{label} changed the stem’s mono sum ({mid:.8f})')
    data = {'relativeDifference': delta, 'midResidualFS': mid, 'afterPCM': pcm_hash(b, info[1])}
    if label == 'Echo bass mono':
        low = side_power(a)
        require(low > 1.e-6, 'The unanchored delay had no low stereo content')
        data['anchoredLowSideRatio'] = side_power(b) / low
        require(data['anchoredLowSideRatio'] < .65, 'Echo did not substantially narrow its low wet side')
    preview = work / f'{TITLE} - {label} A-B.mp3'
    boost = min(11., -2. - max(measured(wav)['truePeakDBTP'] for wav in (a, b)))
    pair(a, b, preview, FRAMES / info[1]['rate'], boost)
    a.unlink()
    b.unlink()
    return preview, data


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in folders.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='second-anchor-', dir=stage) as temporary:
        work = Path(temporary)
        project = work / TITLE
        main, scene, echo, chorus, floor = author(app, project)
        notes = guide(project, scene)
        previews, effects = {}, {}
        for alternate, stem, title, threshold in ((ECHO_WIDE, echo, 'Echo bass mono', .006),
                                                   (ORBIT_WIDE, chorus, 'Chorus wet width anchor', .0002)):
            preview, effects[title] = compare(app, main, alternate, work, stem, title, threshold)
            previews[preview.name] = sha(preview)
        a, b = work / 'Floor before.wav', work / 'Floor after.wav'
        render(app, project / WIDE, a, floor)
        render(app, main, b, floor)
        require(pcm_hash(a, riff(a)) == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -70.,
                'The wet controls changed the separate bass stem')
        a.unlink()
        b.unlink()
        render(app, main, b)
        info = riff(b)
        require(info['frames'] == FRAMES and measured(b)['truePeakDBTP'] <= -.7, 'The anchored drop lost its format or peak bound')
        pcm = pcm_hash(b, info)
        drop = work / f'{TITLE} - Drop.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', b,
             '-c:a', 'libmp3lame', '-b:a', '320k', drop])
        previews[drop.name] = sha(drop)
        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Restored'
        run([unpack, 'extract', package, restored])
        require(all((restored / version).is_file() for version in (ECHO_WIDE, ORBIT_WIDE, WIDE)),
                'Some of the editable alternatives were lost')
        render(app, restored / main.name, a)
        require(pcm_hash(a, riff(a)) == pcm, 'Portable recall changed the anchored field')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'masterPCM': pcm, 'frames': FRAMES,
                       'identicalPortableRecall': True, 'floorPCMUnchanged': True,
                       'effects': effects, 'chapters': notes, 'listeningSHA256': previews})
        outputs = [(work / name, folders['Listening examples'] / name) for name in previews]
        outputs += [(package, folders['Example Projects'] / package.name),
                    (report, folders['Qualification'] / report.name)]
        require(not any(destination.exists() for _, destination in outputs), 'Choose new Anchored Field outputs')
        for source, destination in outputs:
            source.rename(destination)
    print(f'Passed two wet anchors, sample-identical bass and {FRAMES:,}-frame portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('stage', type=Path)
    args = cli.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
