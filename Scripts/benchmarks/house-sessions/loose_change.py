#!/usr/bin/env python3
"""Qualify the Loose Change bass pocket, Alloy Drive envelope and Working package."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from counterweight_low_ripple import band_db, make_pair
from originals import notes
from slip_angle_width import renderable_revision
from swing_edit import render, wav_samples
from verify import check_midi, guide, load, measured, pcm_hash, require, riff, run, sha, write


TITLE = 'Loose Change'
BPM = 125
RATE = 48000
LOOP = (32, 48)
FRAMES = round((LOOP[1] - LOOP[0]) * 60 * RATE / BPM)
DEPTH = 'driveEnvelopeDepth'


def channel_map(scene):
    return {track['name']: (index + 1, track) for index, track in enumerate(scene['tracks'])}


def saved_parked(project, scene):
    versions = list((project / 'Versions/Session.undercut saves').glob('*.undercutversion'))
    require(len(versions) == 1 and 'Drive envelope parked' in versions[0].name,
            'The saved parked Drive envelope comparison is missing')
    baseline = deepcopy(scene)
    bass = channel_map(baseline)['Bass body'][1]
    bass['parameterLanes'] = [lane for lane in bass['parameterLanes'] if lane['parameterId'] != DEPTH]
    require(baseline == load(versions[0]), 'The comparison changes more than the Drive envelope lane')
    return versions[0]


def score_proof(project, scene, tracks):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            (TITLE, 16, BPM, *LOOP), 'The study changed form or tempo')
    kick, clap, hats, floor, saw, body = (tracks[name][1] for name in (
        'Rubber kick', 'Dry hands', 'Wire brush', 'Mono floor', 'Low saw phrase', 'Bass body'))
    grid = [clip['beat'] for clip in kick['clips']]
    require(grid == [beat for beat in range(64) if beat not in (31, 63)] and
            kick['pan'] == floor['pan'] == clap['pan'] == 0 and
            floor['inserts'][0]['sidechainTrackId'] == kick['id'], 'The on-grid kick or centered floor changed')
    phrases = [(beat, note) for beat, note in notes(saw)]
    pitches = {note['pitch'] for _, note in phrases}
    weak = sum(.02 < beat - round(beat * 4) / 4 < .06 and note['velocity'] < .83 for beat, note in phrases)
    straight_hats = sum(clip['beat'] % 1. == .5 for clip in hats['clips'])
    require(pitches == {28, 30, 32, 33, 35, 37} and weak >= 14 and straight_hats >= 48 and
            any(beat == LOOP[0] + .512 and note['pitch'] == 30 for beat, note in phrases) and
            not any(31 <= beat < 32 for beat, _ in phrases), 'The low F-sharp pocket or deliberate gap changed')
    require(saw['outputId'] == body['id'] and body['inserts'][1]['identifier'] == 'saturator' and
            any(lane['parameterId'] == DEPTH and lane['instanceId'] == body['inserts'][1]['instanceId'] and
                lane['enabled'] and any(32 < point['beat'] < 48 and point['value'] > .8 for point in lane['points'])
                for lane in body['parameterLanes']), 'The actual bass-bus effect or its automation is missing')
    samples = list((project / 'Sources/Audio/Loose Change kit').glob('*.wav'))
    require(len(samples) == 4, 'The four original drum prints are missing')
    return {'kickHits': len(grid), 'lateQuietSixteenths': weak, 'straightHats': straight_hats,
            'bassNotes': len(phrases), 'bassPitches': sorted(pitches), 'subRootHz': 440 * 2 ** ((30 - 69) / 12),
            'chapters': guide(project, scene), 'kitSHA256': {path.name: sha(path) for path in sorted(samples)}}


def load_pair(a, b):
    before, after = (wav_samples(path, riff(path)) for path in (a, b))
    require(len(before) == len(after) == 2 * FRAMES, 'Drive envelope changed alignment')
    return before, after


def delta(before, after, start=32., end=48.):
    start_index = 2 * round((start - LOOP[0]) * 60 * RATE / BPM)
    end_index = 2 * round((end - LOOP[0]) * 60 * RATE / BPM)
    power = difference = 0.
    for a, b in zip(before[start_index:end_index], after[start_index:end_index]):
        power += b * b
        difference += (a - b) ** 2
    require(power > .0001, 'A selected bass window is silent')
    return difference / power


def comparisons(app, main, parked, tracks, work):
    a, b = work / 'Parked.wav', work / 'Current.wav'
    for source, wave in ((parked, a), (main, b)):
        render(app, source, wave, tracks['Bass body'][0])
    body_a, body_b = load_pair(a, b)
    body_delta = delta(body_a, body_b)
    short_before = delta(body_a, body_b, 33.348, 33.422)
    held_after = delta(body_a, body_b, 38.89, 39.15)
    require(body_delta > .008 and held_after > short_before * 1.20,
            f'The drive must color the held note beyond the short pickup: {body_delta}, {held_after}, {short_before}')
    a.unlink()
    b.unlink()

    anchors = {}
    for name in ('Rubber kick', 'Mono floor'):
        for source, wave in ((parked, a), (main, b)):
            render(app, source, wave, tracks[name][0])
        digest = pcm_hash(a, riff(a))
        require(digest == pcm_hash(b, riff(b)) and measured(b)['rmsDBFS'] > -50,
                f'The drive changed or removed the independent {name}')
        anchors[name] = digest
        a.unlink()
        b.unlink()

    render(app, main, b, tracks['Dry hands'][0])
    clap_sub = band_db(b, None, 115)
    clap_body = band_db(b, 160, 2000)
    require(clap_body > clap_sub + 10., 'The dry clap occupies too much of the sub range')
    b.unlink()

    for source, wave in ((parked, a), (main, b)):
        render(app, source, wave)
    full_delta = delta(*load_pair(a, b))
    require(full_delta > .00025, f'Drive envelope is buried in the whole groove: {full_delta}')
    preview = work / f'{TITLE} - Drive envelope A-B.mp3'
    playback = make_pair(a, b, preview, -14., frames=FRAMES)
    parked_pcm = pcm_hash(a, riff(a))
    a.unlink()
    b.unlink()
    return preview, parked_pcm, {'bodyRelativeDifference': body_delta, 'mixRelativeDifference': full_delta,
        'heldNoteDifference': held_after, 'shortPickupDifference': short_before, 'anchorPCM': anchors,
        'clapBodyOverSubDB': clap_body - clap_sub, 'playback': playback}


def qualify(app, unpack, stage):
    folders = {name: stage / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for folder in folders.values():
        folder.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='loose-change-', dir=stage) as temporary:
        work = Path(temporary)
        project = work / TITLE
        app_hash = sha(app)
        run([app, '--create-demo', project, '--loose-change'])
        main = project / 'Session.undercut'
        scene = load(main)
        tracks = channel_map(scene)
        score = score_proof(project, scene, tracks)
        midi = check_midi(project, scene, app, work)
        prior = saved_parked(project, scene)
        with renderable_revision(project, prior) as parked:
            preview, parked_pcm, effects = comparisons(app, main, parked, tracks, work)

        master = work / 'Master.wav'
        stereo = work / 'Stereo.json'
        run([app, '--render-project', main, '--output', master, '--stereo-report', stereo])
        info, levels, stereo_data = riff(master), measured(master), load(stereo)
        frames = round((64 * 60 / BPM + .8) * RATE)
        require((info['format'], info['channels'], info['rate'], info['bits'], info['frames']) ==
                (1, 2, RATE, 24, frames), 'The full study changed delivery format')
        low = band_db(master, 40, 115)
        body = band_db(master, 115, 800)
        top = band_db(master, 2000, None)
        require(-18 < levels['integratedLUFS'] < -9 and levels['truePeakDBTP'] <= -.7 and
                stereo_data['bassUnder120Hz']['monoLossDb'] < .20 and body > top + 5. and low > -24.,
                f'The full study lost its low-end balance or headroom: {levels}, {low}, {body}, {top}')
        master_pcm = pcm_hash(master, info)
        listen = work / f'{TITLE}.mp3'
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame',
             '-b:a', '320k', '-metadata', f'title={TITLE}', listen])
        require(measured(listen)['truePeakDBTP'] < 0., 'The encoded study is clipping')
        master.unlink()

        package = work / f'{TITLE}.undercutpack'
        run([app, '--pack-project', main, '--working', '--output', package])
        run([unpack, 'verify', package])
        extracted = work / 'Working extract'
        run([unpack, 'extract', package, extracted])
        restored = extracted / 'Session.undercut'
        restored_prior = saved_parked(extracted, load(restored))
        require(sha(restored_prior) == sha(prior), 'The portable archive altered the parked comparison')
        with renderable_revision(extracted, restored_prior) as parked:
            render(app, parked, master)
            require(pcm_hash(master, riff(master)) == parked_pcm, 'The parked groove changed on recall')
            master.unlink()
        run([app, '--render-project', restored, '--output', master])
        require(pcm_hash(master, riff(master)) == master_pcm and sha(app) == app_hash,
                'Portable recall or a changed app altered the master')
        master.unlink()

        receipt = work / f'{TITLE} qualification.json'
        write(receipt, {'appSHA256': app_hash, 'packageSHA256': sha(package), 'frames': frames, 'dropFrames': FRAMES,
                        'master': levels, 'masterStereo': stereo_data, 'masterPCM': master_pcm,
                        'masterBandsDBFS': {'40To115Hz': low, '115To800Hz': body, 'above2000Hz': top},
                        'identicalPortableRecall': True, 'score': score, 'midi': midi, 'effects': effects,
                        'history': {'relativePath': prior.relative_to(project).as_posix(), 'sha256': sha(prior),
                                    'dropPCM': parked_pcm, 'identicalPortableRecall': True},
                        'listeningSHA256': {path.name: sha(path) for path in (listen, preview)}})
        outputs = [(package, folders['Example Projects'] / package.name),
                   (receipt, folders['Qualification'] / receipt.name)]
        outputs.extend((path, folders['Listening examples'] / path.name) for path in (listen, preview))
        require(not any(destination.exists() for _, destination in outputs), 'Choose new Loose Change outputs')
        for path, destination in outputs:
            path.rename(destination)
    print(f'Passed {frames:,} Loose Change master frames, the offbeat bass groove, envelope response, '
          'unchanged kick and sub, matched full-mix comparison and both portable recalls.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    qualify(args.app.resolve(), args.unpack.resolve(), args.stage.resolve())
