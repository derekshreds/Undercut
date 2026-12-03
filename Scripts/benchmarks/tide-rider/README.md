# Tide Rider external qualification

Build the independent JUCE VST3 host, then provide the actual Tide Rider bundle and the original stereo Porcelain Room mallets recording. Python 3 and FFmpeg supply the waveform and EBU R128 measurements.

```sh
cmake -S Scripts/benchmarks/tide-rider -B /tmp/tide-host \
  -DCMAKE_BUILD_TYPE=Release -DJUCE_SOURCE_DIR=/path/to/JUCE
cmake --build /tmp/tide-host --config Release --target RiderHost
python3 Scripts/benchmarks/tide-rider/qualify.py \
  /tmp/tide-host/RiderHost_artefacts/Release/RiderHost \
  "/path/to/Tide Rider.vst3" "/path/to/Porcelain mallets - room take.wav" \
  /tmp/tide-results
```

The output directory must be new or empty. The test calibrates its steady input signals against FFmpeg’s measured 400 ms momentary loudness, then measures the external VST3 program output in the same physical units. It separately tests bounded moves, direction-dependent step response, digital silence, music-bed availability, all four mono/stereo main/key combinations, irregular host blocks, automation and opaque state. The musical stimulus applies common deterministic level offsets to the original recording; the two independent processors receive exactly the same samples. Each blind output gets one constant stereo gain. FFmpeg dynaudnorm uses a centered frame neighbourhood, while Tide Rider tracks the program causally. [FFmpeg EBU R128](https://ffmpeg.org/ffmpeg-filters.html#ebur128-1) · [FFmpeg Dynamic Audio Normalizer](https://ffmpeg.org/ffmpeg-filters.html#dynaudnorm)

The standalone renderer accepts `RiderHost bundle.vst3 config.json input.f32 output.f32`. The raw input is little-endian float32 interleaved per frame, program channels first and optional bed channels second. Configuration selects sample rate, actual bus counts, host block pattern, physical parameter values, zero-based factory program, and optional frame-stamped parameter changes. All reported audio comes from the instantiated VST3.

For a short callback trial, invoke `RiderHost "/path/to/Tide Rider.vst3" timing`. The editor stays closed, the host requests a supported realtime scheduler period and delivers 64- or 32-frame buffers on their sample clock. Each case has 160 warm-up callbacks followed by one measured second. The CSV records actual elapsed and thread-CPU times. On macOS the optional counter intercepts malloc, calloc, realloc and posix_memalign on the render thread only. A positive allocation-control check must succeed before the host reports a count; −1 means unmeasured.

```sh
cmake --build /tmp/tide-host --config Release --target TideHeapWatch
DYLD_INSERT_LIBRARIES=/tmp/tide-host/libTideHeapWatch.dylib \
  /tmp/tide-host/RiderHost_artefacts/Release/RiderHost "/path/to/Tide Rider.vst3" timing
```
