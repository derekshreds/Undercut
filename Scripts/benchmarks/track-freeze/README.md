# Surge XT track freeze qualification

This console host exercises the normal Undercut freeze, live installation, save, reopen, mixdown and thaw APIs with the installed Surge XT VST3. It scans only the folder containing the supplied bundle. No plug-in catalog changes or live audio interface are required. The original Scatterglass phrase contains nine notes, pitch bend, channel pressure and CC1. A second track carries an original synthesized pulse. Its live compressor listens to the Surge source.

Build with CMake and an existing JUCE checkout, then pass the Surge XT VST3 bundle and a new project directory.

```sh
cmake -S Scripts/benchmarks/track-freeze -B build/surge-freeze-tool \
  -DCMAKE_BUILD_TYPE=Release -DJUCE_SOURCE_DIR="$PWD/build/deps/JUCE"
cmake --build build/surge-freeze-tool --config Release --target SurgeFreezePass
build/surge-freeze-tool/SurgeFreezePass_artefacts/Release/SurgeFreezePass \
  "/path/to/Surge XT.vst3" "/new/path/Scatterglass"
python3 Scripts/benchmarks/track-freeze/listening_pair.py \
  "/new/path/Scatterglass" "/new/path/Scatterglass listening"
```

Surge’s pitched oscillator and noise generator are both enabled. The freeze captures its dry stereo source and the output of an 8192-frame linear-phase EQ in one processing pass. The EQ lifts a band around 1550 Hz and attenuates the high shelf. A fresh independent Surge render supplies a randomization check. Reapplying the EQ to the captured dry signal checks same-performance alignment. The mixer is independently reconstructed by feeding separate program and key WAVs through the original live controls. Feeding the processed signal to the compressor supplies a routing control.

The unavailable-plug-in test opens the project using a second engine whose catalog does not contain the tested Surge bundle. A successful thaw in the original engine compares every exposed parameter ID, name and normalized value against the original. The generated project retains the MIDI, Surge state, source WAV, freeze receipt, resolved program/key media and diagnostic mixdowns. The standalone pair uses one source performance, equal duration and separate fixed loudness trims. The underlying random performance can vary between benchmark runs. Each run records its own exact hashes.

Use the official Surge XT distribution for this comparison. [Surge XT](https://surge-synthesizer.github.io/)
