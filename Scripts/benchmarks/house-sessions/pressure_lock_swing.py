#!/usr/bin/env python3
"""Qualify Pressure Lock's swung panning study and its unchanged mono fold."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, factory_slot, guide, load, measured, pcm_hash, require, riff, run, sha, write

TITLE = 'Pressure Lock - Swing Desk'
STRAIGHT = 'Straight panning.undercut'


def author(app, project, presets):
    run([app, '--create-demo', project, '--pressure-lock'])
    main = project / 'Session.undercut'
    scene = load(main)
    scene['name'] = TITLE
    scene['loopEnabled'] = True
    index = next(i for i, track in enumerate(scene['tracks']) if track['name'] == 'Airlock chords')
    chords = scene['tracks'][index]
    pan = factory_slot(presets / 'Pendulum Pan/06 Anchored sway.vstpreset',
                       'ABCDEF019182FAEB5367487350656E31', 'pendulum', 'PendulumPan')
    for control, original, value in (('shape', 0, 2), ('depth', 70, 83), ('anchorHz', 170, 205),
                                     ('syncDivision', 8, 10), ('swing', 50, 65)):
        change_parameter(pan, project, control, original, value)
    chords['inserts'].append(pan)
    write(main, scene)
    flat = deepcopy(scene)
    change_parameter(flat['tracks'][index]['inserts'][-1], project, 'swing', 65., 50.)
    write(project / STRAIGHT, flat)
    path = project / 'Guides/Production.json'
    notes = load(path)
    notes['name'] = TITLE
    notes['summary'] = ('Pressure Lock’s eight-bar drop with a swung upper chord movement. '
                        'The panner follows a half-note grid and leaves the sub and ceramic throws in place.')
    notes['chapters'][4].update(title='Swing the chord movement',
                                body='The panner holds the first side for 65 percent of each half-note cycle. '
                                     'Open Straight panning to hear the same chord on an even split.',
                                instance=pan['instanceId'], parameter='swing')
    write(path, notes)
    return main, scene, index + 1


def compare(before, after, audio, min_change, max_boost):
    bounds = [riff(wav) for wav in (before, after)]
    frames = bounds[0]['frames']
    require(frames == bounds[1]['frames'] == 720000, 'The swung edit moved the loop bounds')
    a, b = (wav_samples(wav, info) for wav, info in zip((before, after), bounds))
    power = sum(v * v for v in b)
    require(power > .001, 'The swung source is silent')
    delta = sum((x - y) ** 2 for x, y in zip(a, b)) / power
    require(delta > min_change, f'The straight and swung passes do not separate ({delta:.7f})')
    mid = max(abs((a[i] + a[i + 1]) - (b[i] + b[i + 1])) for i in range(0, len(a), 2)) * .5
    boost = min(max_boost, -2. - max(measured(wav)['truePeakDBTP'] for wav in (before, after)))
    pair(before, after, audio, frames / bounds[0]['rate'], boost)
    return {'relativeDifference': delta, 'midResidualFS': mid}


def qualify(app, unpack, presets, out):
    destinations = {name: out / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in destinations.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='pressure-swing-', dir=out) as temporary:
        work = Path(temporary)
        project = work / TITLE
        main, scene, chord = author(app, project, presets)
        chapters = guide(project, scene)
        require((scene['loopStart'], scene['loopEnd'], scene['bpm']) == (160, 192, 128),
                'Pressure Lock drop changed')
        a, b = work / 'Straight.wav', work / 'Swung.wav'
        listening, evidence = {}, {}
        for name, stem, threshold, gain in (('Airlock chords', chord, .03, 10.), ('Full drop', None, .00001, 3.)):
            render(app, project / STRAIGHT, a, stem)
            render(app, main, b, stem)
            file = work / f'{TITLE} - {name} A-B.mp3'
            evidence[name] = compare(a, b, file, threshold, gain)
            listening[file.name] = sha(file)
            if stem is None:
                pcm = pcm_hash(b, riff(b))
                frames = riff(b)['frames']
            a.unlink()
            b.unlink()
        require(evidence['Airlock chords']['midResidualFS'] < .00001,
                'The panner changed the chord stem’s mono sum')
        archive = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', archive])
        run([unpack, 'verify', archive])
        restored = work / 'Restored'
        run([unpack, 'extract', archive, restored])
        require((restored / STRAIGHT).is_file(), 'The straight edit was lost during collection')
        render(app, restored / main.name, b)
        require(pcm_hash(b, riff(b)) == pcm, 'The working archive changed the swung mix')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(archive), 'masterPCM': pcm, 'frames': frames,
                       'identicalPortableRecall': True, 'effects': evidence, 'chapters': chapters,
                       'listeningSHA256': listening})
        outputs = [(work / name, destinations['Listening examples'] / name) for name in listening]
        outputs += [(archive, destinations['Example Projects'] / archive.name),
                    (report, destinations['Qualification'] / report.name)]
        require(not any(target.exists() for _, target in outputs), 'Choose new qualification outputs')
        for file, target in outputs:
            file.rename(target)
    print(f'Passed the {frames:,}-frame swung mix, mono fold and portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('presets', type=Path)
    cli.add_argument('output', type=Path)
    args = cli.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.presets.resolve(), args.output.resolve())
