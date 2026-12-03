#!/usr/bin/env python3
"""Verify clip reassignment, Echo Hold and Vector Grid timing on Service Entrance."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from uuid import uuid4

from swing_edit import render
from turnaround import pair
from verify import change_parameter, load, measured, pcm_hash, require, riff, run, sha, write


def arrange(app, work):
    project = work / 'Service Entrance - Hold and Grid'
    run([app, '--create-demo', project, '--service-entrance'])
    first = project / 'Session.undercut'
    session = load(first)
    session['name'] = 'Service Entrance - Hold and Grid'
    chosen = {t['name']: (i + 1, t) for i, t in enumerate(session['tracks'])}
    source_index, source = chosen['Latch taps']
    _, regular_echo = chosen['Latch echo']
    rail_index, _ = chosen['Rail bass']
    clip_number, sound = next((i + 1, clip) for i, clip in enumerate(source['clips'])
                              if 103.28 < clip['beat'] < 103.30 and clip['name'] == 'Hinge')
    echo_track = deepcopy(regular_echo)
    echo_track['id'], echo_track['name'], echo_track['gain'] = uuid4().hex, 'Echo hold', 1.07
    echo_track['sends'] = []
    effect = echo_track['inserts'][0]
    effect['instanceId'] = uuid4().hex
    change_parameter(effect, project, 'feedback', 34., 48.)
    echo_track['parameterLanes'] = [{
        'id': uuid4().hex, 'instanceId': effect['instanceId'], 'parameterId': 'hold',
        'parameterName': 'Hold', 'deviceName': 'Echo Delay', 'parameterIndex': 15,
        'initialValue': 0., 'enabled': True, 'discrete': True,
        'points': [{'beat': 0., 'value': 0., 'curve': 'hold'},
                   {'beat': sound['beat'] + .61, 'value': 1., 'curve': 'hold'},
                   {'beat': 110., 'value': 0., 'curve': 'hold'}]
    }]
    trigger = deepcopy(source)
    trigger['id'], trigger['name'], trigger['clips'] = uuid4().hex, 'Hold trigger', []
    trigger['sends'] = [{'targetId': echo_track['id'], 'gain': .76, 'preFader': False,
                         'enabled': True, 'automation': []}]
    session['tracks'].extend((trigger, echo_track))
    echo_index = len(session['tracks'])
    session['loopStart'], session['loopEnd'] = 100, 116
    write(first, session)
    moved = project / 'Service Entrance - Hold and Grid.undercut'
    run([app, '--move-clip-to-track', first, '--track', source_index, '--clip', clip_number,
         '--to-track', echo_index - 1, '--output', moved])
    scene = load(moved)
    receiving = scene['tracks'][echo_index - 2]
    require(len(receiving['clips']) == 1 and receiving['clips'][0] == sound and
            all(clip['id'] != sound['id'] for clip in scene['tracks'][source_index - 1]['clips']),
            'Track reassignment changed the clip or kept a duplicate')
    rail = scene['tracks'][rail_index - 1]
    change_parameter(rail['instrumentPlugin'], project, 'voiceLfoSync', 5., 8.)
    change_parameter(rail['instrumentPlugin'], project, 'voiceLfoPhase', 0., 90.)
    change_parameter(rail['instrumentPlugin'], project, 'voiceLfoAnchor', 0., 1.)
    write(moved, scene)

    guide_file = project / 'Guides/Production.json'
    notes = load(guide_file)
    notes['name'] = scene['name']
    write(guide_file, notes)
    notes['manifest'] = moved.name
    notes['chapters'].extend([
        {'id': uuid4().hex, 'title': 'Hold a latch reply',
         'body': 'One latch clip is on a dedicated track feeding this return. The envelope latches its echo through the gap, then releases it into the next phrase.',
         'startBeat': 100, 'endBeat': 116, 'tracks': [trigger['id'], echo_track['id']], 'focusTrack': echo_track['id'],
         'instance': effect['instanceId'], 'parameter': 'hold'},
        {'id': uuid4().hex, 'title': 'Set the rail on the grid',
         'body': 'The quarter-note Voice LFO follows the transport, with its start advanced by 90 degrees. The offbeat bass notes meet a repeatable part of the filter sweep.',
         'startBeat': 128, 'endBeat': 144, 'tracks': [rail['id']], 'focusTrack': rail['id'],
         'instance': rail['instrumentPlugin']['instanceId'], 'parameter': 'voiceLfoAnchor'}
    ])
    write(project / 'Guides' / (moved.stem + ' - Production.json'), notes)
    return moved, scene, rail_index, echo_index


def previews(app, session, scene, rail, echo, work):
    project = session.parent
    unheld = project / 'Service Entrance - Ordinary echo.undercut'
    ordinary = deepcopy(scene)
    ordinary['tracks'][echo - 1]['parameterLanes'] = []
    write(unheld, ordinary)
    a, b = work / 'A.wav', work / 'B.wav'
    for manifest, audio in ((unheld, a), (session, b)):
        render(app, manifest, audio, echo)
    normal, held = (measured(wave, 5.2 * 60 / 128, 3.2 * 60 / 128)['rmsDBFS'] for wave in (a, b))
    require(held is not None and held > -55. and (normal is None or held - normal > 8.),
            f'Hold failed to extend the real percussion echo: ordinary {normal}, held {held}')
    hold = work / 'Service Entrance - Ordinary then held echoes.mp3'
    hold_digest = pair(a, b, hold, 16 * 60 / 128, min(8., -2. - max(measured(w)['truePeakDBTP'] for w in (a, b))))
    a.unlink()
    b.unlink()

    grid_session = deepcopy(scene)
    grid_session['loopStart'], grid_session['loopEnd'] = 128, 144
    grid = project / 'Grid audition.undercut'
    per_note = project / 'Note audition.undercut'
    write(grid, grid_session)
    change_parameter(grid_session['tracks'][rail - 1]['instrumentPlugin'], project, 'voiceLfoAnchor', 1., 0.)
    write(per_note, grid_session)
    render(app, per_note, a, rail)
    render(app, grid, b, rail)
    hashes = [pcm_hash(wave, riff(wave)) for wave in (a, b)]
    require(hashes[0] != hashes[1] and riff(a)['frames'] == riff(b)['frames'], 'Grid phase did not change the rendered phrase')
    lfo = work / 'Service Entrance - Note then grid LFO.mp3'
    lfo_digest = pair(a, b, lfo, 16 * 60 / 128, min(7., -2. - max(measured(w)['truePeakDBTP'] for w in (a, b))))
    for f in (a, b, grid, per_note):
        f.unlink()
    return {hold: hold_digest, lfo: lfo_digest}, {'ordinaryTailDBFS': normal, 'heldTailDBFS': held, 'noteThenGridPCM': hashes}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    output = args.output.resolve()
    projects, listening, reports = (output / name for name in ('Example Projects', 'Listening examples', 'Qualification'))
    for directory in (projects, listening, reports):
        directory.mkdir(exist_ok=True, parents=True)
    pack = projects / 'Service Entrance - Hold and Grid.undercutpack'
    receipt = reports / 'Service Entrance Hold and Grid qualification.json'
    require(not pack.exists() and not receipt.exists(), 'Choose new Hold and Grid files')
    with TemporaryDirectory(prefix='hold-grid-', dir=output) as temporary:
        work = Path(temporary)
        manifest, scene, rail, echo = arrange(args.app, work)
        files, metrics = previews(args.app, manifest, scene, rail, echo, work)
        a, b = work / 'Current mix.wav', work / 'Portable mix.wav'
        render(args.app, manifest, a)
        collected = work / pack.name
        run([args.app, '--pack-project', manifest, '--working', '--output', collected])
        run([args.unpack, 'verify', collected])
        restored = work / 'Restored'
        run([args.unpack, 'extract', collected, restored])
        render(args.app, restored / manifest.name, b)
        pcm = pcm_hash(a, riff(a))
        require(pcm == pcm_hash(b, riff(b)), 'Portable held slice or grid mix changed')
        require(not any((listening / p.name).exists() for p in files), 'Choose new audition files')
        proof = work / receipt.name
        write(proof, {'appSHA256': sha(args.app), 'packageSHA256': sha(collected), 'retainedClipID': True,
                      'portablePCM': pcm, 'listeningSHA256': {file.name: digest for file, digest in files.items()}, **metrics})
        for file in files:
            file.rename(listening / file.name)
        collected.rename(pack)
        proof.rename(receipt)
    print('Service Entrance move, extended echo, phase comparison and portable replay verified.')


if __name__ == '__main__':
    main()
