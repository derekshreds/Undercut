"""Create an Undercut example project and check its aligned music, sections and delivery stems."""

import argparse
from contextlib import ExitStack
import json
import math
from pathlib import Path
import subprocess
import wave


def pcm24(data):
    return (int.from_bytes(data[i:i + 3], "little", signed=True) for i in range(0, len(data), 3))


def check_additive_set(premaster, stems):
    with ExitStack() as files:
        master = files.enter_context(wave.open(str(premaster)))
        tracks = [files.enter_context(wave.open(str(path))) for path in stems]
        assert tracks and all(f.getparams() == master.getparams() for f in tracks)
        worst = 0
        for start in range(0, master.getnframes(), 4096):
            count = min(4096, master.getnframes() - start)
            samples = [pcm24(f.readframes(count)) for f in tracks]
            for output, terms in zip(pcm24(master.readframes(count)), zip(*samples)):
                worst = max(worst, abs(output - sum(terms)))
        assert worst <= len(tracks) + 1, f"Master inputs differ from the pre-master by {worst} PCM counts"
        print(f"Sum of {len(tracks)} master input stems versus independent pre-master: {worst} PCM counts maximum")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("destination", type=Path, help="A new example-project directory")
    variants = parser.add_mutually_exclusive_group()
    variants.add_argument("--umbra", action="store_true", help="Create the 72-bar Umbra Circuit dubstep session")
    variants.add_argument("--lantern",action="store_true",help="Create the Lantern clip gain and rider mix")
    variants.add_argument("--night-relay",action="store_true",help="Recover the original Night Relay MIDI loop recording")
    variants.add_argument("--night-takes",action="store_true",help="Create Glass Current with expressive MIDI takes")
    variants.add_argument("--platform",action="store_true",help="Create the Chromatic Transit stereo mastering edit")
    variants.add_argument("--transit",action="store_true",help="Create the Chromatic Transit morph and freeze performance")
    variants.add_argument("--elastic", action="store_true", help="Create the tempo-mapped and transposed Porcelain edit")
    variants.add_argument("--porcelain", action="store_true", help="Create Porcelain Room with spectral, broadband, clean and unprocessed edits")
    variants.add_argument("--conductor",action="store_true",help="Create the Tidal edit with mixed meter, tempo ramps and an elapsed-time audio cue")
    variants.add_argument("--lead-pocket", action="store_true", help="Create the Tidal performance with the Reed lead keyed to a dynamic EQ on the Lantern pad")
    variants.add_argument("--performance", action="store_true", help="Create Glass Current with its collected expressive MIDI and optional local score guides")
    variants.add_argument("--grouped", action="store_true", help="Create the drum and keys bus mix and print its additive delivery set")
    args = parser.parse_args()
    exe, project = args.executable.resolve(), args.destination.resolve()

    def run(*arguments):
        subprocess.run([str(exe), *[str(a) for a in arguments]], check=True)

    run("--create-demo", project, *(["--umbra"] if args.umbra else ["--lantern"] if args.lantern else ["--night-relay"] if args.night_relay else ["--night-takes"] if args.night_takes else ["--platform"] if args.platform else ["--transit"] if args.transit else ["--elastic"] if args.elastic else ["--porcelain"] if args.porcelain else ["--lead-pocket"] if args.lead_pocket else ["--conductor"] if args.conductor else ["--grouped"] if args.grouped else ["--performance"] if args.performance else []))
    manifest = project / "Session.undercut"
    session = json.loads(manifest.read_text(encoding="utf-8"))
    name = session["name"]
    mix = project / "Mixdowns" / f"{name}.wav"
    loop = project / "Mixdowns" / f"{name} - Loop.wav"
    stems = project / "Stems" / f"{name} stems"
    run("--render-project", manifest, "--output", mix, "--report", mix.with_suffix(".measurement.txt"))
    run("--render-project", manifest, "--loop-range", "--tail-seconds", "0", "--output", loop)
    kind = "master-feeds" if args.umbra or args.grouped or args.transit or args.platform else "channels"
    run("--render-project", manifest, "--stem-set", kind, "--output", stems)
    for index, track in enumerate(session["tracks"], 1):
        if track["type"] == "midi" and not args.umbra:
            run("--render-project", manifest, "--midi-track", index,
                "--output", project / "Stems" / f"{track['name']}.mid")

    if args.performance or args.conductor or args.lead_pocket:
        for flags, filename in [(["--track", "1", "--clip", "1"], "Reed lead - Surface.txt"), (["--loop-range"], "Loop score.txt")]:
            guide = project / "Guides" / filename
            run("--score-guide", manifest, *flags, "--output", guide)
            text = guide.read_text(encoding="utf-8-sig")
            assert "MIDI score guide" in text and "Reed lead" in text and len(text.strip()) <= 7200
        pool = [json.loads(path.read_text(encoding="utf-8-sig")) for path in (project/"Grooves").glob("*.undercutgroove")]
        assert any(g["id"]==session["grooves"][0]["id"] and g["slots"]==session["grooves"][0]["slots"] for g in pool)
    rate = session["renderRate"]
    conductor = session.get("conductor",{})
    tempos = [(0.,session["bpm"],False)]
    for event in conductor.get("tempos",[]):
        if event["beat"] == 0: tempos.clear()
        tempos.append((event["beat"],event["bpm"],event.get("rampToNext",False)))
    def frames(beat):
        seconds = 0.
        for i,(at,bpm,ramp) in enumerate(tempos):
            if at >= beat: break
            end = tempos[i+1][0] if i+1<len(tempos) else beat
            span = min(beat,end)-at
            slope = (tempos[i+1][1]-bpm)/(end-at) if ramp and i+1<len(tempos) else 0
            seconds += 60*math.log1p(span*slope/bpm)/slope if slope else span*60/bpm
        return math.floor(seconds*rate+.5)
    bar,at = 0,0.
    bar_length = 4.*conductor.get("numerator",4)/conductor.get("denominator",4)
    for meter in conductor.get("meters",[]):
        if meter["bar"]>session["bars"]:break
        if meter["bar"]>bar:
            at += (meter["bar"]-bar-1)*bar_length+(meter.get("precedingBarBeats") or bar_length)
        bar,bar_length = meter["bar"],4.*meter["numerator"]/meter["denominator"]
    total=at+(session["bars"]-bar)*bar_length
    start = frames(session["songStart"])
    end = frames(session["songEnd"] if session["songEnd"] >= 0 else total)
    loop_start = frames(session["loopStart"])
    loop_end = frames(session["loopEnd"] if session["loopEnd"] >= 0 else total)
    published = json.loads((stems / "Stems.json").read_text(encoding="utf-8"))
    assert published["stemSet"] == kind
    expected = [track for track in session["tracks"] if not (args.umbra or args.grouped or args.transit or args.platform) or not track.get("outputId")]
    assert [t["id"] for t in published["tracks"]] == [t["id"] for t in expected]
    outputs = [stems / t["file"] for t in published["tracks"]]
    tail_frames = math.floor(session.get("exportTailSeconds", 0) * rate + .5)
    for path in [mix, *outputs]:
        with wave.open(str(path)) as audio:
            assert (audio.getnframes(), audio.getnchannels(), audio.getframerate(), audio.getsampwidth()) == (end-start+tail_frames, 2, rate, 3), path
    with wave.open(str(mix)) as left, wave.open(str(loop)) as right:
        assert right.getnframes() == loop_end-loop_start
        left.setpos(loop_start-start)
        assert left.readframes(right.getnframes()) == right.readframes(right.getnframes()), "Loop differs from the same section of the full mix"
    if args.umbra or args.grouped or args.performance or args.conductor or args.lead_pocket or args.porcelain or args.elastic or args.transit or args.platform or args.night_takes or args.night_relay or args.lantern:
        premaster = project / "Mixdowns" / f"{name} - Pre-master.wav"
        run("--render-project", manifest, "--premaster", "--output", premaster)
        if args.umbra or args.grouped or args.transit or args.platform:
            assert published["sameRenderPass"] is True
            pinned = stems / published["preMasterReference"]
            check_additive_set(pinned, outputs)
            with wave.open(str(premaster)) as independent, wave.open(str(pinned)) as simultaneous:
                assert independent.getparams() == simultaneous.getparams()
                assert independent.readframes(end-start+tail_frames) == simultaneous.readframes(end-start+tail_frames), "Deterministic demo pre-master changed between renders"
        else:
            check_additive_set(premaster, outputs)


if __name__ == "__main__":
    main()
