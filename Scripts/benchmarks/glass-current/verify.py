"""Render the Glass Current factory score and qualify its native and VST3 playback."""

import argparse
import collections
import hashlib
import json
import math
import struct
import subprocess
from copy import deepcopy
from pathlib import Path


def smf_channel_events(path):
    """Decode channel messages from the collected, single-track Standard MIDI file."""
    data = path.read_bytes()
    header_size, format_id, tracks, ppq = struct.unpack_from(">IHHH", data, 4)
    position = 8 + header_size
    if data[:4] != b"MThd" or format_id != 0 or tracks != 1 or data[position:position+4] != b"MTrk":
        raise ValueError(f"Expected Type 0 MIDI in {path}")
    size = struct.unpack_from(">I", data, position + 4)[0]
    position += 8
    end = position + size

    def read_delta():
        nonlocal position
        value = 0
        for _ in range(4):
            byte = data[position]
            position += 1
            value = (value << 7) | (byte & 127)
            if byte < 128:
                return value
        raise ValueError(f"Invalid MIDI variable-length integer in {path}")

    tick = status = 0
    events = []
    while position < end:
        tick += read_delta()
        if data[position] >= 128:
            status = data[position]
            position += 1
        if status in (0xFF, 0xF0, 0xF7):
            if status == 0xFF:
                position += 1
            length = read_delta()
            position += length
            continue
        kind = status >> 4
        count = 1 if kind in (0xC, 0xD) else 2
        events.append((tick, kind, 1 + (status & 15), *data[position:position+count]))
        position += count
    return ppq, events


def score_report(session, project):
    report = {}
    for track in session["tracks"]:
        if track["type"] != "midi":
            continue
        name = track["name"]
        ppq, events = smf_channel_events(project / "Sources/MIDI" / (name + ".mid"))
        expected = []
        spans = []
        channels = collections.Counter()
        controls = collections.Counter()

        def tick(beat):
            return math.floor(beat * ppq + .5)

        for clip in track["clips"]:
            for note in clip["notes"]:
                channel, pitch = note.get("channel", 1), note["pitch"]
                onset = clip["beat"] + note["beat"]
                offset = onset + note["length"]
                spans.append((channel, pitch, onset, offset))
                channels[channel] += 1
                velocity = max(1, min(127, math.floor(note["velocity"] * 127 + .5)))
                release = math.floor(note.get("releaseVelocity", 0) * 127 + .5)
                expected.append((tick(onset), 0x9, channel, pitch, velocity))
                expected.append((tick(offset), 0x8, channel, pitch, release))
            for control in clip.get("midiControls", []):
                kind, channel = control["type"], control["channel"]
                number, value = control["number"], control["value"]
                controls[kind if kind != "cc" else f"CC{number}"] += 1
                message = {
                    "cc": (0xB, channel, number, value),
                    "pitchBend": (0xE, channel, value & 127, (value >> 7) & 127),
                    "channelPressure": (0xD, channel, value),
                    "polyPressure": (0xA, channel, number, value),
                }[kind]
                expected.append((tick(clip["beat"] + control["beat"]), *message))

        missing = collections.Counter(expected) - collections.Counter(events)
        overlaps = sum(
            other_ch == ch and other_pitch == pitch and max(start, other_start) < min(end, other_end) - .001
            for index, (ch, pitch, start, end) in enumerate(spans)
            for other_ch, other_pitch, other_start, other_end in spans[index + 1:]
        )
        note_ons = sum(event[1] == 0x9 and event[4] > 0 for event in events)
        if missing or overlaps or note_ons != len(spans):
            raise RuntimeError(f"{name}: {len(missing)} missing events, {overlaps} overlaps, {note_ons} onsets")
        report[name] = {
            "clips": len(track["clips"]), "notes": len(spans), "note_channels": channels, "controls": controls,
            "ppq": ppq, "smf_note_ons": note_ons, "smf_total_channel_messages": len(events),
            "repeated_same_note_overlaps": overlaps, "write_events_not_exactly_in_smf": sum(missing.values()),
        }
    return report


def neutralize(session):
    result = deepcopy(session)
    for track in result["tracks"]:
        for clip in track["clips"]:
            clip.pop("midiControls", None)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path, help="Undercut executable")
    parser.add_argument("plugin", type=Path, help="Vector Poly VST3 bundle")
    parser.add_argument("helper", type=Path, help="GlassAudit executable")
    parser.add_argument("output", type=Path, help="New audit directory")
    parser.add_argument("--project", type=Path, help="Existing Glass Current session to verify")
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists():
        parser.error("Choose a new output directory")
    output.mkdir(parents=True)
    app, plugin, helper = (item.resolve() for item in (args.app, args.plugin, args.helper))

    def run(command, log):
        with (output / log).open("w") as stream:
            subprocess.run(command, check=True, stdout=stream, stderr=subprocess.STDOUT)

    def manifest(data, name):
        path = output / name / "Session.undercut"
        path.parent.mkdir()
        path.write_text(json.dumps(data))
        return path

    def render(project, name, *options):
        audio = output / (name + ".wav")
        run([app, "--render-project", project, "--output", audio, *options], name + ".log")
        return audio

    if args.project:
        original = args.project.resolve()
    else:
        run([app, "--create-demo", output / "Original project", "--performance"], "create.log")
        original = output / "Original project/Session.undercut"
    session = json.loads(original.read_text())
    if session["name"] != "Glass Current":
        raise RuntimeError("Expected the Glass Current score")
    score = score_report(session, original.parent)
    (output / "score.json").write_text(json.dumps(score, indent=2) + "\n")

    neutral = manifest(neutralize(session), "Neutral session")
    hosted = output / "Hosted session/Session.undercut"
    run([helper, "convert", original, plugin, hosted], "convert.log")
    hosted_neutral = manifest(neutralize(json.loads(hosted.read_text())), "Hosted neutral session")

    tail = ["--tail-seconds", "3"]
    scan = ["--vst-folder", plugin.parent]
    written = render(original, "Written native", *tail)
    control = render(neutral, "Neutral native", *tail)
    ending = render(original, "Unextended ending", "--tail-seconds", "0")
    stems = output / "Stems"
    run([app, "--render-project", original, "--output", stems, "--stem-set", "channels", *tail], "stems.log")
    external = render(hosted, "Written external", *scan, *tail)
    external_control = render(hosted_neutral, "Neutral external", *scan, *tail)

    pair = output / "Listening pair"
    run([helper, "match", written, control, pair], "listening.tsv")
    run([helper, "levels", written, control, external, external_control, ending, *sorted(stems.glob("*.wav"))],
        "levels.tsv")
    comparisons = {}
    for label, left, right in [("written", written, external), ("neutral", control, external_control)]:
        log = "compare-" + label + ".tsv"
        run([helper, "compare", left, right], log)
        fields = (output / log).read_text().strip().split("\t")
        peak, relative_db = map(float, fields[2:4])
        if peak > 2.e-6:
            raise RuntimeError(f"Hosted {label} render differs by {peak} FS")
        comparisons[label] = {"absolute_peak_difference_fs": peak, "sample_exact": peak == 0,
                              "relative_error_db": relative_db if math.isfinite(relative_db) else None}

    levels = {}
    summary = {"score": score, "external_comparisons": comparisons, "levels": levels}
    for report in ("levels.tsv", "listening.tsv"):
        for line in (output / report).read_text().splitlines():
            fields = line.split("\t")
            if fields[0] == "LEVEL":
                levels[fields[1]] = {
                    "frames": int(fields[2]), "integrated_lufs": float(fields[3]),
                    "true_peak_dbtp": float(fields[4]), "sample_peak_dbfs": float(fields[5]),
                    "last_50ms_peak_dbfs": float(fields[6]),
                }
            else:
                summary["matched_difference"] = {"absolute_peak_fs": float(fields[2]), "relative_error_db": float(fields[3])}
    summary["audio_sha256"] = {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in pair.glob("*.wav")}
    (output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(pair)


if __name__ == "__main__":
    main()
