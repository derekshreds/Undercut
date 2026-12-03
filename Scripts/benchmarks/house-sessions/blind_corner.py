#!/usr/bin/env python3
"""Qualify the full Blind Corner arrangement, portable recall and ducked return."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory

from originals import notes
from verify import (change_parameter, check_midi, guide, load, measured, pcm_hash, require, riff, run, sha,
                    slot_state, write)


def inspect(project, scene):
    require((scene['name'], scene['bars'], scene['bpm'], scene['loopStart'], scene['loopEnd']) ==
            ('Blind Corner', 64, 130, 128, 160), 'Arrangement or first hook range changed')
    chapters = guide(project, scene)
    tracks = {track['name']: (i + 1, track) for i, track in enumerate(scene['tracks'])}
    _, kick = tracks['Rubber kick']
    _, floor = tracks['G floor']
    _, ripple = tracks['Rubber bass']
    _, bus = tracks['Bass bus']
    _, breaths = tracks['Gate breaths']
    _, chords = tracks['Grain chords']
    wet_index, wet = tracks['Concrete plate']
    _, echo = tracks['Afterimage']
    _, reply = tracks['Valve replies']
    beats = [clip['beat'] for clip in kick['clips']]
    require(len(beats) > 200 and all(beat.is_integer() for beat in map(float, beats)), 'Kick pulse drifted')
    late = sum(.009 <= abs(beat - round(beat * 4) / 4) <= .07 for beat, _ in notes(floor))
    require(late > 110 and floor['pan'] == 0. and floor['outputId'] == bus['id'] and
            bus['inserts'][0]['sidechainTrackId'] == kick['id'], 'Bass timing, mono center or kick key was lost')
    require(b'Saw lift' in slot_state(ripple['instrumentPlugin'], project) and
            any(lane['parameterId'] == 'macro1' and max(point['value'] for point in lane['points']) > .8
                for lane in ripple['parameterLanes']), 'Missing the written, named saw lift')
    require(wet['type'] == 'return' and all(track['sends'][0]['targetId'] == wet['id'] for track in (breaths, chords))
            and reply['sends'][0]['targetId'] == echo['id'] and len(reply['sends'][0]['automation']) > 25,
            'The plate or swung delay lost its project routing')
    return wet_index, {'quarterNoteKickHits': len(beats), 'offsetBassNotes': late, 'productionChapters': chapters}


def make_previews(app, project, initial, wet_index, work):
    # Overwrite only the audition manifest’s range and Halo ducking amount.
    alternate = deepcopy(initial)
    alternate['loopStart'], alternate['loopEnd'] = 160, 192
    ducked = project / 'Wet audition.undercut'
    write(ducked, alternate)
    change_parameter(alternate['tracks'][wet_index - 1]['inserts'][0], project, 'ducking', 14., 0.)
    plain = project / 'Wet audition without ducking.undercut'
    write(plain, alternate)
    a, b = work / 'Plain wet.wav', work / 'Ducked wet.wav'
    for manifest, target in ((plain, a), (ducked, b)):
        run([app, '--render-project', manifest, '--loop-range', '--stem', wet_index, '--render-bits', '32',
             '--tail-seconds', 0, '--output', target])
        manifest.unlink()
    measurements = [measured(path) for path in (a, b)]
    metrics = dict(zip(('duckingOff', 'duckingOn'), measurements))
    require(measurements[0]['rmsDBFS'] - measurements[1]['rmsDBFS'] > .8,
            'Ducked Halo did not open space during the actual return phrase')
    checksum = [pcm_hash(path, riff(path)) for path in (a, b)]
    require(checksum[0] != checksum[1] and riff(a)['frames'] == riff(b)['frames'], 'Halo audition did not change on the same grid')
    volume = min(15., -2. - max(item['truePeakDBTP'] for item in measurements))
    duration = 32 * 60 / 130
    af = (f'volume={volume:.3f}dB,afade=t=out:st={duration - .025:.7f}:d=0.025')
    graph = f'[0:a]{af}[a];[1:a]{af}[b];[2:a]atrim=duration=0.65[gap];[a][gap][b]concat=n=3:v=0:a=1[mix]'
    preview = work / 'Blind Corner - Plate without and with ducking.mp3'
    run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', a, '-i', b, '-f', 'lavfi', '-i',
         'anullsrc=r=48000:cl=stereo', '-filter_complex', graph, '-map', '[mix]', '-c:a', 'libmp3lame',
         '-b:a', '320k', '-metadata', 'title=Blind Corner - Plate without and with ducking', preview])
    require(measured(preview)['truePeakDBTP'] < 0., 'Encoded return preview clips')
    a.unlink()
    b.unlink()
    return preview, {'wetStemMeasurements': metrics, 'wetStemPCM': checksum, 'previewSHA256': sha(preview)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    output = args.output.resolve()
    paths = {name: output / name for name in ('Example Projects', 'Listening examples', 'Qualification')}
    for directory in paths.values():
        directory.mkdir(parents=True, exist_ok=True)
    names = {'package': ('Example Projects', 'Blind Corner.undercutpack'),
             'master': ('Listening examples', 'Blind Corner.mp3'),
             'plate': ('Listening examples', 'Blind Corner - Plate without and with ducking.mp3'),
             'proof': ('Qualification', 'Blind Corner qualification.json')}
    destinations = {key: paths[directory] / name for key, (directory, name) in names.items()}
    require(not any(path.exists() for path in destinations.values()), 'Choose an unused output location')
    with TemporaryDirectory(prefix='blind-corner-', dir=output) as temporary:
        work = Path(temporary)
        project = work / 'Blind Corner'
        run([args.app, '--create-demo', project, '--blind-corner'])
        manifest = project / 'Session.undercut'
        scene = load(manifest)
        wet_index, score = inspect(project, scene)
        midi = check_midi(project, scene, args.app, work)
        master, stereo_file = work / 'Master.wav', work / 'Stereo.json'
        run([args.app, '--render-project', manifest, '--output', master, '--stereo-report', stereo_file])
        info = riff(master)
        rendered = pcm_hash(master, info)
        metrics, stereo = measured(master), load(stereo_file)
        require(info['rate'] == 48000 and info['bits'] == 24 and info['channels'] == 2 and
                abs(info['frames'] / 48000 - (256 * 60 / 130 + 2.4)) < .001,
                'Master sample format or tail range differs from the arrangement')
        require(-19. <= metrics['integratedLUFS'] <= -9. and metrics['truePeakDBTP'] < -.7,
                f'Master levels are outside the delivery range: {metrics}')
        require(stereo['bassUnder120Hz']['monoLossDb'] < .25, 'Sub weight is unstable in mono')
        encoded = work / destinations['master'].name
        run(['ffmpeg', '-v', 'error', '-n', '-nostdin', '-i', master, '-c:a', 'libmp3lame', '-b:a', '320k',
             '-metadata', 'title=Blind Corner', encoded])
        require(measured(encoded)['truePeakDBTP'] < 0., 'Encoded master clips')
        master.unlink()
        preview, plate = make_previews(args.app, project, scene, wet_index, work)

        packed, restored, recalled = work / destinations['package'].name, work / 'Restored', work / 'Recalled.wav'
        run([args.app, '--pack-project', manifest, '--working', '--output', packed])
        run([args.unpack, 'verify', packed])
        run([args.unpack, 'extract', packed, restored])
        copy = restored / manifest.name
        require(copy.read_bytes() == manifest.read_bytes(), 'Portable transfer changed the saved arrangement')
        run([args.app, '--render-project', copy, '--output', recalled])
        require(pcm_hash(recalled, riff(recalled)) == rendered, 'Transferred master changed audio')
        report = work / destinations['proof'].name
        write(report, {'appSHA256': sha(args.app), 'bars': scene['bars'], 'bpm': scene['bpm'], 'frames': info['frames'],
                       'score': score, 'midi': midi, 'master': metrics, 'stereo': stereo, 'masterPCM': rendered,
                       'identicalPortableRecall': True, 'packageSHA256': sha(packed),
                       'encodedMasterSHA256': sha(encoded), **plate})
        for key, file in (('package', packed), ('master', encoded), ('plate', preview), ('proof', report)):
            file.rename(destinations[key])
    print(f'Verified Blind Corner full stereo master and portable replay, {info["frames"]:,} frames.')


if __name__ == '__main__':
    main()
