"""Verify the Tidal edit's collected MIDI, conductor and elapsed-time recording."""

import argparse
import bisect
import collections
import hashlib
import json
import math
import struct
from pathlib import Path


def check(ok, message):
    if not ok:
        raise ValueError(message)


def midi(path):
    data = path.read_bytes()
    check(data[:4] == b"MThd", f"Missing MIDI header in {path}")
    header, fmt, tracks, ppq = struct.unpack_from(">IHHH", data, 4)
    pos = 8 + header
    check(fmt == 0 and tracks == 1 and ppq > 0 and data[pos:pos+4] == b"MTrk", f"Expected Type 0 MIDI: {path}")
    size = struct.unpack_from(">I", data, pos+4)[0]
    pos += 8
    end = pos + size

    def vlq():
        nonlocal pos
        value = 0
        for _ in range(4):
            byte = data[pos]
            pos += 1
            value = value*128 + (byte & 127)
            if byte < 128:
                return value
        raise ValueError(f"Invalid MIDI delta in {path}")

    tick = status = 0
    events, tempos, meters = [], [], []
    while pos < end:
        tick += vlq()
        if data[pos] >= 128:
            status = data[pos]
            pos += 1
        if status == 255:
            kind = data[pos]
            pos += 1
            length = vlq()
            payload = data[pos:pos+length]
            pos += length
            if kind == 81:
                tempos.append((tick, int.from_bytes(payload, "big")))
            elif kind == 88:
                meters.append((tick, payload[0], 1 << payload[1]))
        elif status in (240, 247):
            length = vlq()
            pos += length
        else:
            kind, channel = status >> 4, 1 + (status & 15)
            length = 1 if kind in (0xC, 0xD) else 2
            events.append((tick, kind, channel, *data[pos:pos+length]))
            pos += length
    return ppq, events, tempos, meters


def seconds(beat):
    """Integrate BPM per quarter note independently from the Undercut engine."""
    knots = [(0., 104., False), (8., 116., False), (11.5, 116., True),
             (24., 144., False), (29., 144., True), (35.5, 84., False)]
    total = 0.
    for i, (at, bpm, ramp) in enumerate(knots):
        if beat <= at:
            break
        end = knots[i+1][0] if i+1 < len(knots) else beat
        width = min(end, beat)-at
        if ramp:
            slope = (knots[i+1][1]-bpm)/(end-at)
            total += 60/slope*math.log1p(width*slope/bpm)
        else:
            total += 60*width/bpm
    return total


def expected(track, ppq):
    events = []
    for clip in track["clips"]:
        for n in clip["notes"]:
            start = clip["beat"]+n["beat"]
            channel, pitch = n.get("channel", 1), n["pitch"]
            velocity = max(1, min(127, math.floor(n["velocity"]*127+.5)))
            release = math.floor(n.get("releaseVelocity", 0)*127+.5)
            events.extend([(math.floor(start*ppq+.5), 9, channel, pitch, velocity),
                           (math.floor((start+n["length"])*ppq+.5), 8, channel, pitch, release)])
        for c in clip.get("midiControls", []):
            channel, number, value = c["channel"], c["number"], c["value"]
            message = {"cc": (11, channel, number, value), "pitchBend": (14, channel, value & 127, value >> 7),
                       "channelPressure": (13, channel, value), "polyPressure": (10, channel, number, value)}[c["type"]]
            events.append((math.floor((c["beat"]+clip["beat"])*ppq+.5), *message))
    return events


def payload(path):
    data = path.read_bytes()
    check(data[:4] == b"RIFF" and data[8:12] == b"WAVE", f"Expected WAV at {path}")
    result = b""
    pos = 12
    while pos+8 <= len(data):
        tag, size = struct.unpack_from("<4sI", data, pos)
        pos += 8
        if tag == b"fmt ":
            code, channels, rate, _, stride, bits = struct.unpack_from("<HHIIHH", data, pos)
            check(code in (1, 65534) and channels == 2 and rate == 48000 and stride == 6 and bits == 24,
                  f"Expected stereo 48 kHz 24-bit PCM at {path}")
        if tag == b"data":
            result = data[pos:pos+size]
        pos += size + (size & 1)
    check(len(result) and len(result) % 6 == 0, f"Invalid PCM at {path}")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path, help="Tidal edit project directory")
    parser.add_argument("--mix", type=Path)
    parser.add_argument("--hosted-mix", type=Path)
    parser.add_argument("--anchor-stem", type=Path)
    parser.add_argument("--slower-anchor", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    root = args.project.resolve()
    s = json.loads((root / "Session.undercut").read_text())
    check(s["name"] == "Glass Current - Tidal edit" and s["bars"] == 13 and s["songEnd"] == 39.5, "Wrong score")
    standalone = midi(root / "Sources/MIDI/Tidal conductor.mid")
    ppq, channel_events, tempi, signatures = standalone
    check(not channel_events, "Conductor-only file includes note/controller data")
    # A 7/8 marker after the pickup identifies the first complete 7/8 bar.
    required = [(0.,7,8), (1.,7,8), (15.,3,4), (24.,5,8), (31.5,4,4)]
    observed = {(tick/ppq, n, d) for tick, n, d in signatures}
    check(all(x in observed for x in required), f"Missing meter or pickup marker: {sorted(observed)}")
    ticks, micros = zip(*tempi)
    elapsed = [0.]
    for i in range(1, len(ticks)):
        elapsed.append(elapsed[-1]+(ticks[i]-ticks[i-1])*micros[i-1]/(1.e6*ppq))
    widest = 0.
    for i in range(4097):
        beat = 39.5*i/4096
        slot = bisect.bisect_right(ticks, beat*ppq)-1
        portable = elapsed[slot]+(beat*ppq-ticks[slot])*micros[slot]/(1.e6*ppq)
        widest = max(widest, abs(seconds(beat)-portable))
    check(widest < .005, f"Portable MIDI clock differs by {widest:.6f} s")
    tracks = {}
    for t in s["tracks"]:
        if t["type"] != "midi":
            continue
        resolution, pending, time, meter = midi(root/"Sources/MIDI"/(t["name"]+".mid"))
        check((resolution,time,meter) == (ppq,tempi,signatures), f"{t['name']} contains a different clock")
        wanted = expected(t, ppq)
        missing = collections.Counter(wanted)-collections.Counter(pending)
        check(not missing, f"{t['name']}: {sum(missing.values())} missing MIDI events")
        onsets = sum(e[1]==9 and e[4]>0 for e in pending)
        check(onsets == sum(len(c["notes"]) for c in t["clips"]), f"{t['name']}: note count mismatch")
        tracks[t["name"]] = {"clips":len(t["clips"]), "notes":onsets, "authored_channel_events":len(wanted)}
    clip_track = next(t for t in s["tracks"] if t["name"] == "Waterline glass")
    clip = clip_track["clips"][0]
    check(clip["timeLocked"] and abs(seconds(clip["beat"])-7.65)<1.e-9 and
          abs(seconds(clip["beat"]+clip["length"])-13.4)<1.e-9,"Audio window is not anchored in seconds")
    source = payload(root/clip["file"])
    check(len(source)//6 == 276000, "Wrong recording length")
    groove = json.loads((root/"Grooves/Tidal copper.undercutgroove").read_text())
    check(groove["version"] == 2 and [(b["numerator"],b["denominator"],b["beats"]) for b in groove["bars"]]
          == [(7,8,3.5),(3,4,3.)] and len(groove["slots"])==13, "Incorrect two-bar groove")
    result = {"score_seconds":seconds(39.5), "tail_seconds":s["exportTailSeconds"],"ppq":ppq,
              "portable_tempo_events":len(tempi),"portable_meter_events":sorted(observed),
              "max_smf_clock_error_ms":1000*widest,"tracks":tracks,"groove_id":groove["id"],
              "audio_start_frame":367200,"audio_source_frames":276000}
    mix = payload(args.mix) if args.mix else None
    if mix:
        check(len(mix)//6==math.floor((seconds(39.5)+s["exportTailSeconds"])*48000+.5),"Wrong mix length")
        result["master_pcm_sha256"] = hashlib.sha256(mix).hexdigest()
    if args.hosted_mix:
        check(mix is not None and mix == payload(args.hosted_mix),"Hosted and built-in mixes differ")
        result["hosted_pcm_sample_exact"] = True
    for label, path in (("original_map",args.anchor_stem),("altered_map",args.slower_anchor)):
        if not path:
            continue
        print_data = payload(path)
        start = 367200*6
        worst = 0.
        for i in range(0,len(source),3):
            original = int.from_bytes(source[i:i+3],"little",signed=True)
            printed = int.from_bytes(print_data[start+i:start+i+3],"little",signed=True)
            worst = max(worst, abs(printed-original*clip_track["gain"])/(1<<23))
        check(worst<2.e-6,f"{label}: fixed-time recording shifted or stretched")
        result[label+"_source_error_fs"] = worst
    text = json.dumps(result,indent=2)+"\n"
    if args.output:
        args.output.write_text(text)
    print(text,end="")


if __name__=="__main__":
    main()
