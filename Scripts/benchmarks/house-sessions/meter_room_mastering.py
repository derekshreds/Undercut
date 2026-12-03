#!/usr/bin/env python3
"""Author and verify the Meter Room mastering and spatial-control study."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from uuid import uuid4

from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, guide, load, measured, pcm_hash, require, riff, run, sha, write

TITLE = 'Meter Room - Mastering Desk'
LINKED = 'Full stereo link.undercut'
FULL_BAND = 'Full-band flanger.undercut'


def differences(a, b):
    info = riff(a), riff(b)
    require(info[0]['frames'] == info[1]['frames'], 'Comparison shifted by one or more frames')
    first, second = (wav_samples(file, fmt) for file, fmt in zip((a, b), info))
    energy = sum(y * y for y in second)
    require(energy > 1.e-6, 'Comparison is silent')
    delta = sum((x - y) ** 2 for x, y in zip(first, second)) / energy
    return delta, info[0]['frames']


def audition(a, b, audio):
    checks = [measured(wave) for wave in (a, b)]
    target = min(r['integratedLUFS'] for r in checks)
    attenuation = [target - r['integratedLUFS'] for r in checks]
    headroom = min(6., -2. - max(r['truePeakDBTP'] + gain for r, gain in zip(checks, attenuation)))
    duration = riff(a)['frames'] / riff(a)['rate']
    pair(a, b, audio, duration, headroom + attenuation[0], headroom + attenuation[1])
    return {'original': checks[0], 'edited': checks[1], 'matchingGainDB': attenuation,
            'commonPlaybackGainDB': headroom}


def author(app, project):
    run([app, '--create-demo', project, '--meter-room'])
    main = project / 'Session.undercut'
    scene = load(main)
    indices = {t['name']: i for i, t in enumerate(scene['tracks'])}
    drums, throws, chords, air = (indices[name] for name in
                                  ('Dry pressure', 'Rightward throw', 'Meter chords', 'Valve breath'))
    scene['name'] = TITLE
    scene['loopEnabled'] = True
    press = deepcopy(scene['tracks'][drums]['inserts'][0])
    press['instanceId'] = uuid4().hex
    scene['tracks'][throws]['inserts'].append(press)
    # Put a restrained sweep after the chord chorus. This source carries useful fundamentals
    # around the cutoff, so the audition can distinguish leaving the body dry.
    sweep = deepcopy(scene['tracks'][air]['inserts'][0])
    sweep['instanceId'] = uuid4().hex
    scene['tracks'][chords]['inserts'].append(sweep)
    change_parameter(press, project, 'threshold', -15., -39.)
    change_parameter(press, project, 'ratio', 1.5, 3.1)
    change_parameter(press, project, 'attack', 22., 13.)
    change_parameter(press, project, 'release', 112., 420.)
    change_parameter(press, project, 'mix', 51., 73.)
    change_parameter(press, project, 'stereoLink', 100., 62.)
    change_parameter(sweep, project, 'mix', 24., 17.)
    change_parameter(sweep, project, 'wetLowCut', 0., 290.)
    write(main, scene)

    linked = deepcopy(scene)
    change_parameter(linked['tracks'][throws]['inserts'][-1], project, 'stereoLink', 62., 100.)
    write(project / LINKED, linked)
    full_band = deepcopy(scene)
    change_parameter(full_band['tracks'][chords]['inserts'][-1], project, 'wetLowCut', 290., 0.)
    write(project / FULL_BAND, full_band)

    path = project / 'Guides/Production.json'
    notes = load(path)
    notes['name'] = TITLE
    notes['summary'] = ('Meter Room’s eight-bar drop with an aligned mastering comparison, '
                        'partially linked echo-return compression and a low cut on the flanger’s wet path.')
    for index, track, slot, parameter, title, body in (
            (2, throws, 1, 'stereoLink', 'Independent space between repeats',
             'The rightward return uses 62 percent link. Compare the full stereo link session to hear how the '
             'first repeat affects the following repeat across the stereo field.'),
            (4, chords, 1, 'wetLowCut', 'Keep the flanger above the body',
             'Sweep’s 290 Hz wet low cut leaves more of the chord’s low body dry while the higher comb moves across the stereo field.')):
        strip = scene['tracks'][track]
        notes['chapters'][index].update(title=title, body=body, focusTrack=strip['id'],
                                        instance=strip['inserts'][slot]['instanceId'], parameter=parameter)
    write(path, notes)
    return main, scene, throws + 1, chords + 1


def qualify(app, unpack, destination):
    deliver = {name: destination / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in deliver.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='meter-mastering-', dir=destination) as temporary:
        work = Path(temporary)
        project = work / TITLE
        main, scene, throws, chords = author(app, project)
        notes = guide(project, scene)
        compared = work / 'Aligned mastering pair'
        run([app, '--render-project', main, '--master-comparison', '--loop-range', '--tail-seconds', '0',
             '--output', compared])
        before, after = (compared / name for name in ('Pre-master.wav', 'Master.wav'))
        difference, frames = differences(before, after)
        require(frames == round(32 * 60 / 130 * 48000) and difference > .003,
                f'Mastering pair lost its beat bounds or audible change ({frames}, {difference})')
        premaster, master = (pcm_hash(file, riff(file)) for file in (before, after))
        preview = work / f'{TITLE} - Pre-master then master.mp3'
        measures = audition(before, after, preview)
        checks = {'beforeAfterRelativeDifference': difference}
        wav_a, wav_b = work / 'A.wav', work / 'B.wav'
        listening = [preview]
        for clip, stem, label in ((LINKED, throws, 'Echo return link'), (FULL_BAND, chords, 'Flanger wet low cut')):
            render(app, project / clip, wav_a, stem)
            render(app, main, wav_b, stem)
            delta, found = differences(wav_a, wav_b)
            require(found == frames and delta > .00001, f'{label} did not separate audibly ({delta:.8f})')
            checks[label] = delta
            excerpt = work / f'{TITLE} - {label}.mp3'
            audition(wav_a, wav_b, excerpt)
            listening.append(excerpt)
            wav_a.unlink()
            wav_b.unlink()

        archive = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', archive])
        run([unpack, 'verify', archive])
        restored = work / 'Restored'
        run([unpack, 'extract', archive, restored])
        require(all((restored / name).is_file() for name in (LINKED, FULL_BAND)), 'Portable edit states are missing')
        recovered = work / 'Recalled mastering pair'
        run([app, '--render-project', restored / main.name, '--master-comparison', '--loop-range', '--tail-seconds', '0',
             '--output', recovered])
        require([pcm_hash(recovered / wav.name, riff(recovered / wav.name)) for wav in (before, after)] ==
                [premaster, master], 'Portable replay changed the aligned mastering pair')
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(archive), 'preMasterPCM': premaster,
                       'masterPCM': master, 'frames': frames, 'alignedOnePass': True, 'identicalPortableRecall': True,
                       'measurements': measures, 'effects': checks, 'chapters': notes,
                       'listeningSHA256': {file.name: sha(file) for file in listening}})
        paths = [(file, 'Listening examples') for file in listening]
        paths += [(archive, 'Example Projects'), (report, 'Qualification')]
        require(not any((deliver[subdir] / file.name).exists() for file, subdir in paths), 'Choose new study outputs')
        for file, subdir in paths:
            file.rename(deliver[subdir] / file.name)
    print(f'Passed the {frames:,}-frame aligned mastering pair, echo-return link and filtered flanger.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.destination.resolve())
