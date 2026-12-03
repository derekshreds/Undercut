"""Create Umbra Circuit's alternate arrangements and verify the delivered edits and encoded audio."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import wave


def digest(path):
    with path.open("rb") as stream:
        value = hashlib.sha256()
        for block in iter(lambda: stream.read(1 << 20), b""):
            value.update(block)
        return value.hexdigest()


def audio_hash(path):
    value = hashlib.sha256()
    with wave.open(str(path)) as reader:
        for _ in range(0, reader.getnframes(), 65536):
            value.update(reader.readframes(65536))
    return value.hexdigest()


def wave_labels(path):
    points, labels = {}, {}
    with path.open("rb") as stream:
        assert stream.read(4) == b"RIFF"
        stream.read(4)
        assert stream.read(4) == b"WAVE"
        while raw := stream.read(8):
            chunk, length = struct.unpack("<4sI", raw)
            if chunk == b"cue ":
                data = stream.read(length)
                for i in range(struct.unpack_from("<I", data)[0]):
                    cue, _, reference, _, _, frame = struct.unpack_from("<II4sIII", data, 4 + 24*i)
                    assert reference == b"data"
                    points[cue] = frame
            elif chunk == b"LIST":
                data = stream.read(length)
                if data[:4] == b"adtl":
                    i = 4
                    while i + 8 <= length:
                        kind, size = struct.unpack_from("<4sI", data, i)
                        if kind == b"labl":
                            cue = struct.unpack_from("<I", data, i + 8)[0]
                            labels[cue] = data[i+12:i+8+size].split(b"\x00")[0].decode("utf-8")
                        i += 8 + size + (size & 1)
            else:
                stream.seek(length, 1)
            stream.seek(length & 1, 1)
    return sorted((frame, labels[cue]) for cue, frame in points.items())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("project", type=Path, help="New example project directory")
    parser.add_argument("evidence", type=Path, help="New qualification directory")
    args = parser.parse_args()
    project, evidence = args.project.resolve(), args.evidence.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    exe = str(args.app.resolve())

    def run(*command):
        subprocess.run([exe, *(str(c) for c in command)], check=True)

    run("--create-demo", project, "--umbra-arranger")
    original = project/"Session.undercut"
    original_sha = digest(original)
    source = json.loads(original.read_bytes())
    sections = {x["id"]: x for x in source["sections"]}
    assert len(sections) == 7 and source["version"] == 15
    data = {}
    for order, bars in zip(source["sectionOrders"], (48, 88)):
        name = order["name"]
        arrangement = project/f"{name}.undercut"
        edited = json.loads(arrangement.read_bytes())
        expected = [sections[i]["name"] for i in order["sections"]]
        assert edited["bars"] == bars and [x["name"] for x in edited["sections"]] == expected
        assert len({x["id"] for x in edited["sections"]}) == len(expected)
        assert [(t["id"], t.get("outputId")) for t in edited["tracks"]] == [(t["id"], t.get("outputId")) for t in source["tracks"]]
        assert len({c["id"] for t in edited["tracks"] for c in t["clips"]}) == sum(len(t["clips"]) for t in edited["tracks"])
        for track in edited["tracks"]:
            for clip in track["clips"]:
                if media := clip.get("file"):
                    assert (project/media).is_file()
        if name == "Radio edit":
            folder = project/"Mixdowns"/"Radio edit sections"
            run("--render-sections", arrangement, "--output", folder)
            receipt = json.loads((folder/"Sections.json").read_bytes())
            master = folder/receipt["master"]
            assert digest(master) == receipt["masterSHA256"]
            assert [r["name"] for r in receipt["sections"]] == expected
            assert wave_labels(master) == [(r["firstFrame"],r["name"]) for r in receipt["sections"]]
            with wave.open(str(master)) as continuous:
                at = 0
                for row in receipt["sections"]:
                    section = folder/row["file"]
                    assert digest(section) == row["sha256"]
                    with wave.open(str(section)) as cut:
                        assert (cut.getframerate(),cut.getsampwidth(),cut.getnchannels()) == (48000,3,2)
                        assert row["firstFrame"] == at and cut.getnframes() == row["endFrame"]-at
                        for _ in range(0, cut.getnframes(), 65536):
                            block = cut.readframes(65536)
                            assert continuous.readframes(len(block)//6) == block
                    at = row["endFrame"]
                assert at == continuous.getnframes()
            loop = project/"Mixdowns"/"Radio edit - Drop I.wav"
            run("--render-project",arrangement,"--loop-range","--tail-seconds","0","--output",loop)
            with wave.open(str(master)) as mix, wave.open(str(loop)) as cut:
                mix.setpos(receipt["sections"][1]["firstFrame"])
                assert cut.getnframes() == receipt["sections"][1]["endFrame"] - mix.tell()
                assert mix.readframes(cut.getnframes()) == cut.readframes(cut.getnframes())
            run("--analyze-audio",master,"--report",folder/"Master measurement.txt")
        else:
            master = project/"Mixdowns"/f"{name}.wav"
            run("--render-project",arrangement,"--output",master,"--report",master.with_suffix(".measurement.txt"))
            assert [label for _,label in wave_labels(master)] == expected
        score = project/"Sources/MIDI"/f"{name} score.mid"
        run("--export-midi-arrangement",arrangement,"--output",score)
        with score.open("rb") as encoded:
            magic, header_bytes, smf_type, track_count, ppq = struct.unpack(">4sIHHH",encoded.read(14))
            assert magic == b"MThd" and header_bytes == 6 and smf_type == 1 and track_count == 7 and ppq == 960
        run("--export-conductor",arrangement,"--output",project/"Sources/MIDI"/f"{name} conductor.mid")
        data[name] = {"bars": bars, "order": expected, "pcmSHA256": audio_hash(master),
                      "markers": wave_labels(master), "clips": sum(len(t["clips"]) for t in edited["tracks"])}
    run("--score-guide",original,"--loop-range","--output",evidence/"Drop I score guide.txt")
    assert "Drop I" in (evidence/"Drop I score guide.txt").read_text(encoding="utf-8-sig")
    assert digest(original) == original_sha
    data["originalManifestSHA256"] = original_sha
    (evidence/"Results.json").write_text(json.dumps(data,indent=2)+"\n",encoding="utf-8")
    print("Verified both arrangements, their embedded WAV cue labels and the sample-exact section export.")


if __name__ == "__main__":
    main()
