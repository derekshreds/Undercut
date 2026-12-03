#!/usr/bin/env python3
"""Make two anonymized, loudness-matched PCM files from synth_saw_reference output (requires FFmpeg)."""
import argparse
import json
import math
from pathlib import Path
import random
import subprocess


def read_levels(path):
    cmd = ["ffmpeg", "-nostdin", "-hide_banner", "-nostats", "-i", str(path), "-af",
           "loudnorm=I=-20:TP=-1:LRA=11:print_format=json", "-f", "null", "-"]
    result = subprocess.run(cmd, capture_output=True, text=True, check=True)
    start = result.stderr.rfind('{'); end = result.stderr.find('}', start)
    if start < 0 or end < 0:
        raise RuntimeError("FFmpeg did not return loudness statistics")
    stats = json.loads(result.stderr[start:end+1]); integrated, peak = float(stats['input_i']), float(stats['input_tp'])
    if not math.isfinite(integrated) or not math.isfinite(peak):
        raise ValueError(f"Silent or invalid reference: {path}")
    return integrated, peak


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    parser.add_argument('--seed', type=int, default=19328, help='Reproducible blind ordering')
    args = parser.parse_args(); args.destination.mkdir(parents=True, exist_ok=True)
    sources = [(name, args.source/f'{name} raw.wav') for name in ('Surge', 'Vector')]
    random.Random(args.seed).shuffle(sources)
    levels = [read_levels(path) for _,path in sources]
    target = min(-20., *(i + (-1.0 - tp) for i,tp in levels))
    key = {'method':'One constant stereo gain per six-second file; no limiting or dynamics processing',
           'targetLUFS':target,'matchingToleranceLU':0.1,'files':{}}
    measured = []
    for label,(name,source),(initial,_) in zip(('A','B'), sources, levels):
        dest = args.destination/f'Saw {label}.wav'; gain = target - initial
        subprocess.run(['ffmpeg','-nostdin','-v','error','-y','-i',str(source),'-map_metadata','-1',
                        '-af',f'volume={gain:.8f}dB','-ar','48000','-c:a','pcm_s24le','-bitexact',str(dest)],check=True)
        i, tp = read_levels(dest); measured.append(i)
        key['files'][dest.name] = dict(synth=name, sourceLUFS=initial, gainDb=gain, integratedLUFS=i, truePeakDbTP=tp)
        print(f'{dest.name}: {i:.2f} LUFS, {tp:.2f} dBTP')
    if abs(measured[0]-measured[1])>.1:
        raise RuntimeError('A/B loudness match exceeded 0.1 LU')
    (args.destination/'Answer key.json').write_text(json.dumps(key,indent=2)+'\n',encoding='utf-8')

if __name__ == '__main__':
    main()
