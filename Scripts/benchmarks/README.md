# Independent offline audio comparisons

These console tools process generated, deterministic signals without opening an audio device. Use an existing JUCE checkout or an installed JUCE 8 CMake package. From the repository root on macOS, run

```sh
cmake -S Scripts/benchmarks -B build/reference-tools -DCMAKE_BUILD_TYPE=Release -DJUCE_SOURCE_DIR="$PWD/build/deps/JUCE"
cmake --build build/reference-tools --config Release --target undercut_apple_reference undercut_synth_reference
```

**Stock Apple limiter.** Run the generated `undercut_apple_reference` executable with an absolute path to Beacon Limiter.vst3. Add `--both` to test the candidate's true-peak mode as well. The host needs access to the native macOS Audio Component registry. It uses the installed AUPeakLimiter, a 48 kHz/128-frame stereo float stream, a sub-threshold gain probe, a sustained +6 dBFS 1 kHz tone, and repeated 12 ms bursts. The reported impulse latency aligns the measurement windows. The harmonic figure covers H2–H10 relative to the fundamental during the settled tone. The output also reports its float fixture floor. True-peak and perceived quality require separate analysis.

**Surge XT versus Vector Poly.** Retrieve the macOS plug-ins-only archive from the official [Surge XT 1.3.4 release](https://github.com/surge-synthesizer/releases-xt/releases/tag/1.3.4). Extract only `Surge XT.vst3` to a working directory. The simple built-in Classic oscillator does not require the factory sound library. `SURGE_DATA_HOME` can point to an empty directory inside that workspace. Surge may also try to initialize its normal user preset directory. The recorded benchmark ran under a workspace-write sandbox that denied this optional write. No system installation was used.

Run `undercut_synth_reference` with absolute paths for Surge XT.vst3, Vector Poly.vst3, and an output directory. The tool verifies Surge's one-voice Classic saw configuration and sets phase retrigger, then selects a one-voice saw in Vector, with both synths' filters bypassed. The envelope settings are 5 ms attack, full sustain and 40 ms release. Results apply to these settings and this host. Envelope curves and initial waveform phase are specific to each synth. Steady-state magnitude measurements avoid interpreting their phase differences as distortion.

The default Vector bandwidth for this comparison is Extended. Pass `--smooth` as a final argument for the legacy oscillator response. Both synths receive identical sample-offset MIDI at 48 kHz with a 128-frame host buffer. The analyzer reports relative threshold-crossing shifts, the level of a legal upper saw harmonic, one predicted folded harmonic, and integrated off-harmonic energy. A Blackman–Harris window covers 65,536 samples; the integrated metric excludes bins within eight FFT bins of measured harmonics. The report includes the ideal harmonic-sum saw's numerical floors. Integrated residual includes modulation, noise and window leakage, and the selected folded line is only one frequency per note.

For listening, use the generated float renders with the level matcher

```sh
python3 Scripts/benchmarks/level_match_saw.py /absolute/path/to/raw-renders /absolute/path/to/blind-pair
```

It measures integrated loudness using FFmpeg, applies one fixed gain per stereo file, and verifies the resulting 48 kHz, 24-bit pair within 0.1 LU. Load Saw A and Saw B into Reference, then open the separate answer key when ready. This is a listening aid for one monophonic patch.

For a same-input musical limiter comparison, pass an absolute Beacon VST3 path, `--music`, a 48 kHz stereo premaster WAV and a new output directory to `undercut_apple_reference`. It measures the test-tone operating point, uses the same source/input drive for both processors, removes their measured delays and attenuates both WAVs to the same gated program loudness. The two files are randomized and the settings/mapping are in a separate answer key. Use Undercut’s **Compare** window to listen and record your own preference.

**Ember and Drift.** Build `undercut_compact_synth_audit` and pass the absolute suite folder, optionally followed by `--legacy` or `--bandlimited`. The harness measures the actual VST3s over MIDI notes 36, 69, 96, 108 and 120, at both ends of waveform blend and detune, with additional low-cutoff probes. Its independent additive reference includes only legal saw/pulse harmonics, the intended sine/sub oscillator, stereo weights and the steady-state transfer of the one-pole filter. The output reports off-harmonic residual and the strongest bin outside the expected components, together with the ideal model's analysis floor. A separate A4 fixture steps the output gain or cutoff at ten different phases and compares the first changed sample with an unchanged render.

**Halo Reverb and Apple MatrixReverb.** Build `undercut_reverb_reference` in the same macOS benchmark tree and give it the Halo VST3 path, an original 48 kHz stereo WAV and a new directory. The plug-ins receive the same dry program, 128-frame blocks, plus four seconds to decay. The tool measures unweighted stereo T20/T30 from an impulse using backward integration and least-squares regression. It also measures three narrowband decay times and late interchannel correlation. For the Apple comparison it holds the measured broadband T20 approximately equal, matches the wet returns, adds back the same original input and then matches the final gated program levels. The randomized file mapping is saved separately. A 64-frame real-time stress profile sweeps pre-delay and size and prints callback percentiles for that machine.


**Recorded performances and comp playback.** Create the original keys example with `Undercut --create-demo "<new project path>" --takes`. Run `python3 Scripts/benchmarks/verify_comp.py "<app executable>" "<project path>"`. The harness independently renders a unity-gain dry keys stem, verifies every interior stereo frame against the selected raw performance and checks the original WAV hashes. Join guards omit intentional crossfades. The native suite separately exercises the transition law, bounds, split continuity and placement after latency compensation.
