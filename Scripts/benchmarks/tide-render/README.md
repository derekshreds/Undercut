# Tide Render

Run the Tide Rider leveler directly on an audio file. Use a fixed loudness target or give it an aligned music bed. The bed controls the desired lead level while audible. During quiet bed passages the fixed target takes over. The output contains only the processed lead.

## Render a file

```powershell
& '.\Tide Render.exe' --input 'Lead.wav' --output 'Lead - ridden.wav' --target -21 --boost 5 --cut 8
& '.\Tide Render.exe' --input 'Lead.wav' --bed 'Music.wav' --output 'Lead above bed.wav' --target -22 --offset 5 --response 360
```

```sh
"./Tide Render" --input "Lead.wav" --bed "Music.wav" --output "Lead above bed.wav" --target -22 --offset 5 --response 360
```

The source and bed can each be mono or stereo. Their sample rates must match. Both begin at frame zero. A shorter bed contributes silence after its last frame. A longer bed ends with the lead render. The lead sets the output channel count, frame count and sample rate. The reader accepts 16-, 24- and 32-bit integer PCM or 32-bit IEEE float in little-endian RIFF/RF64 WAV. The result is 32-bit floating point with headroom above 0 dBFS. Files exceeding classic RIFF capacity are written as RF64.

The destination directory must exist. Choose a new output filename. The tool stages the whole render on the destination filesystem and publishes it atomically. Ctrl+C cancels a running render and cleans up its partial output. An active print requires free space for one float output at four bytes per sample per channel.

| Option | Range | Default |
|---|---:|---:|
| `--target` | −48 to −6 LUFS | −20 |
| `--offset` | −18 to +18 LU above bed | +3 |
| `--boost` | 0 to 24 dB | 6 |
| `--cut` | 0 to 30 dB | 9 |
| `--response` | 80 to 5,000 ms | 700 |
| `--gate` | −80 to −24 LUFS | −50 |
| `--hold` | 0 to 4,000 ms | 400 |
| `--amount` | 0 to 100% | 75 |
| `--trim` | −18 to +18 dB | 0 |

## Build independently

```sh
cmake -S Scripts/benchmarks/tide-render -B build/tide-render -DCMAKE_BUILD_TYPE=Release
cmake --build build/tide-render --config Release
```

The C++17 program includes the same `RiderKernel.h` and `KWeighting.h` as the native effect and VST3. The standalone build requires a C++ toolchain and CMake. The Windows entry point accepts UTF-16 filenames. An LLVM-MinGW cross-build uses `x86_64-w64-mingw32-clang++ -std=c++17 -O2 -municode -static Source/Tools/TideRender.cpp -o "Tide Render.exe"`.

## Reproduce the listening and format tests

Run from the workspace with an empty results folder and an exported Lantern project that contains its individual stems. `RiderHost` is the independent, JUCE-based VST3 loader in `Scripts/benchmarks/tide-rider`.

```sh
python3 Scripts/benchmarks/tide-render/check.py prepare "$qa" "$project" "$win_exe"
python3 Scripts/benchmarks/tide-render/check.py mac "$qa" "$mac_exe"
python3 Scripts/benchmarks/tide-render/check.py wine-script "$qa"
"$rider_host" "$vst3" "$qa/host.json" "$qa/host-input.f32" "$qa/hosted.f32"
```

The generated `inputs/check.sh` runs the same Windows cases using Wine's 64-bit loader. For the current offline QA image use a read-only input mount and a bounded result directory.

```sh
docker run --rm --pull=never --platform linux/amd64 --network none --read-only \
  --cap-drop ALL --security-opt no-new-privileges --pids-limit 128 --cpus 2 --memory 1536m \
  --user "$(id -u):$(id -g)" \
  --tmpfs "/tmp:rw,nosuid,nodev,size=1024m,uid=$(id -u),gid=$(id -g),mode=0700" \
  --env HOME=/tmp --env WINEPREFIX=/tmp/tide-wine --env LANG=C.UTF-8 --env WINEDEBUG=-all \
  --mount "type=bind,source=$qa/inputs,target=/inputs,readonly" \
  --mount "type=bind,source=$qa/windows,target=/out" --entrypoint /bin/sh \
  sha256:52e8dcd648e44148b8cc8f23fe8411bc3254b5afec7af7e8290ab921ff5d9317 /inputs/check.sh
python3 Scripts/benchmarks/tide-render/check.py compare "$qa"
```

The comparison covers actual processed samples, the supported encodings, Unicode filenames, malformed files, retention of originals, and refusal to overwrite an existing output. The Mac check also interrupts a long render after audio has been written to its temporary file.
