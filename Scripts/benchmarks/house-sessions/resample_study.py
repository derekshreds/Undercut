#!/usr/bin/env python3
"""Verify a channel print and turn a slice of it into a Blind Corner pickup."""
import argparse
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from uuid import uuid4

from swing_edit import render
from turnaround import pair
from verify import change_parameter, load, measured, pcm_hash, require, riff, run, sha, write


def print_bass(app, work):
    project = work / 'Blind Corner - Resample study'
    run([app, '--create-demo', project, '--blind-corner'])
    original = project / 'Session.undercut'
    scene = load(original)
    scene['name'] = 'Blind Corner - Resample study'
    tracks = {track['name']: (i + 1, track) for i, track in enumerate(scene['tracks'])}
    index, bass = tracks['Rubber bass']
    chorus = deepcopy(tracks['Grain chords'][1]['inserts'][0])
    chorus['instanceId'] = uuid4().hex
    change_parameter(chorus, project, 'mix', 33., 44.)
    bass['postFx'].append(chorus)
    write(original, scene)

    printed = project / 'Blind Corner - Printed bass.undercut'
    run([app, '--print-channel', original, '--track', index, '--loop-range', '--tail-seconds', .6, '--output', printed])
    changed = load(printed)
    strip = changed['tracks'][index]
    clip = strip['clips'][0]
    require(changed['tracks'][index - 1] == bass and strip['type'] == 'audio' and strip['mute'] and
            strip['gain'] == 1. and strip['outputId'] == bass['outputId'] and not strip['inserts'] and not strip['postFx'] and
            clip['beat'] == scene['loopStart'] and clip['timeLocked'] and clip['file'].startswith('Sources/Channel prints/'),
            'The channel print lost the original or duplicated its effects')
    wave = project / clip['file']
    audio = riff(wave)
    require(audio['format'] == 3 and audio['rate'] == 48000 and audio['channels'] == 2 and audio['bits'] == 32 and
            abs(audio['frames'] / 48000 - (32 * 60 / 130 + .6)) < .0001, 'Wrong clip range, format or effect tail')
    reference = work / 'Isolated channel reference.wav'
    run([app, '--render-project', original, '--loop-range', '--stem', index, '--render-bits', 32,
         '--tail-seconds', .6, '--output', reference])
    digest = pcm_hash(wave, audio)
    require(pcm_hash(reference, riff(reference)) == digest and measured(wave)['rmsDBFS'] > -35,
            'Printed bass differs from the rendered channel or lost its notes')
    reference.unlink()
    unprinted, printed_preview = work / 'Mix before print.wav', work / 'Mix after print.wav'
    render(app, original, unprinted)
    render(app, printed, printed_preview)
    require(pcm_hash(unprinted, riff(unprinted)) == pcm_hash(printed_preview, riff(printed_preview)),
            'Adding a muted print changed the playing mix')
    unprinted.unlink()
    printed_preview.unlink()
    return original, printed, changed, index, audio['frames'], digest


def edit_pickup(app, work, printed, scene, index):
    project = printed.parent
    baseline = project / 'Blind Corner - Before pickup.undercut'
    scene['loopStart'], scene['loopEnd'] = 120, 136
    write(baseline, scene)
    sliced = project / 'Blind Corner - Bass slice.undercut'
    strip = deepcopy(scene['tracks'][index])
    strip['id'] = uuid4().hex
    strip['name'] = 'Bass pickup'
    strip['mute'] = False
    strip['gain'] = .83
    clip = strip['clips'][0]
    clip['id'] = uuid4().hex
    clip['name'] = 'Saw slice from the audio print'
    clip['beat'] = 126.94
    clip['length'] = .88
    clip['offset'] = 27.48 * 60 / 130
    clip['gainStage'] = {'trimDb': -2.0, 'viewStart': 0., 'muted': False, 'inverted': False, 'bypassed': False,
                         'fadeIn': {'start': 0., 'end': .025, 'law': 0, 'timeline': True},
                         'fadeOut': {'start': .79, 'end': .88, 'law': 0, 'timeline': True}}
    scene['tracks'].insert(index + 1, strip)
    write(sliced, scene)
    edited = project / 'Blind Corner - Resampled pickup.undercut'
    run([app, '--reverse-clip', sliced, '--track', index + 2, '--clip', 1, '--output', edited])
    out = load(edited)
    target = out['tracks'][index + 1]
    require(target['outputId'] == scene['tracks'][index]['outputId'] and target['clips'][0]['file'].startswith('Sources/Reversed/'),
            'Pickup did not use the collected reverse print on the original bus')
    guide = load(project / 'Guides/Production.json')
    guide['name'] = scene['name']
    write(project / 'Guides/Production.json', guide)
    guide['manifest'] = edited.name
    guide['chapters'].insert(3, {
        'id': uuid4().hex, 'title': 'Print the rise',
        'body': 'The muted Rubber bass print is the instrument through its post-fader chorus. The separate Bass pickup clip is a slice of the lifted saw reversed into the downbeat. Solo it to hear where the printed note breathes.',
        'startBeat': 120, 'endBeat': 136, 'tracks': [target['id']],
        'focusTrack': target['id'], 'instance': '', 'parameter': ''
    })
    write(project / 'Guides' / (edited.stem + ' - Production.json'), guide)
    a, b = work / 'A.wav', work / 'B.wav'
    render(app, baseline, a)
    render(app, edited, b)
    before, after = (pcm_hash(wav, riff(wav)) for wav in (a, b))
    require(before != after, 'The pickup did not reach the mix')
    preview = work / 'Blind Corner - Resampled pickup AB.mp3'
    checksum = pair(a, b, preview, 16 * 60 / 130)
    a.unlink()
    b.unlink()
    return edited, after, preview, checksum


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('unpack', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    output = args.output.resolve()
    outputs = {'project': output / 'Example Projects/Blind Corner - Resample study.undercutpack',
               'preview': output / 'Listening examples/Blind Corner - Resampled pickup AB.mp3',
               'receipt': output / 'Qualification/Blind Corner Resample qualification.json'}
    for target in outputs.values():
        target.parent.mkdir(exist_ok=True, parents=True)
        require(not target.exists(), 'Choose new resample study outputs')
    with TemporaryDirectory(prefix='resample-', dir=output) as scratch:
        work = Path(scratch)
        original, printed, scene, index, frames, digest = print_bass(args.app, work)
        edited, after, preview, preview_sha = edit_pickup(args.app, work, printed, scene, index)
        pack = work / outputs['project'].name
        run([args.app, '--pack-project', edited, '--working', '--output', pack])
        run([args.unpack, 'verify', pack])
        restored = work / 'Restored'
        run([args.unpack, 'extract', pack, restored])
        require((restored / original.name).is_file() and (restored / printed.name).is_file(), 'Portable project lost its original')
        restored_wav = restored / scene['tracks'][index]['clips'][0]['file']
        require(pcm_hash(restored_wav, riff(restored_wav)) == digest, 'Channel print changed on transfer')
        mix = work / 'Relocated mix.wav'
        render(args.app, restored / edited.name, mix)
        require(pcm_hash(mix, riff(mix)) == after, 'Relocated resample mix changed')
        receipt = work / outputs['receipt'].name
        write(receipt, {'appSHA256': sha(args.app), 'packageSHA256': sha(pack), 'previewSHA256': preview_sha,
                        'channelPrintFrames': frames, 'renderedChannelPCM': digest, 'renderedPickupPCM': after,
                        'printMatchesIndependentChannelRender': True, 'mutedPrintLeavesMixIdentical': True,
                        'editReproducesAfterTransfer': True})
        for key, file in (('project', pack), ('preview', preview), ('receipt', receipt)):
            file.rename(outputs[key])
    print(f'Verified {frames:,} frames of channel audio and the relocated reversed bass pickup.')


if __name__ == '__main__':
    main()
