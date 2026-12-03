#!/usr/bin/env python3
"""Verify Arc Furnace's aligned master, limiter settings and playable comparison."""
import argparse
from copy import deepcopy
from hashlib import sha256
from math import log10
from pathlib import Path
from struct import unpack_from
from tempfile import TemporaryDirectory
import xml.etree.ElementTree as ET

from arc_furnace import BPM, FRAMES, LOOP, RATE
from swing_edit import render, wav_samples
from turnaround import pair
from verify import change_parameter, guide, load, measured, pcm_hash, require, riff, run, sha, slot_state, write

TITLE = 'Arc Furnace - Mastering Desk'
DEFAULT = 'Default transient recovery.undercut'
FAST = 'Fast transient recovery.undercut'
PREVIEW = f'{TITLE} - Pre-master then master.mp3'
RECOVERY = f'{TITLE} - Transient recovery A-B.mp3'
DROP = f'{TITLE} - Drop.mp3'


def beacon_settings(project, effect):
    require(effect['identifier'] == 'limiter' and not effect['bypass'], 'Select the active Beacon on Master Post FX')
    states = [slot_state({**effect, 'state': effect[key]}, project) for key in ('settingsA', 'state')]
    controls = []
    for state in states:
        magic, length = unpack_from('<II', state)
        require(magic == 0x21324356 and length + 9 == len(state), 'The saved Beacon state is malformed')
        xml = ET.fromstring(state[8:8 + length])
        controls.append({param.attrib['id']: float(param.attrib['value']) for param in xml.findall('PARAM')})
    a, b = (values.pop('transientRecovery') for values in controls)
    require(controls[0] == controls[1] and controls[0]['truePeak'] == 1 and controls[0]['releaseMode'] == 1 and
            abs(a - .35) < .001 and abs(b - .90) < .001,
            'The saved comparison must change only transient recovery in Adaptive True Peak')
    return {'device': 'Master / Beacon Limiter', 'transientA': a, 'transientB': b,
            'settingsASHA256': sha256(states[0]).hexdigest(), 'activeSHA256': sha256(states[1]).hexdigest(),
            'driveDB': controls[0]['drive'], 'releaseMS': controls[0]['release']}


def alternate_sessions(project, scene):
    default, fast = deepcopy(scene), deepcopy(scene)
    limiter = default['masterPostFx'][0]
    limiter['state'], limiter['settingsA'] = limiter['settingsA'], limiter['state']
    change_parameter(fast['masterPostFx'][0], project, 'transientRecovery', .90, .15)
    write(project / DEFAULT, default)
    write(project / FAST, fast)


def mastering_pair(app, project, destination):
    run([app, '--render-project', project, '--master-comparison', '--loop-range', '--tail-seconds', '0',
         '--output', destination])
    paths = tuple(destination / name for name in ('Pre-master.wav', 'Master.wav'))
    for file in paths:
        fmt = riff(file)
        require((fmt['frames'], fmt['rate'], fmt['channels'], fmt['bits']) == (FRAMES, RATE, 2, 32),
                'The aligned mastering print shifted or changed format')
    return paths


def read_stereo(file):
    fmt = riff(file)
    require((fmt['frames'], fmt['rate'], fmt['channels'], fmt['bits']) == (FRAMES, RATE, 2, 32),
            'A settings change shifted audible timing')
    return wav_samples(file, fmt)


def difference(first, second, gain=1.):
    energy = sum(sample * sample for sample in second)
    require(energy > 1.e-6, 'The comparison is silent')
    return sum((left * gain - right) ** 2 for left, right in zip(first, second)) / energy


def audition(a, b, output):
    levels = [measured(file) for file in (a, b)]
    require(all(level['integratedLUFS'] is not None and level['truePeakDBTP'] is not None for level in levels),
            'The listening levels could not be measured')
    target = min(level['integratedLUFS'] for level in levels)
    gains = [target - level['integratedLUFS'] for level in levels]
    common = min(6., -2. - max(level['truePeakDBTP'] + gain for level, gain in zip(levels, gains)))
    pair(a, b, output, FRAMES / RATE, gains[0] + common, gains[1] + common)
    require(measured(output)['truePeakDBTP'] <= -.5, 'The encoded A/B lost its peak margin')
    return {'A': levels[0], 'B': levels[1], 'loudnessMatchingDB': gains, 'commonGainDB': common}


def recovery_change(before, after):
    # Measure the interval after each written quarter-note kick. Keep both channels and
    # the same source frames. Continuing notes and tails are part of the listening evidence.
    differences = []
    for beat in range(int(LOOP[0]), int(LOOP[1])):
        start = round((beat - LOOP[0]) * RATE * 60 / BPM)
        begin, end = 2 * (start + round(.060 * RATE)), 2 * (start + round(.165 * RATE))
        power_a = sum(value * value for value in before[begin:end])
        power_b = sum(value * value for value in after[begin:end])
        if min(power_a, power_b) > 1.e-6:
            differences.append(10 * log10(power_b / power_a))
    require(len(differences) >= 24, 'The drop lost its recovery passages')
    return differences


def qualify(app, unpack, destination):
    outputs = {name: destination / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in outputs.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='arc-mastering-', dir=destination) as temporary:
        work = Path(temporary)
        project = work / TITLE
        run([app, '--create-demo', project, '--arc-furnace-mastering'])
        main = project / 'Session.undercut'
        scene = load(main)
        require((scene['name'], scene['bpm'], scene['loopStart'], scene['loopEnd']) == (TITLE, BPM, *LOOP) and
                scene['loopEnabled'] and scene['version'] == 21, 'The study lost its loop or portable settings A')
        lessons = guide(project, scene)
        settings = beacon_settings(project, scene['masterPostFx'][0])
        alternate_sessions(project, scene)
        premaster, master = mastering_pair(app, main, work / 'Active pair')
        default_pre, default = mastering_pair(app, project / DEFAULT, work / 'Default pair')
        before_pcm, after_pcm = pcm_hash(premaster, riff(premaster)), pcm_hash(master, riff(master))
        require(pcm_hash(default_pre, riff(default_pre)) == before_pcm, 'Swapping the limiter changed the pre-master')
        default_pre.unlink()
        pre_samples, after_samples = read_stereo(premaster), read_stereo(master)
        master_delta = difference(pre_samples, after_samples)
        require(master_delta > .003, f'The master and pre-master do not separate audibly ({master_delta:.7f})')
        first_preview, second_preview = work / PREVIEW, work / RECOVERY
        measurements = audition(premaster, master, first_preview)
        recovery_levels = audition(default, master, second_preview)
        baseline_samples = read_stereo(default)
        gains = recovery_levels['loudnessMatchingDB']
        relative_gain = 10 ** ((gains[0] - gains[1]) / 20)
        recovery_delta = difference(baseline_samples, after_samples, relative_gain)
        windows = recovery_change(baseline_samples, after_samples)
        require(recovery_delta > 1.e-5 and min(windows) < -.18,
                f'The slower recovery did not separate ({recovery_delta:.7f}, {min(windows):.4f} dB)')
        fast = work / 'Fast.wav'
        render(app, project / FAST, fast)
        fast_windows = recovery_change(read_stereo(fast), after_samples)
        require(min(fast_windows) < min(windows) and measured(fast)['truePeakDBTP'] <= -.7 and
                recovery_levels['A']['truePeakDBTP'] <= -.7 and recovery_levels['B']['truePeakDBTP'] <= -.7,
                'The alternate transient setting lost its shaped recovery or true-peak bound')
        fast.unlink()
        default.unlink()
        stem = next(i + 1 for i, track in enumerate(scene['tracks']) if track['name'] == 'F-sharp foot')
        a, b = work / 'A floor.wav', work / 'B floor.wav'
        render(app, project / DEFAULT, a, stem)
        render(app, main, b, stem)
        require(pcm_hash(a, riff(a)) == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -60.,
                'The comparison changed the isolated, audible F-sharp floor')
        a.unlink()
        b.unlink()
        drop = work / DROP
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame', '-b:a', '320k', drop])
        require(measured(drop)['truePeakDBTP'] < 0., 'The encoded drop clips')

        archive = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', archive])
        run([unpack, 'verify', archive])
        restored = work / 'Restored'
        run([unpack, 'extract', archive, restored])
        require(all((restored / alternate).is_file() for alternate in (DEFAULT, FAST)),
                'The editable mastering alternatives did not transfer')
        require(beacon_settings(restored, load(restored / main.name)['masterPostFx'][0]) == settings,
                'The portable project changed the saved Beacon states')
        recalled = mastering_pair(app, restored / main.name, work / 'Restored pair')
        require(tuple(pcm_hash(file, riff(file)) for file in recalled) == (before_pcm, after_pcm),
                'Portable recall changed its aligned mastering prints')
        audio = (drop, first_preview, second_preview)
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(archive), 'frames': FRAMES,
                       'preMasterPCM': before_pcm, 'masterPCM': after_pcm, 'master': recovery_levels['B'],
                       'alignedOnePass': True, 'identicalPortableRecall': True, 'floorPCMUnchanged': True,
                       'masterSettingsAB': settings, 'measurements': measurements, 'recovery': recovery_levels,
                       'effects': {'beforeAfterRelativeDifference': master_delta,
                                   'matchedRecoveryRelativeDifference': recovery_delta,
                                   'minimumRecoveryWindowDB': min(windows),
                                   'minimumFastToSlowWindowDB': min(fast_windows),
                                   'recoveryWindowDB': windows}, 'chapters': lessons,
                       'listeningSHA256': {file.name: sha(file) for file in audio}})
        paths = [(file, 'Listening examples') for file in audio]
        paths += [(archive, 'Example Projects'), (report, 'Qualification')]
        require(not any((outputs[category] / file.name).exists() for file, category in paths),
                'Choose new Mastering Desk outputs')
        for file, category in paths:
            file.rename(outputs[category] / file.name)
    print(f'Passed the {FRAMES:,}-frame aligned master, Beacon recovery comparison, exact bass and portable recall.')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('destination', type=Path)
    args = cli.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.destination.resolve())
