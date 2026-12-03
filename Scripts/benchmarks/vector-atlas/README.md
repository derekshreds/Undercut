# Vector Atlas external reference

This benchmark uses JUCE 8.0.12 as an independent VST3 host. The test program links JUCE and loads both released instruments dynamically. To replay, supply the original 0.12.0 Vector Poly, current 0.13.0 Vector Poly, Surge XT 1.3.4, Python 3 and FFmpeg.

```sh
cmake -S Scripts/benchmarks/vector-atlas -B /tmp/atlas-host \
  -DJUCE_SOURCE_DIR=/path/to/JUCE -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/atlas-host --config Release --target AtlasHost
python3 Scripts/benchmarks/vector-atlas/compare.py \
  /tmp/atlas-host/AtlasHost_artefacts/Release/AtlasHost \
  "/path/to/0.12/Vector Poly.vst3" "/path/to/0.13/Vector Poly.vst3" \
  "/path/to/Surge XT.vst3" /tmp/atlas-results
```

Use an empty output directory. The host saves the older synth’s 23 real, opaque states and reference PCM. It plays a prior preset before every restore so the reference and candidate have equivalent processing histories. The candidate always plays an active four-corner patch first. Both processors receive the same transport, 48 kHz sample clock, 128-frame blocks and expressive MIDI score.

The included calibration state was saved from the real 0.13 VST3 editor using its Capture knobs buttons. Its single saw oscillator, 5 ms attack and 90 ms release expose the cutoff and gain motion. On macOS the optional `AuthorAtlas` target reproduces the fixture by opening the plug-in’s own Cocoa window. First run `AtlasHost "/path/to/Vector Poly.vst3" /tmp/fixture base`, then run `AuthorAtlas "/path/to/Vector Poly.vst3" /tmp/fixture/Base.state /tmp/fixture/Calibration.state`. The main comparison accepts this state with `--calibration`.

The Surge host selects Classic saw and Serial 1 with the Standard LP 12 dB filter. The Init preset’s filter-enable switch is independent of the automatable filter type. The host toggles that switch in Surge’s own VST3 preset, verifies its recalled value, and measures harmonic energy to confirm an audible cutoff change. X and Y are delivered as two physical parameter trajectories in Surge. The recorded blind pair uses the same notes and timings, followed by independent constant-gain loudness matching. [Surge XT filter configuration and controls](https://surge-synthesizer.github.io/manual-xt/#filter-controls)

For the optional paced callback trial, run each plug-in separately on the same quiet machine and redirect each CSV to a new file. Pass the two files to the comparison with `--timing old.csv new.csv`.

```sh
AtlasHost "/path/to/0.12/Vector Poly.vst3" /tmp/fixture timing > old.csv
AtlasHost "/path/to/0.13/Vector Poly.vst3" /tmp/fixture timing > new.csv
```

The anti-alias check measures the first folded harmonic of sustained MIDI 96, 102, 108 and 113 at three static field positions. Its narrow-frequency projection uses a 32,768-sample Hann window after half a second of settling. The CSV identifies each tested harmonic, folded frequency and relative level. The transfer table uses the first sustained A2, comparing harmonics 16–64 with harmonics 1–8 for filter movement and RMS for amplitude movement.

## Key-release articulation

The same external host measures 0.15 Vector Poly against each of the 26 opaque 0.14 factory states and against the real Surge XT 1.3.4 per-note release-velocity modulator. The following command uses a fresh output directory.

```sh
python3 Scripts/benchmarks/vector-atlas/key_lift.py \
  /tmp/atlas-host/AtlasHost_artefacts/Release/AtlasHost \
  "/path/to/0.14/Vector Poly.vst3" "/path/to/0.15/Vector Poly.vst3" \
  "/path/to/Surge XT.vst3" /tmp/key-lift-results
```

The comparison includes 45 release-slope measurements across poly, mono and legato, overlapped non-priority keys, an independent filter-release test, two Touch factory presets, opaque-state recall and a nine-second blind listening pair. The sostenuto fixtures separately verify captured and newly played notes on individual channels and both MPE managers. The generic host delivers its manager-zone configuration packets in successive callbacks before the first note. A coalesced same-frame RPN sequence can be reordered by a generic VST3 host. Undercut’s native and qualified external Vector paths have separate project-render and rolling-seek regressions for that case.

Surge's native patch XML identifies per-note release velocity as source 30, and accepts a modulation route on its scene A envelope release. The host edits a copy of the plug-in’s own returned component state and verifies the restored route before producing audio. Both test patches use one saw, an 800 ms base release and signed two-octave depth. Time to −12 dB uses a centered 25 ms RMS measurement. Its value depends on the shape of each instrument's envelope. [Surge XT manual](https://surge-synthesizer.github.io/manual-xt/index.html) · [Surge 1.3.4 modulation sources](https://github.com/surge-synthesizer/surge/blob/release_xt_1.3.4/src/common/ModulationSource.h) · [Surge patch serialization](https://github.com/surge-synthesizer/surge/blob/release_xt_1.3.4/src/common/SurgePatch.cpp)
