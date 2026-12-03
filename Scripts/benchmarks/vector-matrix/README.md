# Vector Poly matrix checks

Use the archived 0.7 Vector Poly VST3 and the new VST3. Each invocation loads one bundle in a separate process so class identifiers shared across releases resolve independently.

```sh
cmake -S Scripts/benchmarks/vector-matrix -B build/vector-host -DJUCE_SOURCE_DIR=/absolute/path/to/JUCE -DCMAKE_BUILD_TYPE=Release
cmake --build build/vector-host --config Release --target VectorHost
VectorHost "/path/to/0.7/Vector Poly.vst3" build/vector-reference capture
VectorHost "/path/to/new/Vector Poly.vst3" build/vector-reference compare
VectorHost "/path/to/new/Vector Poly.vst3" build/vector-reference expression
VectorHost "/path/to/0.7/Vector Poly.vst3" build/vector-reference plain
VectorHost "/path/to/new/Vector Poly.vst3" build/vector-reference plain
VectorHost "/path/to/new/Vector Poly.vst3" build/vector-reference routed
```

Capture stores the VST3's opaque state and 65,536 stereo samples for each original factory program. Compare restores those states and checks the audio with a 0.000001 FS peak tolerance. Expression exercises channel pressure, key pressure and CC74 from two different MIDI channels. The performance runs measure sixteen held notes, four oscillators and eight unison lanes per oscillator with MIDI expression changing every callback. The routed case activates all eight modulation rows. CSV fields include callback wall time, callback-thread CPU time, requested deadline and observed overruns. Each condition records two seconds following warmup at 48 or 96 kHz. OS scheduling and CPU frequency affect timings.
