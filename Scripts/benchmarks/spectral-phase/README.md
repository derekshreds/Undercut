# Spectral EQ callback timing

The runner measures Standard, High and Maximum resolution in the production linear-phase processor under paced 48 and 96 kHz callbacks at 32, 64 and 128 samples. It uses eight active bands with mixed stereo, left/right and mid/side placement. In the automation pass, every callback changes each band's frequency, gain and Q. The processor captures curve changes on a source-timed control grid, designs kernels on its worker and crossfades them across four convolution partitions.

```sh
cmake -S Scripts/benchmarks/spectral-phase -B build/spectral-timing -DCMAKE_BUILD_TYPE=Release
cmake --build build/spectral-timing --target undercut_spectral_timing --config Release
build/spectral-timing/undercut_spectral_timing_artefacts/Release/undercut_spectral_timing > spectral-callbacks.csv
```

An existing JUCE checkout can be supplied with `-DJUCE_SOURCE_DIR=/path/to/JUCE`. Use the executable's `.exe` suffix on Windows. Supply `0`, `1` or `2` as the first argument to time one resolution. Supply `--response` to write a separate 120-row CSV comparing the measured FIR impulse at 18–30 Hz with an independent RBJ transfer function for a 20 Hz, Q 12, −12 dB bell at 44.1, 48, 88.2, 96 and 192 kHz. The same run checks the editor’s finite-window preview against those audio measurements. `--tone` fits ten cycles of a steady 20 Hz sine after the full impulse history has been primed and writes gain and latency-corrected phase for all 15 rate/resolution combinations.

Each timing condition primes two compensated delays plus a control interval, then records two seconds. The reported active MiB covers the selected engine and its allocated DSP vectors. Platform FFT tables and worker stacks are excluded. Previously visited tiers are retained for reuse until the processor is destroyed. Sample synthesis and delivery of parameter events take place outside the timed call. CSV fields report wall and callback-thread CPU time in microseconds, including p99, worst callbacks that complete an FFT partition, observed deadline overruns, and delayed kernel publications. The worker uses separate CPU time. The runner requests an audio-priority thread and records whether the platform granted it. It uses no sound device. Results describe this plug-in and machine under the stated load; measure your session's complete audio graph separately.
