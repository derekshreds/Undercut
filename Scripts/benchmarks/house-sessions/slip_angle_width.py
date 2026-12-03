#!/usr/bin/env python3
"""Qualify Slip Angle's note-dependent width and portable Previous saves comparison."""
import argparse
from contextlib import contextmanager
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from slip_angle import BPM, FRAMES, LOOP, RATE
from swing_edit import render, wav_samples
from turnaround import pair
from verify import guide, load, measured, pcm_hash, require, riff, run, sha, write


TITLE = 'Slip Angle - Width Desk'
DROP = f'{TITLE} - Drop.mp3'
WIDTH = f'{TITLE} - Saw width A-B.mp3'
MIX = f'{TITLE} - Previous save A-B.mp3'
PARAMETER = 'stereoKeyTrack'


def saved_width(project, current):
    versions = list((project / 'Versions/Session.undercut saves').glob('*.undercutversion'))
    require(len(versions) == 1 and 'Width at full spread' in versions[0].stem,
            'The study lost its named Previous saves entry')
    revision = versions[0]
    before = deepcopy(current)
    before_saw = next(track for track in before['tracks'] if track['name'] == 'Corner saw')
    lanes = before_saw['parameterLanes']
    written = [lane for lane in lanes if lane['parameterId'] == PARAMETER]
    require(len(written) == 1 and written[0]['enabled'] and any(
        point['value'] > .95 and LOOP[0] < point['beat'] < LOOP[1] for point in written[0]['points']),
        'The saw is missing its written stereo key tracking')
    before_saw['parameterLanes'] = [lane for lane in lanes if lane['parameterId'] != PARAMETER]
    require(before == load(revision), 'The historical session differs by more than the stereo width lane')
    return revision


@contextmanager
def renderable_revision(root, revision):
    # The CLI uses a manifest beside the media. The Previous saves A/B renderer
    # loads the archived manifest directly and rebases it to the project root.
    manifest = root / 'History for verification.undercut'
    with manifest.open('xb') as writer:
        writer.write(revision.read_bytes())
    try:
        yield manifest
    finally:
        manifest.unlink()


def note_windows(track, lower):
    windows = []
    for at, note in notes(track):
        pitch = note['pitch']
        if not LOOP[0] <= at < LOOP[1] or not (pitch <= 40 if lower else pitch >= 48):
            continue
        # Measure the held portion after the attack, before the release and
        # before the next articulation sets the width of the monophonic saw.
        start = round((at + .30 * note['length'] - LOOP[0]) * RATE * 60 / BPM)
        end = round((at + .80 * note['length'] - LOOP[0]) * RATE * 60 / BPM)
        if 0 <= start < end <= FRAMES:
            windows.append((start, end))
    require(len(windows) >= (8 if lower else 3), 'The phrase lost the pitches needed for its width comparison')
    return windows


def width_energy(audio, windows):
    mid = side = 0.
    for start, end in windows:
        for left, right in zip(audio[start * 2:end * 2:2], audio[start * 2 + 1:end * 2:2]):
            mid += (left + right) ** 2
            side += (left - right) ** 2
    require(mid > .01 and side > 1.e-8, 'The held saw has no measurable center or side signal')
    return side / mid


def capture_width(app, main, prior, index, saw, scratch):
    paths = tuple(scratch / filename for filename in ('Full spread saw.wav', 'Key-tracked saw.wav'))
    for path, session in zip(paths, (prior, main)):
        render(app, session, path, index)
    formats = [riff(path) for path in paths]
    before, after = (wav_samples(path, info) for path, info in zip(paths, formats))
    require(len(before) == len(after) == 2 * FRAMES, 'Stereo key tracking moved the drop')
    energy = sum(sample * sample for sample in before)
    change = sum((a - b) ** 2 for a, b in zip(before, after)) / energy
    mid_error = max(abs((before[i] + before[i + 1]) - (after[i] + after[i + 1])) for i in range(0, len(before), 2)) / 2
    lower, upper = note_windows(saw, True), note_windows(saw, False)
    low_before, low_after = width_energy(before, lower), width_energy(after, lower)
    high_before, high_after = width_energy(before, upper), width_energy(after, upper)
    low_ratio, high_ratio = low_after / low_before, high_after / high_before
    require(change > .004 and low_ratio < .45 and high_ratio > .80 and mid_error < .00002,
            f'The stereo treatment lost its musical contrast ({change:.6f}, {low_ratio:.5f}, '
            f'{high_ratio:.5f}, {mid_error:.8f})')
    preview = scratch / WIDTH
    levels = matched_pair(*paths, preview)
    for path in paths:
        path.unlink()
    return preview, {'relativeDifference': change, 'midPeakError': mid_error,
                     'lowerNotes': len(lower), 'upperNotes': len(upper),
                     'lowerBeforeSideToMid': low_before, 'lowerAfterSideToMid': low_after,
                     'upperBeforeSideToMid': high_before, 'upperAfterSideToMid': high_after,
                     'lowerWidthRatio': low_ratio, 'upperWidthRatio': high_ratio, 'listening': levels}


def matched_pair(a, b, output):
    measurements = [measured(path) for path in (a, b)]
    target = min(row['integratedLUFS'] for row in measurements)
    gains = [target - row['integratedLUFS'] for row in measurements]
    common = min(9., -2. - max(row['truePeakDBTP'] + gain for row, gain in zip(measurements, gains)))
    pair(a, b, output, FRAMES / RATE, gains[0] + common, gains[1] + common)
    return {'A': measurements[0], 'B': measurements[1], 'loudnessMatchingDB': gains, 'commonGainDB': common}


def capture_floor(app, current, historical, index, work):
    a, b = work / 'Full spread floor.wav', work / 'Key-tracked floor.wav'
    render(app, historical, a, index)
    render(app, current, b, index)
    digest = pcm_hash(b, riff(b))
    require(digest == pcm_hash(a, riff(a)) and measured(b)['rmsDBFS'] > -58.,
            'The comparison changed or silenced the independent D floor')
    a.unlink()
    b.unlink()
    return digest


def qualify(app, unpack, destination):
    folders = {name: destination / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in folders.values():
        directory.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='slip-angle-width-', dir=destination) as temporary:
        work = Path(temporary)
        project = work / TITLE
        run([app, '--create-demo', project, '--slip-angle-width'])
        main = project / 'Session.undercut'
        scene = load(main)
        require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
                (TITLE, 64, BPM, *LOOP) and scene['loopEnabled'], 'The study lost the original eight-bar drop')
        tracks = {track['name']: (index + 1, track) for index, track in enumerate(scene['tracks'])}
        saw_index, saw = tracks['Corner saw']
        floor_index, floor = tracks['D floor']
        require(floor['pan'] == 0 and floor['outputId'] == saw['outputId'], 'The original D floor moved')
        chapters = guide(project, scene)
        require(any(chapter.get('parameter') == PARAMETER and chapter.get('automated') and chapter['bars'] == [33, 40]
                    for chapter in chapters), 'The guide missed the automated width control')
        revision = saved_width(project, scene)
        relative_revision = revision.relative_to(project)
        history_sha = sha(revision)
        previous, current = work / 'Previous mix.wav', work / 'Current mix.wav'
        with renderable_revision(project, revision) as prior:
            width_preview, widths = capture_width(app, main, prior, saw_index, saw, work)
            floor_pcm = capture_floor(app, main, prior, floor_index, work)
            render(app, prior, previous)
            render(app, main, current)
        before, after = (riff(path) for path in (previous, current))
        master_pcm, prior_pcm = pcm_hash(current, after), pcm_hash(previous, before)
        require(before['frames'] == after['frames'] == FRAMES and master_pcm != prior_pcm,
                'The Previous saves comparison needs two distinct, aligned mixes')
        mix_preview, drop = work / MIX, work / DROP
        levels = matched_pair(current, previous, mix_preview)
        require(-18. < levels['A']['integratedLUFS'] < -9. and levels['A']['truePeakDBTP'] <= -.7,
                'The study master lost its headroom or listening level')
        run(['ffmpeg', '-v', 'error', '-nostdin', '-i', current, '-c:a', 'libmp3lame', '-b:a', '320k', drop])
        require(measured(drop)['truePeakDBTP'] < 0., 'The encoded drop clips')
        previous.unlink()
        current.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        restored = work / 'Restored'
        run([unpack, 'extract', package, restored])
        recalled = restored / relative_revision
        require(sha(recalled) == history_sha and saved_width(restored, load(restored / main.name)) == recalled,
                'Working extraction changed the Previous save or its width edit')
        render(app, restored / main.name, current)
        with renderable_revision(restored, recalled) as prior:
            render(app, prior, previous)
        require(pcm_hash(current, riff(current)) == master_pcm and pcm_hash(previous, riff(previous)) == prior_pcm,
                'The extracted current and historical arrangements did not reproduce both prints')
        audio = (drop, width_preview, mix_preview)
        report = work / f'{TITLE} qualification.json'
        write(report, {'appSHA256': sha(app), 'packageSHA256': sha(package), 'frames': FRAMES,
                       'masterPCM': master_pcm, 'master': levels['A'], 'floorPCM': floor_pcm,
                       'floorPCMUnchanged': True, 'identicalPortableRecall': True, 'chapters': chapters,
                       'history': {'relativePath': relative_revision.as_posix(), 'sha256': history_sha,
                                   'masterPCM': prior_pcm, 'identicalPortableRecall': True,
                                   'auditionOrder': ['current', 'saved'], 'listening': levels},
                       'effects': {'Stereo key tracking': widths},
                       'listeningSHA256': {path.name: sha(path) for path in audio}})
        outputs = [(path, folders['Listening examples'] / path.name) for path in audio]
        outputs += [(package, folders['Example Projects'] / package.name),
                    (report, folders['Qualification'] / report.name)]
        require(not any(dest.exists() for _, dest in outputs), 'Choose new Width Desk outputs')
        for path, dest in outputs:
            path.rename(dest)
    print(f'Passed {FRAMES:,} aligned width and Previous saves frames, the exact D floor and Working recall.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.destination.resolve())
