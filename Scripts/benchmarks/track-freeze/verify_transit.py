"""Print and reopen Chromatic Transit's alternative sessions using the packaged Undercut executable."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import wave


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, value):
    with path.open("x", encoding="utf-8") as out:
        json.dump(value, out, indent=2)


def pcm(path):
    with wave.open(str(path)) as reader:
        assert reader.getsampwidth() == 3 and reader.getnchannels() == 2
        return reader.getframerate(), reader.readframes(reader.getnframes())


def digest(data):
    return hashlib.sha256(data).hexdigest()


def qualify(app, project, evidence):
    evidence.mkdir(parents=True, exist_ok=False)

    def run(*args, rejects=False):
        cmd = [str(app), *map(str, args)]
        result = subprocess.run(cmd, capture_output=True, text=True)
        if (result.returncode == 0) == rejects:
            raise RuntimeError(f"{cmd}\n{result.stdout}\n{result.stderr}")
        return result

    live = project / "Session.undercut"
    song = read(live)
    baseline = project / "Mixdowns/Chromatic Transit.wav"
    loop = project / "Mixdowns/Chromatic Transit - Loop.wav"
    rate, audio = pcm(baseline)
    original_bytes = live.read_bytes()
    statuses = {}
    versions = {}
    prints = set()

    def render(manifest, name, *flags):
        path = evidence / (name + ".wav")
        run("--render-project", manifest, *flags, "--output", path)
        return pcm(path)

    for name, depth in [("Instrument frozen", "source"), ("Frozen through Press", "2"), ("All inserts frozen", "all")]:
        target = project / (name + ".undercut")
        run("--freeze-track", live, "--track", 1, "--through", depth, "--output", target)
        versions[name] = target
        result = read(target)
        assert result["version"] == 11
        frozen = result["tracks"][0]["freeze"]
        assert frozen["id"] not in prints
        prints.add(frozen["id"])
        expected = {"source": 0, "2": 2, "all": 3}[depth]
        assert len(frozen["insertIds"]) == expected
        for key in ("main", "key"):
            wav = project / frozen[key + "File"]
            assert digest(wav.read_bytes()) == frozen[key + "Sha256"]
        status = evidence / (name + ".json")
        run("--freeze-status", target, "--output", status)
        row = read(status)["tracks"][0]
        assert row["printValid"] and row["originalMediaMatch"] and not row["authoredSourceChanged"]
        assert {h["id"] for h in row["history"]} == prints
        assert render(target, name) == (rate, audio), f"{name} changed the song"
        statuses[name] = {"id": frozen["id"], "frames": frozen["frames"], "inserts": expected}

    prefix = versions["Frozen through Press"]
    assert render(prefix, "Frozen loop", "--loop-range", "--tail-seconds", 0) == pcm(loop)
    stem = render(live, "Live keys", "--stem", 1)
    assert render(prefix, "Frozen keys", "--stem", 1) == stem
    source = read(versions["Instrument frozen"])["tracks"][0]["freeze"]
    for verb, name, extra in [
        ("--thaw-track", "Thawed performance", []),
        ("--add-freeze-print", "Muted alternate print", ["--print", source["id"]]),
        ("--restore-freeze", "Recalled instrument freeze", ["--print", source["id"]]),
    ]:
        target = project / (name + ".undercut")
        run(verb, prefix, "--track", 1, *extra, "--output", target)
        doc = read(target)
        if verb == "--thaw-track":
            assert doc["tracks"] == song["tracks"]
        elif verb == "--add-freeze-print":
            assert doc["tracks"][-1]["mute"] and doc["tracks"][-1]["clips"][0]["file"] == source["mainFile"]
        else:
            assert doc["tracks"][0]["freeze"]["id"] == source["id"]
        assert render(target, name) == (rate, audio), name

    # Exercise the same real downstream edits on the parked and running instruments.
    edited = []
    for target in [live, prefix]:
        doc = read(target)
        keys = doc["tracks"][0]
        keys["gain"] *= .65
        keys["pan"] = -.35
        keys["inserts"][2]["bypass"] = True
        keys["postFx"][0]["bypass"] = True
        keys["sends"][0]["enabled"] = False
        name = target.stem + " - mixer edit"
        alt = project / (name + ".undercut")
        write(alt, doc)
        edited.append(render(alt, name))
    assert edited[0] == edited[1] and edited[0][1] != audio

    recovered = project / "Recovered source mix.undercut"
    run("--recover-freeze-source", alt, "--print", source["id"], "--track", 1, "--output", recovered)
    assert read(recovered)["tracks"] == song["tracks"]
    assert read(alt)["tracks"][0]["gain"] != read(recovered)["tracks"][0]["gain"]
    assert render(recovered, "Recovered source mix") == (rate, audio)

    anchored = read(live)
    lanes = [l for l in anchored["tracks"][0]["parameterLanes"] if l["parameterId"] in ("morphX", "morphY")]
    assert len(lanes) == 2
    for lane in lanes:
        lane["initialValue"] = 0.
        for point in lane["points"]:
            point["value"] = 0.
    static = project / "Dichroic keys - corner A.undercut"
    write(static, anchored)
    _, fixed = render(static, "Corner A keys", "--stem", 1)
    written = stem[1]
    assert len(written) == len(fixed)
    difference = max(abs(int.from_bytes(written[i:i+3], "little", signed=True) -
                         int.from_bytes(fixed[i:i+3], "little", signed=True)) for i in range(0, len(fixed), 3))
    assert difference > 8389, "The written morph should change the timbre audibly"

    # Move just the manifest and source tree, then damage only the independent copy.
    moved = evidence / "Relocated project"
    moved.mkdir()
    shutil.copytree(project / "Sources", moved / "Sources")
    copied = moved / prefix.name
    shutil.copyfile(prefix, copied)
    assert render(copied, "Relocated freeze") == (rate, audio)
    descriptor = read(copied)["tracks"][0]["freeze"]
    with (moved / descriptor["keyFile"]).open("r+b") as key:
        key.seek(-16, 2)
        byte = key.read(1)
        key.seek(-1, 1)
        key.write(bytes([byte[0] ^ 1]))
    bad = evidence / "Invalid render.wav"
    run("--render-project", copied, "--output", bad, rejects=True)
    assert not bad.exists()
    captured_session = (moved / descriptor["mainFile"]).with_name("Source.undercutversion")
    with captured_session.open("ab") as damaged:
        damaged.write(b" ")
    refused = moved / "Damaged source.undercut"
    run("--recover-freeze-source", copied, "--track", 1, "--output", refused, rejects=True)
    assert not refused.exists()
    run("--freeze-track", live, "--track", 1, "--through", 100, "--output", project / "Invalid.undercut", rejects=True)
    run("--thaw-track", prefix, "--track", 1, "--output", live, rejects=True)
    assert original_bytes == live.read_bytes() and not (project / "Invalid.undercut").exists()
    summary = {"mix_pcm_sha256": digest(audio), "sample_rate": rate, "stereo_frames": len(audio)//6,
               "freeze_boundaries": statuses, "frozen_mix_loop_stem_and_thaw_sample_identical": True,
               "live_downstream_edits_sample_identical": True, "moved_sources_sample_identical": True,
               "damaged_key_rejected": True, "damaged_source_session_rejected": True, "written_vs_fixed_corner_peak_difference_FS": difference / 8388608}
    write(evidence / "Summary.json", summary)
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("executable", "project", "new_evidence_directory"):
        p.add_argument(key, type=Path)
    args = p.parse_args()
    qualify(args.executable.resolve(), args.project.resolve(), args.new_evidence_directory.resolve())
