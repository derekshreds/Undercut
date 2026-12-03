"""Compare a packaged Spectral EQ VST3 with FFmpeg adrc using one calibration signal."""
import argparse
import array
import csv
import hashlib
import json
import math
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile

RATE = 48000
TAU = 2 * math.pi
CENTER, Q, THRESHOLD, DEPTH = 1830., .82, -33., 11.
CALIBRATION_DB = -25.
PITCH = 1875.
MUSIC = Path("Sources/Recordings/Porcelain mallets - room take.wav")


def run(args, input_data=None):
    completed = subprocess.run(args, input=input_data, capture_output=True)
    if completed.returncode:
        raise RuntimeError(completed.stderr.decode(errors="replace")[-3000:])
    return completed


def sha(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1048576):
            h.update(chunk)
    return h.hexdigest()


def samples(data):
    result = array.array("f")
    result.frombytes(data)
    if sys.byteorder != "little":
        result.byteswap()
    return result


def stereo(left, right=None):
    result = array.array("f", [0.]) * (2 * len(left))
    result[0::2] = array.array("f", left)
    result[1::2] = array.array("f", right if right is not None else left)
    return result


def as_le(x):
    if sys.byteorder == "little":
        return x.tobytes()
    copied = x[:]
    copied.byteswap()
    return copied.tobytes()


def db(x):
    return 20 * math.log10(max(1e-12, x))


def sine(f0, slope, frame):
    t = frame / RATE
    return math.sin(TAU * (f0 * t + .5 * slope * t * t))


def fixture(parts, duration):
    # Dual-mono isolates frequency response from the processors' different stereo linking.
    return stereo([sum(10 ** (level / 20) * sine(hz, slope, i) for hz, slope, level in parts)
                   for i in range(round(duration * RATE))])


def amplitude(x, f0, slope, start, length):
    # Hann-windowed coherent demodulation. With linear drift, the reference phase
    # integrates the true fixture frequency instead of rounding to an FFT bin.
    l = r = 0j
    for j in range(length):
        t = (start + j) / RATE
        phase = -TAU * (f0 * t + .5 * slope * t * t)
        w = (.5 - .5 * math.cos(TAU * j / length)) * complex(math.cos(phase), math.sin(phase))
        l += x[2 * (start+j)] * w
        r += x[2 * (start+j)+1] * w
    return 4 / length * math.sqrt((abs(l)**2 + abs(r)**2) / 2)


def expression(threshold):
    # A signed, bounded per-bin transfer and a bell-shaped gain region. Only
    # the FFmpeg power threshold is fitted on the one labelled calibration tone.
    ratio = "max(f,1)/1830-1830/max(f,1)"
    return ("adrc=transfer='p-11*clip((p-(" + format(threshold, ".9f")
            + "))/12,0,1)/(1+pow(0.82*(" + ratio + "),2))':attack=2.265625:release=5")


class Comparison:
    def __init__(self, args, scratch):
        self.args, self.scratch = args, scratch
        self.ffmpeg = [args.ffmpeg, "-nostdin", "-hide_banner"]
        self.raw = ["-f", "f32le", "-ar", str(RATE), "-ac", "2"]
        self.vst_delay = self.ff_delay = 0
        self.logs = {}

    def hosted(self, x, mode="active", align=True):
        source, dest = self.scratch / "input.f32", self.scratch / "output.f32"
        source.write_bytes(as_le(x))
        proc = run([self.args.host, self.args.vst, source, dest, mode])
        log = proc.stdout.decode()
        assert "hosted=VST3-Spectral EQ" in log
        self.logs[mode] = log
        y = samples(dest.read_bytes())
        if not align:
            return y
        assert len(y) == len(x) + self.vst_delay * 2
        return y[2*self.vst_delay:2*self.vst_delay+len(x)]

    def ff(self, x, filt, align=True):
        tail = bytes(8192 * 8)
        y = samples(run(self.ffmpeg + ["-loglevel", "error", *self.raw, "-i", "pipe:0", "-af", filt,
                                       "-c:a", "pcm_f32le", "-f", "f32le", "pipe:1"], as_le(x)+tail).stdout)
        if not align:
            return y
        assert len(y) >= 2 * self.ff_delay + len(x)
        return y[2*self.ff_delay:2*self.ff_delay+len(x)]

    def read_wav(self, path):
        # Preserve the phase and project source gain. No project fader, pan,
        # automation, master, limiter, resampling or normalization is applied.
        return samples(run(self.ffmpeg + ["-loglevel", "error", "-i", path, "-c:a", "pcm_f32le",
                                          "-f", "f32le", "-ar", str(RATE), "-ac", "2", "pipe:1"]).stdout)

    def loudness(self, x):
        measurement = run(self.ffmpeg + ["-nostats", "-loglevel", "info", *self.raw, "-i", "pipe:0", "-af",
                                         "loudnorm=I=-23:TP=-1:LRA=11:print_format=json", "-f", "null", "-"], as_le(x))
        stats = json.loads(re.search(r'\{\s*"input_i".*?\}', measurement.stderr.decode(), re.S).group())
        return float(stats["input_i"]), float(stats["input_tp"])

    def save_audition(self, x, gain, file):
        run(self.ffmpeg + ["-loglevel","error", *self.raw, "-i","pipe:0", "-af", f"volume={gain:.6f}dB",
                           "-map_metadata","-1","-c:a","pcm_s24le",file], as_le(x))


def bin_path(vst):
    if vst.is_file():
        return vst
    candidates = [p for p in vst.rglob("*") if p.is_file() and (
        p.parent.name == "MacOS" or p.suffix in (".so", ".vst3"))]
    if len(candidates) != 1:
        raise ValueError("Expected one VST3 module binary in supplied bundle")
    return candidates[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ["host", "vst", "project", "output"]:
        parser.add_argument(name, type=Path)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    args = parser.parse_args()
    for name in ["host","vst","project","output"]:
        setattr(args,name,getattr(args,name).resolve())
    out = args.output
    out.mkdir(parents=True,exist_ok=False)
    with tempfile.TemporaryDirectory() as temp:
        c = Comparison(args, Path(temp))
        impulses = array.array("f",[0.]) * (RATE*2)
        impulses[24000],impulses[24001] = .5,.4
        neutral_v = c.hosted(impulses, "neutral", False)
        neutral_f = c.ff(impulses, "adrc=transfer=p", False)
        def alignment(y):
            pos = max(range(0,len(y),2),key=lambda i:abs(y[i]))
            shift = pos//2-12000
            residual = max(abs(y[2*shift+i]-s) for i,s in enumerate(impulses))
            assert shift>=0 and residual<1e-5
            return shift,residual
        c.vst_delay,vst_res = alignment(neutral_v)
        c.ff_delay,ff_res = alignment(neutral_f)
        assert f"latency={c.vst_delay}\n" in c.logs["neutral"]
        print(f"Measured VST3 / FFmpeg offsets {c.vst_delay} / {c.ff_delay}",flush=True)

        calibration = fixture([(PITCH,0,CALIBRATION_DB)],4.)
        start,n=round(3.4*RATE),round(.48*RATE)
        source_level=amplitude(calibration,PITCH,0,start,n)
        def gain(y):return db(amplitude(y,PITCH,0,start,n)/source_level)
        vst_gain=gain(c.hosted(calibration))
        assert -10.5<vst_gain<-.5,"Calibration must lie inside the active, unsaturated transfer"
        low,high=-130.,60.
        for _ in range(17):
            mid=(low+high)/2
            if gain(c.ff(calibration,expression(mid)))<vst_gain:
                low=mid
            else:
                high=mid
        threshold=(low+high)/2
        filt=expression(threshold)
        ff_gain=gain(c.ff(calibration,filt))
        assert abs(ff_gain-vst_gain)<.015
        settings={"frequency_hz":CENTER,"q":Q,"source_threshold_dbfs":THRESHOLD,"range_db":-DEPTH,
                  "selectivity_percent":96,"attack_ms":6,"release_ms":145,"detector":"internal absolute",
                  "ff_attack_label_ms":2.265625,"ff_release_label_ms":5.,"measurement_sample_rate":RATE,"calibration_hz":PITCH,"calibration_input_dbfs":CALIBRATION_DB,
                  "ff_calibrated_threshold_power_db":threshold,"vst_calibration_gain_db":vst_gain,
                  "ff_calibration_gain_db":ff_gain,"ff_filter":filt,"vst_latency_samples":c.vst_delay,
                  "ff_latency_samples":c.ff_delay,"vst_neutral_max_error":vst_res,"ff_neutral_max_error":ff_res}
        (out/"settings.json").write_text(json.dumps(settings,indent=2)+"\n")
        (out/"vst-settings.txt").write_text(c.logs["active"])
        print(f"Single calibration: {vst_gain:.4f} dB VST3, {ff_gain:.4f} dB FFmpeg, threshold {threshold:.5f}",flush=True)

        rows=[]
        def observe(case,x,v,f,label,hz,slope,start,length):
            a=amplitude(x,hz,slope,start,length)
            rows.append(dict(fixture=case,component=label,initial_hz=hz,drift_hz_per_s=slope,
                             start_frame=start,length=length,source_peak_dbfs=db(a),
                             vst_delta_db=db(amplitude(v,hz,slope,start,length)/a),
                             ff_delta_db=db(amplitude(f,hz,slope,start,length)/a)))
        for level in [-45,-34,-30,-27,-21,-15]:
            x=fixture([(PITCH,0,level)],4.);v=c.hosted(x);f=c.ff(x,filt)
            observe(f"held level {level}",x,v,f,"resonance",PITCH,0,start,n)
        experiments=[
            ("common grid",[(1875,0,-17),(1750,0,-39),(7031.25,0,-39)]),
            ("off grid",[(1923.4,0,-17),(1771.7,0,-39),(7031.25,0,-39)]),
            ("drifting ring",[(1630,215,-17),(2393,0,-39),(7031.25,0,-39)])]
        for case,parts in experiments:
            x=fixture(parts,2.);v=c.hosted(x);f=c.ff(x,filt)
            for j,(hz,slope,_) in enumerate(parts):
                for begin in ([.4,.9,1.45] if case=="drifting ring" else [.9]):
                    observe(case,x,v,f,["resonance","nearby wanted","outside wanted"][j],hz,slope,
                            round(begin*RATE),round(.28*RATE))
        # Identical amplitude step, independent of calibration. Estimate elapsed
        # times at 63.2% settled log attenuation / 36.8% remaining on release.
        initial, stepped, restored = .7, 2.7, 3.7
        x=stereo([sine(PITCH,0,i)*10**((-12 if initial*RATE<=i<stepped*RATE else -43)/20)
                  for i in range(round(restored*RATE))])
        ballistics={}
        for name,y in (("vst",c.hosted(x)),("ff",c.ff(x,filt))):
            width=round(.024*RATE)
            def instantaneous(t):
                ix=round(t*RATE)-width//2
                return db(amplitude(y,PITCH,0,ix,width)/amplitude(x,PITCH,0,ix,width))
            steady=instantaneous(2.55)
            def crossing(origin,predicate):
                for ms in range(12,701,2):
                    if predicate(instantaneous(origin+ms/1000)):
                        return ms
                return None
            ballistics[name]={"settled_attenuation_db":steady,
                              "first_window_center_ms":12,
                              "63_percent_engage_ms":crossing(initial,lambda g:g<=steady*(1-math.exp(-1))),
                              "37_percent_return_ms":crossing(stepped,lambda g:g>=steady*math.exp(-1))}
        (out/"step-response.json").write_text(json.dumps(ballistics,indent=2)+"\n")
        with (out/"held-out.csv").open("w",newline="") as fh:
            writer=csv.DictWriter(fh,fieldnames=list(rows[0]));writer.writeheader();writer.writerows(rows)

        reference_dir=args.project/"Sources/References"
        sources=[args.project/MUSIC,reference_dir/"Mallets - clean.wav",reference_dir/"Enclosure ring.wav",
                 reference_dir/"Strike log.json"]
        room,clean,rings=[c.read_wav(path) for path in sources[:3]]
        strikes=json.loads(sources[3].read_text(encoding="utf-8-sig"))
        assert len(room)==len(clean)==len(rings)
        residual=max(abs(x+y-z) for x,y,z in zip(clean,rings,room))
        assert residual<2.e-7
        vst=c.hosted(room);ff=c.ff(room,filt)
        hits=[]
        for idx,hit in enumerate(strikes):
            if not hit["ringHz"]: continue
            at=hit["frame"]+7200
            stop=strikes[idx+1]["frame"] if idx+1<len(strikes) else len(room)//2
            width=min(9600,stop-at-192)
            if width<4096:continue
            # Exclude hits whose short analysis windows lack a labelled component.
            if amplitude(rings,hit["ringHz"],0,at,width)<.004 or amplitude(clean,hit["rimHz"],0,at,width)<.0007:continue
            entry={"strike_index":idx,"start_frame":at,"length":width}
            for label,hz in (("ring",hit["ringHz"]),("wanted_rim",hit["rimHz"])):
                entry[label+"_hz"]=hz
                ref=amplitude(room,hz,0,at,width)
                for name,y in (("vst",vst),("ff",ff)):
                    entry[name+"_"+label+"_delta_db"]=db(amplitude(y,hz,0,at,width)/ref)
            hits.append(entry)
        assert len(hits)>=12
        with (out/"porcelain-strikes.csv").open("w",newline="") as fh:
            writer=csv.DictWriter(fh,fieldnames=list(hits[0]));writer.writeheader();writer.writerows(hits)
        med={k:statistics.median(i[k] for i in hits) for k in hits[0] if k.endswith("_db")}
        original={n:c.loudness(v) for n,v in (("Spectral EQ",vst),("FFmpeg adrc",ff))}
        target=min(min(level for level,peak in original.values()),min(level-peak-1 for level,peak in original.values()))
        blind_dir=out/"Blind";blind_dir.mkdir()
        ids=["Spectral EQ","FFmpeg adrc"]
        # Deterministic, hashed assignment. File names and WAV tags reveal no identity.
        if int(sha(sources[0])[-8:],16)%2:ids.reverse()
        key={}
        for label,identity in zip(("A","B"),ids):
            raw=vst if identity=="Spectral EQ" else ff
            adjustment=target-original[identity][0]
            dest=blind_dir/(label+".wav");c.save_audition(raw,adjustment,dest)
            loudness,peak=c.loudness(c.read_wav(dest))
            key[label]=dict(processor=identity,gain_db=adjustment,integrated_lufs=loudness,true_peak_dbtp=peak,
                            sha256=sha(dest))
        assert abs(key["A"]["integrated_lufs"]-key["B"]["integrated_lufs"])<.13
        (out/"Listening key.json").write_text(json.dumps(key,indent=2)+"\n")
        def binary_version():
            return run([args.ffmpeg,"-version"]).stdout.decode().splitlines()[:2]
        report=dict(ffmpeg=binary_version(),host_sha256=sha(args.host),vst_binary=bin_path(args.vst).name,
                    vst_binary_sha256=sha(bin_path(args.vst)),sources={str(p.relative_to(args.project)):sha(p) for p in sources},
                    fixture_script_sha256=sha(Path(__file__)),host_source_sha256=sha(Path(__file__).with_name("adrc_host.cpp")),
                    music_frames=len(room)//2,component_sum_max_error=residual,measured_strikes=len(hits),
                    musical_medians_db=med,original_music_lufs_dbtp=original,matched_target_lufs=target,
                    rms_error_vs_clean=dict(vst=math.sqrt(sum((a-b)**2 for a,b in zip(vst,clean))/len(clean)),
                                             ff=math.sqrt(sum((a-b)**2 for a,b in zip(ff,clean))/len(clean))))
        (out/"results.json").write_text(json.dumps(report,indent=2)+"\n")
        settled=max(abs(r["vst_delta_db"]-r["ff_delta_db"]) for r in rows if r["fixture"].startswith("held level"))
        summary=[
            "# Spectral EQ and FFmpeg adrc",
            "",
            f"One static absolute bell was calibrated at {PITCH:.0f} Hz and {CALIBRATION_DB:.0f} dBFS. "
            f"The VST3 measured {vst_gain:.4f} dB gain and FFmpeg measured {ff_gain:.4f} dB. "
            f"The largest difference on the six held-out, settled levels from −45 to −15 dBFS was {settled:.3f} dB.",
            "",
            "| Stimulus and measured component | Spectral EQ | FFmpeg adrc |",
            "|---|---:|---:|",
        ]
        for r in rows:
            if r["start_frame"]==round(.9*RATE) and r["fixture"] in ("common grid","off grid","drifting ring"):
                summary.append(f"| {r['fixture'].capitalize()}, {r['component']} | "
                               f"{r['vst_delta_db']:+.3f} dB | {r['ff_delta_db']:+.3f} dB |")
        for name,field in (("Porcelain enclosure ring","ring"),("Porcelain wanted rim","wanted_rim")):
            summary.append(f"| {name}, median of {len(hits)} strikes | {med['vst_'+field+'_delta_db']:+.3f} dB | "
                           f"{med['ff_'+field+'_delta_db']:+.3f} dB |")
        def timing(name,field):
            value=ballistics[name][field]
            return "≤12" if value==12 else (str(value) if value is not None else ">700")
        summary.extend([
            "",f"Independent neutral impulse tests measured {c.vst_delay} samples ({1000*c.vst_delay/RATE:.2f} ms) "
            f"for Spectral and {c.ff_delay} samples ({1000*c.ff_delay/RATE:.2f} ms) for adrc. "
            "Each print was aligned by its measured offset before analysis. The DAW track fader, master, sends "
            "and automation are outside this fixed-setting comparison.",
            "",f"The common recovery test reached 37% of the prior attenuation at {timing('vst','37_percent_return_ms')} ms "
            f"and {timing('ff','37_percent_return_ms')} ms. At 63% engagement the measurements were "
            f"{timing('vst','63_percent_engage_ms')} ms and {timing('ff','63_percent_engage_ms')} ms using "
            "24 ms analysis windows and a 2 ms search grid. The earliest window entirely after each step is centered at 12 ms.",
            "",f"The blind files are {len(room)/(2*RATE):.3f} seconds of original stereo Porcelain mallets. "
            f"A and B measure {key['A']['integrated_lufs']:.2f} and {key['B']['integrated_lufs']:.2f} LUFS "
            "after constant output trims. Open Listening key.json after listening. Source-preserving metrics in "
            "held-out.csv and porcelain-strikes.csv use the untrimmed, latency-aligned floating-point outputs.",
            "", "Spectral uses a 2048-sample analysis window with linked stereo detection and a 2560-sample delay. "
            "The independent reference uses shorter windows and per-channel detection. The identical first-order "
            "bell weighting and calibrated steady gain leave different frequency resolution, latency and response times. "
            "These measurements describe the listed settings and audio.",
            "", "FFmpeg documents the per-bin transfer expression and its power and frequency variables. "
            "[FFmpeg adrc documentation](https://ffmpeg.org/ffmpeg-filters.html#adrc)",
            "", "The reference updates its envelope once per hop. Its release coefficient controls increasing "
            "attenuation. Here the shortest 5 ms release label produces about 320 ms engagement. Its 2.265625 ms "
            "attack label gives about 145 ms recovery. "
            "[FFmpeg filter implementation](https://ffmpeg.org/doxygen/trunk/af__adrc_8c_source.html)",
            "",
        ])
        (out/"Comparison.md").write_text("\n".join(summary))
        print(f"Measured {len(rows)} held-out components and {len(hits)} Porcelain strikes. {med}",flush=True)

if __name__=="__main__":
    main()
