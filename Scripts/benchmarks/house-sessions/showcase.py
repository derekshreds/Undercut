#!/usr/bin/env python3
"""Verify the complete Heat Mirage and Night Transfer deliveries and select passages to audition."""

import argparse
from array import array
from fractions import Fraction
import json
from pathlib import Path
import math
import shutil
import sys
import tempfile

from originals import notes
from verify import db, decode, half, load, measured, pcm_hash, require, riff, run, sha, song, write


SHOWCASE = {
    "Heat Mirage": {
        "bars": 104, "tempo": 127, "flag": "--heat-mirage",
        "drums": "Drum bus", "bass": "Low bus", "chords": "Synth bus", "kick": "Thermal kick",
        "bassTrack": "Underflow", "lead": "Mirage saw", "firstHook": "Refraction", "break": "Float",
        "passages": (
            ("Refraction", 0, 8, "First hook and the offbeat bass against the kick"),
            ("Float", 0, 8, "Beatless chords and the slower pulse layer"),
            ("Whiteout", 0, 8, "Held E opening into the rippling saw"),
            ("Heat Mirage", 8, 8, "The changed bass progression beneath the returning melody"),
        ),
    },
    "Night Transfer": {
        "bars": 104, "tempo": 124, "flag": "--night-transfer",
        "drums": "Track bed", "bass": "Sub bus", "chords": "Harmonic bus", "kick": "Axle kick",
        "bassTrack": "Undercarriage", "lead": "Signal saw", "firstHook": "Points", "break": "Between Stations",
        "passages": (
            ("Points", 0, 8, "Saw and glass answers against the rolling bass"),
            ("Between Stations", -2, 6, "Printed reverse sweep into the first chord bloom"),
            ("Green Again", 4, 8, "Build-up into the return and low-end separation"),
            ("Night Transfer", 8, 8, "Octave answers and the alternate turnaround"),
        ),
    },
}


def marker_beats(session):
    return {section["name"]: section["beat"] for section in session["sections"]}


def inspect_score(session, config):
    tracks = {track["name"]: track for track in session["tracks"]}
    kick = tracks[config["kick"]]
    hits = [clip["beat"] for clip in kick["clips"]]
    require(len(hits) >= 250 and all(abs(beat - round(beat)) < 1e-8 for beat in hits),
            f"{session['name']} changed its quarter-note kick foundation")
    bass_notes = notes(tracks[config["bassTrack"]])
    offbeats = sum(abs((beat % 1) - .5) < 1e-8 for beat, _ in bass_notes)
    late = sum(.006 <= abs(beat - round(beat * 4) / 4) <= .04 for beat, _ in bass_notes)
    require(offbeats >= 40 and late >= 20, f"{session['name']} lost its offbeat bass or swung pickups")
    for bus in (config["bass"], config["chords"]):
        require(any(slot.get("sidechainTrackId") == kick["id"] for slot in tracks[bus]["inserts"]),
                f"{bus} lost its kick sidechain")
    for name in (config["bassTrack"], config["lead"]):
        require(any(lane["parameterId"] == "cutoff" and lane["enabled"] and len(lane["points"]) >= 30
                    for lane in tracks[name]["parameterLanes"]), f"{name} lost its written filter phrasing")

    if session["name"] == "Heat Mirage":
        ripple = tracks["Ripple lift"]
        require(any(lane["enabled"] and lane["parameterId"] == "rippleSaw" and
                    any(point["value"] > .95 for point in lane["points"]) for lane in ripple["parameterLanes"]),
                "Heat Mirage lost its played Ripple Saw transition")
    else:
        require(any(clip["file"].endswith("/Reversed signal.wav") for clip in tracks["Signal trace"]["clips"]),
                "Night Transfer lost its reversed lead source")

    first = marker_beats(session)[config["firstHook"]]
    hook = [(round(beat - first, 4), note["pitch"], round(note["length"], 4))
            for beat, note in notes(tracks[config["lead"]]) if first <= beat < first + 32]
    require(len(hook) >= 10 and len({note[1] for note in hook}) >= 4, "First hook lacks its lead phrase")
    return {"quarterAlignedKickHits": len(hits), "offbeatBassNotes": offbeats, "lateBassPickups": late,
            "firstEightBarLeadPhrase": hook}


def qualify_section_markers(project, session, master, full_score):
    chapters = json.loads(run(["ffprobe", "-v", "error", "-show_chapters", "-of", "json", master]).stdout)["chapters"]
    rate = session["renderRate"]
    expected = [(section["name"], half(section["beat"] * 60 * rate / session["bpm"]))
                for section in session["sections"]]
    actual = [(chapter["tags"]["title"], Fraction(chapter["time_base"]) * int(chapter["start"]) * rate)
              for chapter in chapters]
    require(actual == expected, "WAV cue names or source frames differ from the arrangement")
    for midi in (project / "Sources/MIDI" / f"{session['name']} - score.mid", full_score):
        _, division, tracks = decode(midi)
        markers = [(event.payload.decode("utf-8"), event.tick) for event in tracks[0]
                   if event.status == 255 and event.kind == 6]
        require(markers == [(section["name"], half(section["beat"] * division)) for section in session["sections"]],
                f"{midi.name} lost its song section markers")
    return dict(expected)


def qualify_source_audio(project, app, output, flag):
    audio = project / "Sources/Audio"
    files = sorted(path.relative_to(project) for path in audio.rglob("*") if path.suffix.lower() == ".wav")
    require(len(files) >= 6, f"{project.name} is missing its original audio sources")
    with tempfile.TemporaryDirectory(prefix="Undercut original audio ", dir=output) as directory:
        fresh = Path(directory) / "Generated"
        run([app, "--create-demo", fresh, flag])
        regenerated = {path.relative_to(fresh) for path in (fresh / "Sources/Audio").rglob("*")
                       if path.suffix.lower() == ".wav"}
        require(set(files) == regenerated, f"{project.name} source set differs from its native generator")
        hashes = {}
        for relative in files:
            old, new = project / relative, fresh / relative
            digest = pcm_hash(old, riff(old))
            require(digest == pcm_hash(new, riff(new)), f"Generated audio changed for {relative}")
            hashes[relative.as_posix()] = digest
    return hashes


def low_band_mono_loss(master, start, duration):
    raw = run(["ffmpeg", "-nostdin", "-v", "error", "-ss", str(start), "-i", master, "-t", str(duration),
               "-af", "lowpass=f=120:p=2", "-f", "f32le", "-"]).stdout
    samples = array("f")
    samples.frombytes(raw)
    if sys.byteorder != "little":
        samples.byteswap()
    left, right = samples[::2], samples[1::2]
    mid = sum(((a + b) / 2) ** 2 for a, b in zip(left, right))
    stereo = .5 * (sum(a * a for a in left) + sum(b * b for b in right))
    return db(math.sqrt(mid / stereo)) if stereo else None


def audition_passages(project, session, config, output, encode):
    markers = marker_beats(session)
    master = project / "Mixdowns" / (session["name"] + ".wav")
    seconds_per_beat = 60 / session["bpm"]
    results = []
    for number, (marker, offset, bars, description) in enumerate(config["passages"], 1):
        beat = markers[marker] + 4 * offset
        length = 4 * bars
        require(0 <= beat < beat + length <= session["songEnd"], "Listening passage is outside the song")
        start, duration = beat * seconds_per_beat, length * seconds_per_beat
        row = {"firstBar": int(beat / 4) + 1, "lastBar": int((beat + length) / 4),
               "seconds": start, "lengthSeconds": duration, "listenFor": description,
               "audio": measured(master, start, duration)}
        if encode:
            path = output / "Listening" / f"{session['name']} - {number:02d} {marker}.mp3"
            path.parent.mkdir(parents=True, exist_ok=True)
            run(["ffmpeg", "-v", "error", "-nostdin", "-n", "-ss", f"{start:.9f}", "-i", master,
                 "-t", f"{duration:.9f}", "-c:a", "libmp3lame", "-b:a", "256k", path])
            row["auditionFile"] = path.relative_to(output).as_posix()
        results.append(row)
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("app", "projects", "output"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--auditions", action="store_true", help="Also encode the listening passages as MP3 files.")
    options = parser.parse_args()
    app, projects, output = options.app.resolve(), options.projects.resolve(), options.output.resolve()
    require(shutil.which("ffmpeg") and shutil.which("ffprobe"), "FFmpeg and FFprobe are required.")
    app_digest = sha(app)
    output.mkdir(parents=True, exist_ok=False)
    results = {}
    for name, config in SHOWCASE.items():
        print(f"Checking {name}", flush=True)
        project = projects / name
        session = load(project / "Session.undercut")
        require(session["name"] == name, "The project manifest belongs to another song")
        markers = marker_beats(session)
        require(len(markers) == 8 and markers[config["break"]] < markers[name], "The complete song form is missing")
        settings = dict(config, drop=markers[name], breakdown=markers[config["break"]])
        result = song(project, app, output, settings, lambda s: inspect_score(s, config))
        result["regeneratedSourcePCM"] = qualify_source_audio(project, app, output, config["flag"])
        master = project / "Mixdowns" / (name + ".wav")
        result["sectionCueFrames"] = qualify_section_markers(project, session, master,
                                                             output / f"{name} - complete score.mid")
        quarter = 60 / session["bpm"]
        result["returnBelow120HzMonoFoldDB"] = low_band_mono_loss(master, markers[name] * quarter, 32 * quarter)
        result["listeningPassages"] = audition_passages(project, session, config, output, options.auditions)
        results[name] = result
        write(output / (name + ".json"), result)
    def contour(result):
        phrase = result["timing"]["firstEightBarLeadPhrase"]
        first_pitch = phrase[0][1]
        return [(onset, pitch - first_pitch, duration) for onset, pitch, duration in phrase]

    heat, night = results.values()
    require(heat["masterPCMSha256"] != night["masterPCMSha256"] and
            contour(heat) != contour(night),
            "The two deliveries share a master or lead phrase")
    require(sha(app) == app_digest, "The application binary changed during qualification")
    write(output / "Results.json", results)
    write(output / "Run-receipt.json", {"appSHA256": app_digest,
        "manifests": {name: sha(projects / name / "Session.undercut") for name in results},
        "scriptSHA256": sha(Path(__file__)), "sharedCheckerSHA256": sha(Path(__file__).with_name("verify.py")),
        "ffmpeg": run(["ffmpeg", "-version"]).stdout.decode().splitlines()[0]})

    lines = ["# Heat Mirage and Night Transfer", "",
             "Both complete mixes reproduced their delivered PCM from relocated projects. The simultaneous master feeds summed to their pre-master references. The independently decoded MIDI scores matched the editable performances.",
             "", "| Song | Bars / BPM | Full LUFS / dBTP | Breakdown / return LUFS | Return drum / bass / harmony RMS dBFS |",
             "| --- | ---: | ---: | ---: | ---: |"]
    for name, result in results.items():
        config = SHOWCASE[name]
        levels = result["groupedReturnStems"]
        balance = " / ".join(f"{levels[config[part]]['rmsDBFS']:.1f}" for part in ("drums", "bass", "chords"))
        lines.append(f"| {name} | {result['bars']} / {result['bpm']:.0f} | "
                     f"{result['master']['integratedLUFS']:.1f} / {result['master']['truePeakDBTP']:.1f} | "
                     f"{result['breakdown']['integratedLUFS']:.1f} / {result['return']['integratedLUFS']:.1f} | {balance} |")
    lines += ["", "## Listening passages", ""]
    for name, result in results.items():
        lines += [f"### {name}", ""]
        for row in result["listeningPassages"]:
            note = row["listenFor"]
            if "auditionFile" in row:
                note = f"[{note}](<{row['auditionFile']}>)"
            lines.append(f"- Bars {row['firstBar']}–{row['lastBar']}. {note}.")
        lines.append("")
    (output / "Qualification.md").write_text("\n".join(lines), encoding="utf-8")


if __name__ == "__main__":
    main()
