"""Import the collected Type 0 files with an independent decoder and replay the written/neutral performances."""

import argparse
import json
import math
import shutil
import subprocess
from collections import defaultdict, deque
from copy import deepcopy
from pathlib import Path

from verify import smf_channel_events


def import_clip(path, authored_clips, project):
    ppq, events = smf_channel_events(path)
    held = defaultdict(deque)
    notes, controls = [], []
    for tick, kind, channel, *values in events:
        beat = tick / ppq
        if kind == 0x9 and values[1] != 0:
            held[(channel, values[0])].append((tick, values[1]))
        elif kind == 0x8 or kind == 0x9:
            queue = held[(channel, values[0])]
            if not queue:
                raise RuntimeError(f"Unpaired note-off in {path}")
            onset, velocity = queue.popleft()
            notes.append(dict(channel=channel, pitch=values[0], beat=onset / ppq, length=(tick - onset) / ppq,
                              velocity=velocity / 127, releaseVelocity=values[1] / 127))
        else:
            if kind == 0xA:
                name, number, value = "polyPressure", values[0], values[1]
            elif kind == 0xB:
                name, number, value = "cc", values[0], values[1]
            elif kind == 0xD:
                name, number, value = "channelPressure", 0, values[0]
            elif kind == 0xE:
                name, number, value = "pitchBend", 0, values[0] + 128 * values[1]
            else:
                raise RuntimeError(f"Unexpected channel message {kind} in {path}")
            controls.append(dict(type=name, channel=channel, number=number, value=value, beat=beat))
    if any(held.values()):
        raise RuntimeError(f"Unreleased notes in {path}")
    relative = Path("Sources/MIDI") / path.name
    (project / relative).parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(path, project / relative)
    # One imported SMF track becomes one clip, independent of the native phrase boundaries.
    return dict(id=authored_clips[0]["id"],name=path.stem, beat=0, length=max(c["beat"] + c["length"] for c in authored_clips),
                offset=0, notes=notes, midiControls=controls, midiTicksPerQuarter=ppq, file=relative.as_posix())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("app", "plugin", "helper", "proof"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--project", type=Path)
    args = parser.parse_args()
    app, plugin, helper, proof = (path.resolve() for path in (args.app, args.plugin, args.helper, args.proof))
    original = args.project.resolve() if args.project else proof / "Original project/Session.undercut"
    base = proof / "SMF replay"
    if base.exists():
        parser.error("Choose a proof directory without a prior SMF replay")
    base.mkdir()

    def run(command, log):
        with (base / log).open("w") as stream:
            subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, check=True)

    session = json.loads(original.read_text())
    neutral = proof / "Neutral session/Session.undercut"
    neutral_sources = base / "Neutral MIDI"
    neutral_sources.mkdir()
    for index, track in enumerate(session["tracks"], start=1):
        if track["type"] == "midi":
            run([app, "--render-project", neutral, "--midi-track", str(index),
                 "--output", neutral_sources / (track["name"] + ".mid")], f"export-neutral-{index}.log")

    report = {}
    for label, sources in [("Written", original.parent / "Sources/MIDI"), ("Neutral", neutral_sources)]:
        imported = deepcopy(session)
        dest = base / (label + " session")
        for track in imported["tracks"]:
            if track["type"] == "midi":
                track["clips"] = [import_clip(sources / (track["name"] + ".mid"), track["clips"], dest)]
        chart = dest / "Session.undercut"
        chart.write_text(json.dumps(imported))
        hosted = base / (label + " hosted session") / "Session.undercut"
        run([helper, "convert", chart, plugin, hosted], label + "-convert.log")
        outputs = []
        for name, manifest in [("native", chart), ("hosted", hosted)]:
            audio = base / f"{label} imported {name}.wav"
            run([app, "--render-project", manifest, "--output", audio, "--vst-folder", plugin.parent,
                 "--tail-seconds", "3"], label + "-" + name + ".log")
            outputs.append(audio)
        run([helper, "compare", *outputs], label + "-null.tsv")
        cross = (base / (label + "-null.tsv")).read_text().strip().split("\t")
        if float(cross[2]) > .000002:
            raise RuntimeError(f"Imported {label} differs between native and hosted synthesis")
        authored = proof / (label + " native.wav")
        run([helper, "levels", authored, outputs[0]], label + "-levels.tsv")
        original_levels, imported_levels = [row.split("\t") for row in
                                           (base / (label + "-levels.tsv")).read_text().splitlines()]
        delta_lu = float(imported_levels[3]) - float(original_levels[3])
        report[label] = dict(imported_notes=sum(len(c["notes"]) for t in imported["tracks"] for c in t["clips"]),
                             imported_channel_messages=sum(len(c.get("midiControls", [])) for t in imported["tracks"] for c in t["clips"]),
                             native_hosted_peak_error_fs=float(cross[2]), integrated_change_lu=delta_lu,
                             imported_integrated_lufs=float(imported_levels[3]), imported_true_peak_dbtp=float(imported_levels[4]))
        if not math.isfinite(delta_lu) or abs(delta_lu) > .15:
            raise RuntimeError(f"{label} imported program drifted by {delta_lu} LU")
    (base / "summary.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
