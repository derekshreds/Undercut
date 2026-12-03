#!/usr/bin/env python3
"""Verify the editable Off Axis stereo swing study and prepare its listening examples."""
import argparse
from array import array
from copy import deepcopy
import math
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from verify import change_parameter, load, measured, pcm_hash, require, riff, run, sha, write


def render(app, manifest, file, stem=None):
    args = [app, '--render-project', manifest, '--loop-range', '--tail-seconds', '0', '--render-bits', '32', '--output', file]
    run(args if stem is None else args + ['--stem', stem])


def wav_samples(path, info):
    require(info['format'] == 3 and info['bits'] == 32 and info['channels'] == 2, 'Expected stereo float audio')
    samples = array('f')
    with path.open('rb') as file:
        file.seek(info['offset'])
        samples.fromfile(file, info['frames'] * 2)
    if sys.byteorder == 'big':
        samples.byteswap()
    return samples


def compare_returns(straight, swung, frames):
    flat, groove = (wav_samples(path, riff(path)) for path in (straight, swung))
    power = sum(value * value for value in groove)
    sides = sum((groove[i] - groove[i + 1]) ** 2 / 2 for i in range(0, frames * 2, 2))
    change = sum((a - b) ** 2 for a, b in zip(flat, groove))
    require(power > 0.00001 and sides / power > .18 and change / power > .28,
            'The isolated swing return did not produce an audible stereo timing difference')
    return {'swingReturnSideEnergyFraction': sides / power, 'relativeTimingDifference': change / power}


def deliver_listening(listening, straight, swung, return_file, metrics, duration):
    # Match playback volume from the original 32-bit mixes, keeping the edits in the project intact.
    target = min(row['integratedLUFS'] for row in metrics.values())
    alternate = []
    for i, key in enumerate(('straight', 'swung')):
        gain = target - metrics[key]['integratedLUFS']
        alternate.append(f'[{i}:a]volume={gain:.3f}dB,afade=t=out:st={duration - .025:.6f}:d=0.025[side{i}]')
    mix = ';'.join(alternate + ['[2:a]atrim=duration=0.65[gap]', '[side0][gap][side1]concat=n=3:v=0:a=1[a]'])
    codec = ['-c:a', 'libmp3lame', '-b:a', '320k']
    ab = listening / 'Off Axis - Straight then swung.mp3'
    wet = listening / 'Off Axis - Swung return solo.mp3'
    run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', straight, '-i', swung, '-f', 'lavfi', '-i',
         'anullsrc=r=48000:cl=stereo', '-filter_complex', mix, '-map', '[a]', *codec, '-metadata',
         'title=Off Axis - Straight then swung', ab])
    return_peak = measured(return_file)['truePeakDBTP']
    run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', return_file, '-af',
         f'volume={min(12., -2. - return_peak):.3f}dB', *codec, '-metadata',
         'title=Off Axis - Swung return solo', wet])
    require(all(measured(path)['truePeakDBTP'] < 0. for path in (ab, wet)),
            'Encoded listening preview is clipping')
    return {path.name: sha(path) for path in (ab, wet)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    output = args.output.resolve()
    projects = output / 'Example Projects'
    listening = output / 'Listening examples'
    reports = output / 'Qualification'
    for directory in (projects, listening, reports):
        directory.mkdir(parents=True, exist_ok=True)
    package = projects / 'Off Axis - Swing edit.undercutpack'
    receipt = reports / 'Off Axis Swing Study.json'
    require(not package.exists() and not receipt.exists(), 'Choose a fresh output location for the swing study')
    with TemporaryDirectory(prefix='swing-study-', dir=output) as temporary:
        work = Path(temporary)
        project = work / 'Off Axis - Swing edit'
        run([args.app, '--create-demo', project, '--off-axis-swing'])
        swung = project / 'Session.undercut'
        scene = load(swung)
        require((scene['bpm'], scene['bars'], scene['loopStart'], scene['loopEnd']) == (127, 96, 224, 256),
                'Expected the eight-bar Pressure return window')
        tracks = {row['name']: (i + 1, row) for i, row in enumerate(scene['tracks'])}
        return_index, bus = tracks['Pocket swing']
        _, wire = tracks['Wire replies']
        require(bus['type'] == 'return' and wire['sends'][0]['targetId'] == bus['id'] and
                len([clip for clip in wire['clips'] if 224 <= clip['beat'] < 256]) == 5,
                'Missing the five authored percussion replies')
        chapter = next(row for row in load(project / 'Guides/Production.json')['chapters'] if row['title'] == 'Swing the wire')
        require(chapter['parameter'] == 'swing' and chapter['focusTrack'] == bus['id'] and
                (chapter['startBeat'], chapter['endBeat']) == (224, 256), 'The guide missed the edited return')
        straight = project / 'Off Axis - Straight echo.undercut'
        straight_scene = deepcopy(scene)
        change_parameter(straight_scene['tracks'][return_index - 1]['inserts'][0], project, 'swing', 66.7, 50.)
        write(straight, straight_scene)

        mixes = {key: work / (key + '.wav') for key in ('straight', 'swung')}
        returns = {key: work / (key + ' return.wav') for key in mixes}
        for name, manifest in (('straight', straight), ('swung', swung)):
            render(args.app, manifest, mixes[name])
            render(args.app, manifest, returns[name], return_index)
        duration = 32 * 60 / 127
        data = {key: riff(audio) for key, audio in mixes.items()}
        frames = data['swung']['frames']
        require(frames == data['straight']['frames'] and abs(frames - duration * 48000) <= 1.,
                'Listening prints need the same beat and sample boundaries')
        pcm = {key: pcm_hash(path, data[key]) for key, path in mixes.items()}
        require(pcm['straight'] != pcm['swung'], 'Straight and swung mixes failed to separate')
        metrics = {key: measured(path) for key, path in mixes.items()}
        require(all(report['integratedLUFS'] > -24. and report['truePeakDBTP'] < -.5 for report in metrics.values()),
                'Mixes have unexpectedly low level or excessive peaks')
        change = compare_returns(returns['straight'], returns['swung'], frames)

        packed = work / package.name
        run([args.app, '--pack-project', swung, '--working', '--output', packed])
        run([args.unpack, 'verify', packed])
        restored = work / 'Restored'
        run([args.unpack, 'extract', packed, restored])
        for name, manifest in (('straight', straight), ('swung', swung)):
            recall = work / (name + ' recalled.wav')
            render(args.app, restored / manifest.name, recall)
            require(pcm_hash(recall, riff(recall)) == pcm[name], f'{name} timing changed during portable transfer')
            recall.unlink()
        previews = deliver_listening(work, mixes['straight'], mixes['swung'], returns['swung'], metrics, duration)
        require(not any((listening / name).exists() for name in previews), 'Choose new listening files')
        write(work / receipt.name, {'appSHA256': sha(args.app), 'packageSHA256': sha(packed), 'listeningSHA256': previews,
                                    'bars': [57, 64], 'bpm': 127, 'frames': frames, 'identicalPortableRecall': True,
                                    'pcm': pcm, 'listeningMixes': metrics, **change})
        packed.rename(package)
        for name in previews:
            (work / name).rename(listening / name)
        (work / receipt.name).rename(receipt)
    print(f'Verified and recalled both editable mixes over {frames:,} stereo frames. {package}')


if __name__ == '__main__':
    main()
