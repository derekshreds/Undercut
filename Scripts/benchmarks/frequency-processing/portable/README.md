# Frequency kernel qualification

This standalone target compiles the workstation’s frequency dynamics implementation, parameter types and signal tests. On Windows the application and VST3 use the bundled single-precision PFFFT 1.3.0 transform. The portable target uses that same backend. The Apple reference can be built using `-DUNDERCUT_TEST_APPLE_FFT=ON -DJUCE_SOURCE_DIR=/path/to/JUCE`. The desktop application still needs the Windows SDK and JUCE build prerequisites.

```sh
cmake -S Scripts/benchmarks/frequency-processing/portable -B build/frequency-kernel -DCMAKE_BUILD_TYPE=Release
cmake --build build/frequency-kernel --config Release
python3 Scripts/benchmarks/frequency-processing/portable/parity.py fixture input.f32
```

Run `frequency_kernel input.f32 unique-output.f32` on each platform with the identical input. The executable checks FFT normalization, selective and wide detection, positive and negative gain, stereo placement, key routing, response times, delays and arbitrary block segmentation. Then it renders a common four-channel fixture at 44.1, 48, 96 and 192 kHz. The rotated block pattern includes sizes from 17 to 1,024 frames and a mid-program parameter change. Compare two resulting files with `python3 parity.py compare first.f32 second.f32 report.json`.

These checks exercise the signal-processing stage. An operating-system audio driver, desktop window, and external VST3 host are outside this executable. [PFFFT 1.3.0 source](https://github.com/marton78/pffft/tree/179a48d486cbee8ec5416e5c163ad575c2efe1f1)
