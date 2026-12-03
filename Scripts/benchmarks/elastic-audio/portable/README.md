# Windows x64 elastic kernel qualification

The console probe includes the workstation’s production `Source/Engine/ElasticStretch.h` and compiles its `ResamplingKernel.cpp`. The PE32+ x86-64 build uses the vendored Signalsmith Stretch 1.4.0, Signalsmith Linear 0.6.4 and PFFFT 1.3.0. The macOS arm64 build uses the same adapter and Accelerate. The target excludes the JUCE application, device driver, plug-in host and editor.

## Reproduce

Run from the source workspace on a Mac with the existing LLVM-MinGW cross toolchain and a local x86-64 Wine image. Choose a new output directory. The fixture generator writes four fixed little-endian stereo input files. Both binaries consume those exact bytes.

```sh
qa="$PWD/build/quality-qa/0120-windows-elastic"
probe="Scripts/benchmarks/elastic-audio/portable"
python3 "$probe/qualify.py" prepare "$PWD" "$qa" build/quality-qa/windows-070/toolchain

wine_image=sha256:52e8dcd648e44148b8cc8f23fe8411bc3254b5afec7af7e8290ab921ff5d9317
docker run --rm --pull=never --platform linux/amd64 --network none --read-only \
  --cap-drop ALL --security-opt no-new-privileges --pids-limit 128 --cpus 2 --memory 1200m \
  --user "$(id -u):$(id -g)" \
  --tmpfs "/tmp:rw,nosuid,nodev,size=768m,uid=$(id -u),gid=$(id -g),mode=0700" \
  --env HOME=/tmp --env WINEPREFIX=/tmp/undercut-elastic-wine --env WINEDEBUG=-all \
  --mount "type=bind,source=$qa/inputs,target=/inputs,readonly" \
  --mount "type=bind,source=$qa/windows-output,target=/out" \
  "$wine_image" Z:/inputs/elastic_probe.exe Z:/inputs Z:/out
python3 "$probe/qualify.py" compare "$qa"
```

The image’s entry point is `/usr/lib/wine/wine64`. The container has a private, size-limited temporary Wine prefix and one writable host directory for results. Initialization messages from optional GUI or 32-bit helpers can appear on stderr. The process exit code, complete output set and numerical checks determine the result.

## Signals and measurements

Every source is two seconds long. A left-only opening note tests isolation. The middle passage contains independent sustained notes and a 220 Hz component shared at a known stereo level ratio. Three short two-partial mallet strikes coincide with map boundaries. The source positions are 0, 0.39073, 0.95519, 1.45283 and 2 seconds. Destination positions are 0, 0.54731, 1.07543, 1.63617 and 2.28473 seconds. Each coordinate is rounded explicitly to its sample rate. The source lookup interpolates between successive marker pairs, with exact output frame boundaries passed to the adapter.

For each of 44.1, 48, 96 and 192 kHz, the probe renders 0, +7 and −5 semitones. A Hann-windowed spectral search around each expected pitch measures the audible tones. A 5 ms high-frequency matched window locates each mallet-envelope peak on a grid no coarser than 0.125 ms. The single-channel opening is scored in RMS dBFS and the interchannel level of the common component is compared with its original −4.437 dB balance.

The tool checks finite samples, exact output length, valid source reads, pitch within 5 cents, stereo balance within 0.5 dB, inactive-channel leakage below −100 dBFS and attack peaks within 20 ms. The comparison preserves each backend’s aligned raw PCM, waveform correlation, normalized residual, peak sample difference and measured musical features. The raw PCM comparison captures phase differences between the two FFT implementations.
