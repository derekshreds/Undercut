# Parallax external calibration

Build the lightweight JUCE VST3 host, then provide the actual installed Parallax bundle and the collected 48 kHz Tidal edit pre-master. Python 3 and FFmpeg are used for the numerical checks. The command creates a new report and removes its intermediate audio.

```sh
cmake -S Scripts/benchmarks/stereo-image -B /tmp/parallax-host \
  -DCMAKE_BUILD_TYPE=Release -DJUCE_SOURCE_DIR=/path/to/JUCE
cmake --build /tmp/parallax-host --config Release --target ImageHost
python3 Scripts/benchmarks/stereo-image/qualify.py \
  /tmp/parallax-host/ImageHost_artefacts/Release/ImageHost \
  "/path/to/Parallax.vst3" \
  "/path/to/Glass Current - Tidal edit - Pre-master.wav" /tmp/parallax-results
```

The host reads the actual processor latency, flushes the delay, and returns both the leading samples and aligned program. Signed uniform widths are compared with FFmpeg extrastereo on seconds 3–11 of the original pre-master. Clipping is disabled in the reference to retain the floating-point gain law. [FFmpeg extrastereo documentation](https://ffmpeg.org/ffmpeg-filters.html#extrastereo)

The crossover experiment uses four simultaneous anti-phase tones. For each selected band, the report measures the residual Side after setting its width to zero, its solo gain, and the Mid recovered from that Side at +100%. The ideal weights are adjacent differences of the three curves `1 / (1 + (frequency / crossover)^4)`. The finite analysis aperture averages these curves across nearby frequencies. Individual frequency and band readings are preserved in the CSV. Separate fixtures exercise −100% recovery, generator output and mono folding, auditions, opacity of saved state, sample-rate scaling, VST3 host bypass and scripted automation.

The optional callback trial uses one measured second per scenario following 192 warm-up callbacks. It includes neutral, actively processed and real host crossover automation cases. The host requests a scheduler period of at least 1 ms and continues to issue buffers at their actual sample-clock cadence. On a system that refuses this scheduling request, the benchmark exits before timing that case. The plug-in editor stays closed. Neutral still traverses its delay and full stereo output meters. CPU times are from the render thread where available. The CSV records the sample count, scheduling status, wall and thread CPU percentiles, maxima and callback periods. Close other CPU-intensive jobs for a repeatable run.

```sh
ImageHost "/path/to/Parallax.vst3" timing > callback.csv
```

## High-rate transform comparison

The original 192 kHz path performed whole forward and inverse transforms at two points in each analysis hop. An initial private-module trial met all periods. The first signed candidate then exceeded 166.67 µs on 184 of 6,000 active callbacks and 158 of 6,000 automated callbacks. An interleaved repeat reproduced overruns on both signed and privately linked binaries.

The revised 176.4/192 kHz path retains the 8,192-point transform, splits it into eight decimated transforms, and distributes their combination, spectral processing and overlap-add across the same hop. In a separate old/new/new/old comparison, the original schedule missed 619 of 24,000 periods. The revised schedule missed zero of 24,000. The worst observed wall maximum moved from 488.83 µs to 64.63 µs in this paired trial. Across 20 paired renders, 48/96 kHz output was identical and the maximum high-rate difference was 1.35e−7 FS. The report for the delivered module records its own absolute timings.

For a shorter 192 kHz/32-frame run, invoke `ImageHost "/path/to/Parallax.vst3" tight`. This measures both active and automated processing.
