# Package-to-package spectral dynamics comparison

This benchmark renders the supplied Spectral EQ VST3 and the locally installed FFmpeg adrc filter. A standalone JUCE console host runs the external plug-in with stereo input, a disabled auxiliary bus, one active frequency-domain region and unity trim. It logs the normalized values and the plug-in’s own parameter text. The Python driver uses the standard library and FFmpeg.

## Reproduce

Run these commands from the workspace root. Choose new build and output directories for each run.

```sh
python3 Scripts/benchmarks/frequency-processing/adrc_build.py /path/to/JUCE /tmp/adrc-host
python3 Scripts/benchmarks/frequency-processing/adrc_compare.py \
  /tmp/adrc-host/build/adrc_host_artefacts/Release/adrc_host \
  "/path/to/Spectral EQ.vst3" "/path/to/Porcelain Room" /tmp/adrc-comparison
```

Use the executable path printed by CMake on multi-configuration generators. FFmpeg must include the adrc and loudnorm filters. The reference configuration used FFmpeg 8.1.3 and JUCE 8.0.12.

## Measurements

Both processors receive identical 48 kHz floating-point input. The VST3 uses a minimum-phase neutral static filter, an 1830 Hz bell, Q 0.82, −11 dB signed range, −33 dBFS threshold, 96% selectivity, a 6 ms attack and a 145 ms release. The new frequency-domain stage supplies the only gain change. The adrc expression uses the same continuous bell weighting and bounded gain law. A single 1875 Hz, −25 dBFS sustained sine calibrates its power threshold. The six held-out levels, off-grid and moving partials, near and far wanted tones, and 27 qualifying musical strikes do not participate in calibration.

At 48 kHz the reference applies its envelope update once per 64-sample hop. Its 5 ms minimum release label gives approximately 320 ms of attenuation engagement. A 2.265625 ms attack label gives approximately 145 ms of recovery. The benchmark measures both times from a separate level step using 24 ms windows. The CSV files preserve all measured components, while the blind pair uses separate constant loudness trims. [FFmpeg adrc documentation](https://ffmpeg.org/ffmpeg-filters.html#adrc) · [FFmpeg filter implementation](https://ffmpeg.org/doxygen/trunk/af__adrc_8c_source.html)

The music input is the collected, untreated room recording. The matching clean mallets, enclosure ring, and strike ledger identify the wanted and interfering components. The test verifies the two references sum to that source within PCM rounding. This fixed-setting comparison runs before the project's fader, effects and automation. Each output gets its own measured delay compensation.

`Comparison.md` reports measured differences and tradeoffs. `Blind/A.wav` and `Blind/B.wav` are stereo 24-bit prints. The separate listening key contains the assignment, constant gain trims, integrated loudness, true peaks, and WAV hashes. `results.json` records the VST3 binary, host and source hashes.
