#!/usr/bin/env python3
"""Audit Undercut's public MIDI conductor CLI with a byte-level SMF decoder and Decimal timing oracle.

Usage: python3 exchange_audit.py APP_EXECUTABLE NEW_OUTPUT_DIRECTORY
The audit creates its own examples. No installed MIDI library, MIDI device or network access is required.
"""
import argparse
import bisect
import csv
import hashlib
import json
import math
import struct
import subprocess
import sys
from dataclasses import dataclass
from decimal import Decimal as D, ROUND_FLOOR, ROUND_HALF_UP, getcontext
from pathlib import Path

getcontext().prec = 52
MILLION = D(1000000)
PORTABLE_BUDGET_US = 200
PREFIX = b"@Undercut/Conductor/"
ZERO = D(0)
TINY = D("1e-8")


def dec(value):
    return D(str(value))


def must(condition, message):
    if not condition:
        raise ValueError(message)


def vlq(blob, at):
    value = 0
    for _ in range(4):
        must(at < len(blob), "Truncated VLQ")
        byte = blob[at]
        at += 1
        value = (value << 7) | (byte & 127)
        if not byte & 128:
            return value, at
    raise ValueError("SMF VLQ exceeds four bytes")


def pack_vlq(value):
    must(0 <= value <= 0x0fffffff, f"Invalid MIDI delta/length {value}")
    result = [value & 127]
    value >>= 7
    while value:
        result.append((value & 127) | 128)
        value >>= 7
    return bytes(reversed(result))


@dataclass(frozen=True)
class Event:
    tick: int
    status: int
    kind: int
    payload: bytes

    def encode(self):
        if self.status == 255:
            return bytes([255, self.kind]) + pack_vlq(len(self.payload)) + self.payload
        if self.status in (240, 247):
            return bytes([self.status]) + pack_vlq(len(self.payload)) + self.payload
        return bytes([self.status]) + self.payload


def decode(path):
    blob = path.read_bytes()
    must(len(blob) >= 14 and blob[:4] == b"MThd", "Missing SMF header")
    length = int.from_bytes(blob[4:8], "big")
    fmt, count, division = struct.unpack_from(">HHH", blob, 8)
    must(length >= 6 and fmt in (0, 1, 2) and count > 0, "Invalid header values")
    at, tracks = 8 + length, []
    while at < len(blob):
        must(at+8 <= len(blob), "Short chunk header")
        name, length = struct.unpack_from(">4sI", blob, at)
        data = blob[at+8:at+8+length]
        must(len(data) == length, "Short chunk")
        at += 8 + length
        if name != b"MTrk":
            continue
        p, tick, last, track = 0, 0, None, []
        while p < len(data):
            dt, p = vlq(data, p)
            tick += dt
            must(p < len(data), "Missing event status")
            byte = data[p]
            if byte >= 128:
                status = byte
                p += 1
                last = status if status < 240 else None
            else:
                must(last is not None, "Running status without preceding channel event")
                status = last
            kind = -1
            if status == 255:
                kind = data[p]
                p += 1
                n, p = vlq(data, p)
            elif status in (240, 247):
                n, p = vlq(data, p)
            else:
                must(128 <= status <= 239, "Unexpected system status")
                n = 1 if status >> 4 in (12, 13) else 2
            payload = bytes(data[p:p+n])
            must(len(payload) == n, "Incomplete message")
            if status < 240:
                must(all(b < 128 for b in payload), "Status byte in channel message")
            p += n
            track.append(Event(tick, status, kind, payload))
        must(track and track[-1].status == 255 and track[-1].kind == 47 and not track[-1].payload,
             "Missing final end-of-track meta")
        tracks.append(track)
    must(len(tracks) == count, "MTrk count differs from SMF header")
    return fmt, division, tracks


def write(path, fmt, division, tracks):
    data = bytearray(struct.pack(">4sIHHH", b"MThd", 6, fmt, len(tracks), division))
    for events in tracks:
        track = bytearray()
        at = 0
        for event in events:
            track.extend(pack_vlq(event.tick-at))
            track.extend(event.encode())
            at = event.tick
        data.extend(struct.pack(">4sI", b"MTrk", len(track)))
        data.extend(track)
    path.write_bytes(data)


def tempo_events(tracks):
    values, sigs = {}, {}
    for tr in reversed(tracks):
        for e in tr:
            if e.status == 255 and e.kind == 81:
                must(len(e.payload) == 3, "Tempo is not a 24-bit quantity")
                us = int.from_bytes(e.payload, "big")
                must(us > 0, "Zero microseconds per quarter note")
                values[e.tick] = us
            elif e.status == 255 and e.kind == 88:
                must(len(e.payload) == 4 and e.payload[0] > 0 and e.payload[1] <= 6,
                     "Unsupported/malformed FF 58")
                sigs[e.tick] = (e.payload[0], 1 << e.payload[1])
    return sorted(values.items()), sorted(sigs.items())


class Clock:
    """Piecewise integral of 60 / (B + slope*q) with 52-decimal logarithms."""
    def __init__(self, project):
        conduct = project.get("conductor", {})
        nodes = {ZERO: (dec(project["bpm"]), False)}
        for event in conduct.get("tempos", []):
            nodes[dec(event["beat"])] = dec(event["bpm"]), event.get("rampToNext", False)
        self.q = sorted(nodes)
        self.bpm, self.k, self.offset = [], [], []
        elapsed = ZERO
        for i, beat in enumerate(self.q):
            bpm, ramp = nodes[beat]
            slope = ZERO
            if i+1 < len(self.q):
                ahead = self.q[i+1]
                if ramp:
                    slope = (nodes[ahead][0]-bpm)/(ahead-beat)
            self.offset.append(elapsed)
            self.bpm.append(bpm)
            self.k.append(slope)
            if i+1 < len(self.q):
                elapsed += self.integral(bpm, slope, self.q[i+1]-beat)

    @staticmethod
    def integral(bpm, slope, delta):
        if not slope:
            return D(60)*delta/bpm
        return D(60)/slope*((bpm+slope*delta)/bpm).ln()

    def index(self, beat):
        return max(0, bisect.bisect_right(self.q, beat)-1)

    def tempo(self, beat):
        i = self.index(beat)
        return self.bpm[i]+self.k[i]*(beat-self.q[i])

    def time(self, beat):
        i = self.index(beat)
        return self.offset[i]+self.integral(self.bpm[i], self.k[i], beat-self.q[i])


def meter_map(project):
    """Expand the independent bar-index/partial-bar representation into clock events."""
    c = project.get("conductor", {})
    n, d = c.get("numerator", 4), c.get("denominator", 4)
    bar, q, result = 0, ZERO, [(ZERO, n, d, 0)]
    for e in c.get("meters", []):
        index = int(e["bar"])
        if index == 0:
            must((e["numerator"], e["denominator"]) == (n,d), "Beat-zero meter mismatch")
            continue
        nominal = D(4)*n/d
        partial = dec(e.get("precedingBarBeats", 0)) or nominal
        q += (index-bar-1)*nominal+partial
        bar, n, d = index, e["numerator"], e["denominator"]
        result.append((q,n,d,bar))
    return result


def barlines(project):
    events = meter_map(project)
    c = project.get("conductor", {})
    short = {int(e["bar"])-1: dec(e["precedingBarBeats"]) for e in c.get("meters", []) if e.get("precedingBarBeats")}
    changes = {bar:(n,d) for _,n,d,bar in events}
    q, sig, result = ZERO, changes[0], []
    for bar in range(project["bars"]+1):
        sig = changes.get(bar,sig)
        result.append((q,*sig))
        q += short.get(bar,D(4)*sig[0]/sig[1])
    return result


def crop_meters(project, first, last):
    bars = barlines(project)
    origin = max(i for i,row in enumerate(bars) if row[0] <= first)
    result = {ZERO:bars[origin][1:]}
    if bars[origin][0] < first and origin+1 < len(bars) and bars[origin+1][0] <= last:
        q,n,d = bars[origin+1]
        result[q-first] = (n,d)
    for q,n,d,_ in meter_map(project):
        if first < q <= last:
            result[q-first] = (n,d)
    return result


def at_tick(q, ppq):
    return int((q*ppq).to_integral_value(rounding=ROUND_HALF_UP))


def raw_error(clock, first, length, ppq, tempos):
    """Find extrema inside every raw tempo span; endpoints alone miss ramp and jump error."""
    tempo = dict(tempos)
    must(0 in tempo, "Export lacks a starting FF 51")
    base = clock.time(first)
    boundaries = sorted(set([0,length]+[t for t in tempo if t <= length]))
    elapsed, worst_tick, worst_cont, end_err, where = ZERO, ZERO, ZERO, ZERO, ZERO
    for a,b in zip(boundaries,boundaries[1:]):
        us = D(tempo[a])
        left,right = D(a)/ppq,D(b)/ppq
        splits = [left,*[q-first for q in clock.q if left < q-first < right],right]
        possible = set(splits)
        for x,y in zip(splits,splits[1:]):
            i=clock.index(first+x)
            if clock.k[i]:
                stationary = clock.q[i]+(D(60000000)/us-clock.bpm[i])/clock.k[i]-first
                if x < stationary < y:
                    possible.add(stationary)
        def discrepancy(q):
            return (elapsed+(q-left)*us/MILLION-(clock.time(first+q)-base))*MILLION
        for q in possible:
            err=abs(discrepancy(q))
            if err>worst_cont:
                worst_cont,where=err,q
            t=int((q*ppq).to_integral_value(rounding=ROUND_FLOOR))
            for tick in (t,t+1):
                if a<=tick<=b:
                    worst_tick=max(worst_tick,abs(discrepancy(D(tick)/ppq)))
        end_err=discrepancy(right)
        elapsed+=(right-left)*us/MILLION
    return dict(portable_tick_max_us=float(worst_tick),portable_continuous_max_us=float(worst_cont),
                signed_end_error_us=float(end_err),worst_relative_beat=float(where))


def project(name,bpm,nodes,meters,n=4,d=4,bars=12,loop=(0,16)):
    return dict(format="Undercut Session",version=9,name=name,bpm=bpm,bars=bars,tracks=[],
                loopStart=loop[0],loopEnd=loop[1],conductor=dict(numerator=n,denominator=d,
                tempos=[dict(beat=q,bpm=b,**({"rampToNext":True} if ramp else {})) for q,b,ramp in nodes],
                meters=[dict(bar=i,numerator=num,denominator=den,**({"precedingBarBeats":p} if p else {}))
                        for i,num,den,p in meters]))


def cases():
    return [
        ("near-flat",project("Near flat",90,[(0,90,True),(64,90.000000001,False)],[],bars=20),False),
        ("ordinary-ramp",project("Clock ramps",84,[(0,84,True),(7.125,143,False),(9.375,68,True),
            (21.5,166,False)],[(1,7,8,1.25),(3,5,16,0),(6,3,4,0)],5,4,bars=10),False),
        ("extreme-rises-falls",project("Wide ramps",4,[(0,4,True),(12,999,True),(19,4,False)],
             [(1,3,8,0),(7,5,4,0)],n=5,d=4,bars=14),False),
        ("grid-aligned-steep",project("Steep fully tick-aligned ramps",4,[(0,4,True),(.05,999,True),
             (.1,4,False)],[],bars=2),False),
        ("short-extreme-ramp",project("48-tick extreme ramp",4,[(0,4,True),(.0513,999,False),(.2007,999,True),
             (.2558,4,False),(1.57,123,False)],[],bars=2),False),
        ("off-grid-step",project("Unquantized changes",89,[(2.51373,156,False),(5.03791,72.25,False),
             (7.00148,170.5,True),(12.50202,91.75,False)],[(1,7,16,2.18673),(3,3,8,0)],5,8,bars=11),False),
        ("crop-ramp-pickup",project("Cut through ramps",77,[(0,77,True),(15.25,181,True),(29.75,92,False)],
             [(2,5,8,2.675),(5,11,16,0)],7,8,bars=12,loop=(1.47321,22.20171)),True),
        ("crop-inside-one-ramp",project("Single continuous segment",58,[(0,58,True),(20,163,False)],
             [],3,4,bars=10,loop=(1.75131,7.04611)),True),
        ("close-step-extreme",project("Extreme near-grid steps",4,[(1.00343,999,False),(2.00669,4,False),
             (3.50003,173,False)],[],bars=2),False),
    ]


def import_file(app, path, dest):
    run(app,"--import-midi",path,"--output",dest)
    manifest=dest/"Session.undercut"
    must(manifest.is_file(),f"Import did not publish {manifest}")
    return json.loads(manifest.read_text(),parse_float=D)


def run(app,*args):
    cmd=[str(app),*map(str,args)]
    completed=subprocess.run(cmd,capture_output=True,text=True,timeout=90)
    if completed.returncode:
        raise ValueError(f"CLI {completed.returncode}: {completed.stderr.strip()} {completed.stdout.strip()}")


def check_standard_import(recalled, tempos, meters, ppq):
    clock=Clock(recalled)
    must(not any(clock.k),"Stale/private ramp leaked into standard-only import")
    for tick,us in tempos:
        q=D(tick)/ppq
        # JSON saves double beat positions; a tiny positive offset selects the right-hand segment.
        want=min(D(999),max(D(4),D(60000000)/us))
        must(abs(clock.tempo(q+TINY)-want)<D("0.0000001"),f"Standard FF 51 ignored at {tick}")
    got=[(at_tick(q,ppq),(n,d)) for q,n,d,_ in meter_map(recalled)]
    must(got==meters,f"Standard FF 58 bars moved: {got} vs {meters}")


def audit_case(app,root,name,s,crop):
    dest=root/name;dest.mkdir()
    manifest=dest/"Case.undercut"
    manifest.write_text(json.dumps(s,indent=2)+"\n")
    out=dest/"Export.mid"
    run(app,"--export-conductor",manifest,"--output",out,*(["--loop-range"] if crop else []))
    fmt,ppq,tracks=decode(out)
    must(fmt in (0,1) and 0<ppq<32768,"Unexpected exported SMF format/time division")
    requested_first=dec(s["loopStart"]) if crop else ZERO
    requested_end=dec(s["loopEnd"]) if crop else barlines(s)[-1][0]
    first=D(at_tick(requested_first,ppq))/ppq
    end=D(at_tick(requested_end,ppq))/ppq
    length=tracks[0][-1].tick
    must(length==at_tick(end-first,ppq),"EOT does not match the range")
    native=[e for tr in tracks for e in tr if e.kind==1 and e.payload.startswith(PREFIX)]
    must(len(native)==1 and native[0].tick==0,"Expected one native annotation at tick zero")
    tempos,meters=tempo_events(tracks)
    want_meters=crop_meters(s,first,end)
    rounded=sorted((at_tick(q,ppq),value) for q,value in want_meters.items())
    must(meters==rounded,f"{name} raw signatures {meters} vs expected {rounded}")
    clock=Clock(s)
    result=dict(case=name,format=fmt,ppq=ppq,length_ticks=length,tempo_events=len(tempos),signature_events=len(meters),
                start_quantization_us=float((clock.time(first)-clock.time(requested_first))*MILLION),
                end_quantization_us=float((clock.time(end)-clock.time(requested_end))*MILLION),
                **raw_error(clock,first,length,ppq,tempos))
    exact=import_file(app,out,dest/"Exact import");native_clock=Clock(exact)
    points={ZERO,end-first,*[q-first for q in clock.q if first<q<end],*[D(i)*(end-first)/64 for i in range(1,64)]}
    max_time=ZERO
    for q in points:
        max_time=max(max_time,abs(native_clock.time(q)-(clock.time(first+q)-clock.time(first)))*MILLION)
        # Examine both sides of an off-grid jump without relying on binary JSON equality.
        probe=min(end-first,max(ZERO,q+TINY))
        must(abs(native_clock.tempo(probe)-clock.tempo(first+probe))<D('0.000001'),f"Native tempo mismatch at {q}")
    # Exact native ramp semantics also matter for near-flat slopes: an elapsed-time
    # tolerance alone could mistake a 90 -> 90.000000001 ramp for a held 90 BPM.
    interior = sorted({ZERO, end-first, *[q-first for q in clock.q if first < q < end],
                       *[q for q in native_clock.q if ZERO < q < end-first]})
    for left, right in zip(interior,interior[1:]):
        if right-left < D("1e-9"):
            continue  # Decimal/Binary64 spellings of the same breakpoint.
        q = (left+right)/2
        source_slope = clock.k[clock.index(first+q)]
        restored_slope = native_clock.k[native_clock.index(q)]
        # BPM knots are stored in binary64. A difference of two close BPMs must be
        # compared at the precision of those endpoints, not at the ULP of the difference.
        bpm_ulp = dec(math.ulp(float(max(clock.tempo(first+left),clock.tempo(first+right)))))
        tolerance = max(4*bpm_ulp/(right-left),abs(source_slope)*D("1e-9"))
        must((source_slope==0)==(restored_slope==0) and abs(source_slope-restored_slope)<=tolerance,
             f"Native ramp slope changed at {q}: {source_slope} -> {restored_slope}")
    exact_meters=[(q,(n,d)) for q,n,d,_ in meter_map(exact)]
    must(len(exact_meters)==len(want_meters) and all(v==w and abs(q-x)<TINY for (q,v),(x,w) in zip(exact_meters,sorted(want_meters.items()))),
         f"{name} native partial bars differ")
    result["native_max_us"]=float(max_time)
    must(max_time<D("0.001"),f"{name} native annotation is not exact enough: {max_time} us")
    stripped=[[e for e in tr if not(e.kind==1 and e.payload.startswith(PREFIX))] for tr in tracks]
    standard_file=dest/"Standard.mid";write(standard_file,fmt,ppq,stripped)
    check_standard_import(import_file(app,standard_file,dest/"Standard import"),tempos,meters,ppq)
    for what in ("tempo","meter"):
        changed=False
        edited=[]
        for tr in tracks:
            new=[]
            for e in tr:
                if not changed and ((what=="tempo" and e.kind==81) or (what=="meter" and e.kind==88)):
                    data=(750001).to_bytes(3,"big") if what=="tempo" else bytes([9,4])+e.payload[2:]
                    e=Event(e.tick,e.status,e.kind,data);changed=True
                new.append(e)
            edited.append(new)
        mutated=dest/f"Changed {what}.mid";write(mutated,fmt,ppq,edited)
        ts,ms=tempo_events(edited)
        check_standard_import(import_file(app,mutated,dest/f"Changed {what} import"),ts,ms,ppq)
    return result


def manual_type1(app,root):
    name="independent-type-1";dest=root/name;dest.mkdir()
    meta=lambda t,k,d:Event(t,255,k,d)
    tempos=[(0,830001),(1453,501117),(7105,1039854)]
    signatures=[(0,(7,16)),(701,(5,8)),(5221,(3,4))]
    conductor=[meta(t,81,us.to_bytes(3,"big")) for t,us in tempos]
    conductor += [meta(t,88,bytes([n,(d.bit_length()-1),24,8])) for t,(n,d) in signatures]
    conductor.sort(key=lambda e:e.tick);conductor.append(meta(2_200_000,47,b''))
    # An independently authored track includes multibyte deltas and channel-specific note/release velocity.
    notes=[Event(14121,148,-1,bytes([67,110])),Event(18512,132,-1,bytes([67,56])),meta(2_200_000,47,b'')]
    path=dest/"Independent type 1.mid";write(path,1,1000,[conductor,notes])
    fmt,ppq,tracks=decode(path);must(fmt==1 and ppq==1000,"Type-1 fixture broken")
    recalled=import_file(app,path,dest/"Imported")
    check_standard_import(recalled,tempos,signatures,ppq)
    n=recalled["tracks"][0]["clips"][0]["notes"][0]
    must(n["pitch"]==67 and n["channel"]==5 and abs(dec(n["beat"])-D("14.121"))<TINY
         and abs(dec(n["length"])-D("4.391"))<TINY and abs(dec(n["releaseVelocity"])-D(56)/127)<D("0.000001"),
         "Type-1 performance was not aligned with its conductor")


def manual_smpte(app,root):
    """The -29 SMF code means 30000/1001 fps, independently of the tempo map."""
    dest=root/"independent-smpte";dest.mkdir()
    division=(0xE3 << 8) | 80
    seconds_tick=D(1001)/D(30000*80)
    events=[Event(0,255,81,(1000000).to_bytes(3,"big")),
            Event(0,255,88,bytes([5,3,24,8])),
            Event(2300,255,81,(408193).to_bytes(3,"big")),
            Event(3827,255,88,bytes([7,4,24,8])),
            Event(7000,255,47,b"")]
    notes=[Event(2751,146,-1,bytes([61,94])),Event(6392,130,-1,bytes([61,34])),
           Event(7000,255,47,b"")]
    path=dest/"Drop frame.mid";write(path,1,division,[events,notes])
    fmt,decoded,tracks=decode(path)
    must(fmt==1 and decoded==division and len(tracks)==2,"SMPTE byte fixture failed")
    project=import_file(app,path,dest/"Imported")
    clock=Clock(project)
    clip=project["tracks"][0]["clips"][0]
    n=clip["notes"][0]
    for q,t in [(dec(clip["beat"])+dec(n["beat"]),2751),
                (dec(clip["beat"])+dec(n["beat"])+dec(n["length"]),6392)]:
        must(abs(clock.time(q)-t*seconds_tick)<D("1e-8"),f"SMPTE note clock drift at {t}")
    changes=meter_map(project)
    must(changes[-1][1:3]==(7,16) and abs(clock.time(changes[-1][0])-3827*seconds_tick)<D("1e-8"),
         "SMPTE time signature moved in wall time")


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument("app",type=Path);p.add_argument("output",type=Path)
    p.add_argument("--case", action="append", choices=[name for name, _, _ in cases()],
                   help="Run only the named export fixtures (repeatable).")
    args=p.parse_args();app=args.app.resolve();out=args.output.resolve()
    must(app.is_file(),"Supply the actual CLI executable")
    out.mkdir(parents=True,exist_ok=False)
    (out/"binary.sha256").write_text(hashlib.sha256(app.read_bytes()).hexdigest()+"  "+str(app)+"\n")
    results=[];errors=[]
    for name,s,crop in cases():
        if args.case and name not in args.case:
            continue
        try:
            row=audit_case(app,out,name,s,crop);results.append(row)
            print(f"{name}: max tick / continuous {row['portable_tick_max_us']:.4f} / {row['portable_continuous_max_us']:.4f} us, native {row['native_max_us']:.9f} us; stripped and both stale cases passed",flush=True)
            if max(row["portable_tick_max_us"],row["portable_continuous_max_us"])>PORTABLE_BUDGET_US:
                errors.append(f"{name}: the {PORTABLE_BUDGET_US} us timing budget for this suite was exceeded")
                print("FAIL "+errors[-1],flush=True)
        except (ValueError,OSError,KeyError,ArithmeticError) as exc:
            errors.append(f"{name}: {exc}");print("FAIL "+errors[-1],flush=True)
    if not args.case:
        try:
            manual_type1(app,out)
            print("Independent type-1 conductor plus member-channel note/release and four-byte delta passed",flush=True)
            manual_smpte(app,out)
            print("Independent -29 SMPTE file: wall-time note endpoints and off-bar signature passed",flush=True)
        except (ValueError,OSError,KeyError,ArithmeticError) as exc:
            errors.append(f"type-1: {exc}");print("FAIL "+errors[-1],flush=True)
    if results:
        with (out/"timing.csv").open("w",newline="") as f:
            w=csv.DictWriter(f,fieldnames=results[0]);w.writeheader();w.writerows(results)
    (out/"status.json").write_text(json.dumps(dict(passed=not errors,errors=errors,cases=len(results)),indent=2)+"\n")
    return int(bool(errors))

if __name__=="__main__":
    sys.exit(main())
