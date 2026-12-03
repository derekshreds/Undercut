# Spectral EQ workbench comparison

Build the native audit from an Undercut source checkout with CMake and JUCE 8.0.12. Supply a program and separately recorded key, aligned at sample zero. Both files must be 48 kHz stereo WAVs of equal length. The audit reads up to three minutes of material. It opens the installed VST3s locally.

```sh
cmake -S Scripts/benchmarks/spectral-workbench -B build/workbench-audit -DCMAKE_BUILD_TYPE=Release -DJUCE_SOURCE_DIR=/path/to/JUCE
cmake --build build/workbench-audit --config Release --target SpectralWorkbenchAudit
```

Pass the two audio files to the resulting executable to print common tonal regions. For the included Tidal performance use the Lantern pad channel stem first and the Reed lead channel stem second. The third through fifth arguments enable the audio comparisons.

```sh
SpectralWorkbenchAudit "02 Lantern pad.wav" "01 Reed lead.wav" "/candidate/Spectral EQ.vst3" "/0.9/Spectral EQ.vst3" "/path/to/new-results"
```

The scan analyses 8,192-sample signal windows at 4,096-sample steps. It ranks measured frequencies by the number of windows containing energy in both signals and reports the strongest example of each recurring note. Program and key gates reject quiet passages. A shared partial identifies a place to listen. Musical masking also depends on level, timing and listener perception.

Each program advertised by the archived VST3 is loaded in turn. Its state is then recalled by the candidate before the two renders are compared. A further check uses the most frequently shared note as the center of an external-keyed bell on band nine. It compares the native and VST3 outputs and repeats the external pass with a silent key. The output folder contains the original program, keyed print and exported native patch state. Scope is the supplied signal, settings and sample rate.

Run `verify_session.py` with the Undercut executable, audit executable, candidate Spectral EQ VST3, a Lead pocket project exported using `Scripts/render_example.py --lead-pocket`, and a fresh evidence directory. It renders the complete mix with native and external EQ, compares a disconnected key with bypass, and checks that the written range automation changes the pad. All variants are created in a temporary copy of the project.
