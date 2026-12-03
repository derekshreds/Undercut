#!/usr/bin/env python3
"""Verify Blind Corner's reversible pickup and low-anchored studio panning study."""
import argparse
from copy import deepcopy
import math
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
from uuid import uuid4

from swing_edit import render, wav_samples
from verify import change_parameter, factory_slot, load, measured, pcm_hash, require, riff, run, sha, write


def arrange(app, work, preset):
    folder = work / 'Blind Corner - Turnaround study'
    run([app, '--create-demo', folder, '--blind-corner'])
    forward = folder / 'Session.undercut'
    scene = load(forward)
    scene['name'] = 'Blind Corner - Turnaround study'
    scene['loopStart'], scene['loopEnd'] = 120, 136
    tracks = {track['name']: (i + 1, track) for i, track in enumerate(scene['tracks'])}
    source_index, breath = tracks['Gate breaths']
    bass_index, bass = tracks['Bass bus']
    device = factory_slot(preset, 'ABCDEF019182FAEB5367487350656E31', 'pendulum', 'PendulumPan')
    bass['inserts'].append(device)
    pickup = deepcopy(breath['clips'][0])
    pickup['id'] = uuid4().hex
    pickup['name'] = 'Gate pickup to reverse'
    pickup['beat'] = 127.87 - pickup['length']
    pickup['gainStage']['trimDb'] = 1.5
    breath['clips'].insert(0, pickup)
    write(forward, scene)

    reversed_file = folder / 'Blind Corner - Turnaround.undercut'
    run([app, '--reverse-clip', forward, '--track', source_index, '--clip', 1, '--output', reversed_file])
    reverse_scene = load(reversed_file)
    new_clip = reverse_scene['tracks'][source_index - 1]['clips'][0]
    require((new_clip['id'], new_clip['beat'], new_clip['length']) == (pickup['id'], pickup['beat'], pickup['length']) and
            new_clip['file'].startswith('Sources/Reversed/'), 'Reverse moved the pickup or lost the saved media')
    before = work / 'Forward pickup.wav'
    run([app, '--print-clip', forward, '--track', source_index, '--clip', 1, '--output', before])
    reversed_wave = folder / new_clip['file']
    original, flipped = (wav_samples(file, riff(file)) for file in (before, reversed_wave))
    require(len(original) == len(flipped) and original[::2] == flipped[::2][::-1] and
            original[1::2] == flipped[1::2][::-1], 'Reverse print differs from the two forward sample sequences')
    before.unlink()

    guide_path = folder / 'Guides/Production.json'
    guide = load(guide_path)
    guide['name'] = scene['name']
    write(guide_path, guide)
    guide['manifest'] = reversed_file.name
    guide['chapters'].insert(3, {
        'id': uuid4().hex, 'title': 'Turn the pickup around',
        'body': 'The clipped breath swells into the drop. Undo the reversal in your own edit or open Session to hear its forward shape. Low anchor keeps the G floor steady when the Pendulum moves the higher bass.',
        'startBeat': 120, 'endBeat': 136, 'tracks': [breath['id'], bass['id']],
        'focusTrack': bass['id'], 'instance': device['instanceId'], 'parameter': 'anchorHz'
    })
    write(folder / 'Guides' / (reversed_file.stem + ' - Production.json'), guide)
    return forward, reversed_file, reverse_scene, bass_index, len(original) // 2


def energy(file, filter_name, cutoff):
    raw = run(['ffmpeg', '-v', 'error', '-nostdin', '-i', file, '-af', f'{filter_name}=f={cutoff}:p=2',
               '-f', 'f32le', '-acodec', 'pcm_f32le', '-']).stdout
    count, side, mid = 0, 0., 0.
    for l, r in struct.iter_unpack('<ff', raw):
        side += (l - r) ** 2
        mid += (l + r) ** 2
        count += 1
    return 10 * math.log10(side / (4 * count)), 10 * math.log10(mid / (4 * count))


def pair(a, b, output, duration, boost=0., second_gain=None):
    fade = f'afade=t=out:st={duration - .025:.7f}:d=0.025'
    if second_gain is None:
        second_gain = boost
    graph = (f'[0:a]volume={boost:.3f}dB,{fade}[a];[1:a]volume={second_gain:.3f}dB,{fade}[b];'
             '[2:a]atrim=duration=0.65[gap];[a][gap][b]concat=n=3:v=0:a=1[mix]')
    run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', a, '-i', b, '-f', 'lavfi', '-i',
         'anullsrc=r=48000:cl=stereo', '-filter_complex', graph, '-map', '[mix]', '-c:a', 'libmp3lame',
         '-b:a', '320k', '-metadata', f'title={output.stem}', output])
    require(measured(output)['truePeakDBTP'] < 0., 'Encoded audition clips')
    return sha(output)


def check_anchor(app, reversed_file, scene, bass_index, work, listening):
    folder = reversed_file.parent
    bass_session = deepcopy(scene)
    bass_session['loopStart'], bass_session['loopEnd'] = 128, 160
    anchored = folder / 'Bass test with anchor.undercut'
    fullrange = folder / 'Bass test without anchor.undercut'
    write(anchored, bass_session)
    change_parameter(bass_session['tracks'][bass_index - 1]['inserts'][-1], folder, 'anchor', 1., 0.)
    write(fullrange, bass_session)
    a, b = work / 'Full-field bass.wav', work / 'Anchored bass.wav'
    for manifest, print_file in ((fullrange, a), (anchored, b)):
        render(app, manifest, print_file, bass_index)
        manifest.unlink()
    left, right = (wav_samples(file, riff(file)) for file in (a, b))
    require(len(left) == len(right) and len(left) > 100_000, 'Bass prints need the same time range')
    fold = max(abs(left[i] + left[i + 1] - right[i] - right[i + 1]) for i in range(0, len(left), 2))
    require(fold < 1.e-6, 'Moving the upper bass shifted the mono sum')
    low_a, low_mid = energy(a, 'lowpass', 105)
    low_b, _ = energy(b, 'lowpass', 105)
    high_a, _ = energy(a, 'highpass', 680)
    high_b, _ = energy(b, 'highpass', 680)
    require(low_a - low_b > 6.0 and abs(high_a - high_b) < 2.5 and low_mid > -33.,
            f'Measured bass motion was unexpected: low sides {low_a:.2f}, {low_b:.2f}, high sides {high_a:.2f}, {high_b:.2f}')
    boost = min(8., -2. - max(measured(file)['truePeakDBTP'] for file in (a, b)))
    checksum = pair(a, b, listening, 32 * 60 / 130, boost)
    a.unlink()
    b.unlink()
    return {'maxMonoFoldDifferenceFS': fold / 2, 'subSideReductionDB': low_a - low_b,
            'upperSideChangeDB': high_b - high_a, 'bassPreviewSHA256': checksum}


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('app', type=Path)
    cli.add_argument('unpack', type=Path)
    cli.add_argument('output', type=Path)
    args = cli.parse_args()
    output = args.output.resolve()
    names = {'pack': ('Example Projects', 'Blind Corner - Turnaround study.undercutpack'),
             'pickup': ('Listening examples', 'Blind Corner - Forward then reversed pickup.mp3'),
             'bass': ('Listening examples', 'Blind Corner - Full-field then anchored bass.mp3'),
             'receipt': ('Qualification', 'Blind Corner Turnaround qualification.json')}
    paths = {key: output / folder / name for key, (folder, name) in names.items()}
    for path in paths.values():
        path.parent.mkdir(exist_ok=True, parents=True)
        require(not path.exists(), 'Choose new turnaround study outputs')
    with TemporaryDirectory(prefix='turnaround-', dir=output) as scratch:
        work = Path(scratch)
        preset = output / 'Factory presets/Pendulum Pan/06 Anchored sway.vstpreset'
        forward, flipped, scene, bass_index, frames = arrange(args.app, work, preset)
        a, b = work / 'Original mix.wav', work / 'Reverse pickup mix.wav'
        render(args.app, forward, a)
        render(args.app, flipped, b)
        hashes = [pcm_hash(path, riff(path)) for path in (a, b)]
        require(hashes[0] != hashes[1], 'The newly reversed pickup did not change the recorded mix')
        pickup_preview, bass_preview = (work / paths[key].name for key in ('pickup', 'bass'))
        pickup_sha = pair(a, b, pickup_preview, 16 * 60 / 130)
        a.unlink()
        b.unlink()
        anchor = check_anchor(args.app, flipped, scene, bass_index, work, bass_preview)
        package = work / paths['pack'].name
        run([args.app, '--pack-project', flipped, '--working', '--output', package])
        run([args.unpack, 'verify', package])
        restored = work / 'Restored'
        run([args.unpack, 'extract', package, restored])
        require((restored / flipped.name).is_file() and (restored / forward.name).is_file() and
                any((restored / 'Versions').rglob('*Before reversal*.undercutversion')), 'The portable edit lost its editable original')
        render(args.app, restored / flipped.name, b)
        require(pcm_hash(b, riff(b)) == hashes[1], 'Portable turnaround changed the reversed mix')
        receipt = work / paths['receipt'].name
        write(receipt, {'appSHA256': sha(args.app), 'packagedPresetSHA256': sha(preset), 'packageSHA256': sha(package),
                        'pickupPreviewSHA256': pickup_sha, 'reversedNativeFrames': frames, 'reverseSampleExact': True,
                        'portableMixPCM': hashes[1], 'forwardMixPCM': hashes[0], **anchor})
        for key, file in (('pack', package), ('pickup', pickup_preview), ('bass', bass_preview), ('receipt', receipt)):
            file.rename(paths[key])
    print(f'Verified a {frames:,}-frame stereo reversal, portable replay and anchored bass.')


if __name__ == '__main__':
    main()
