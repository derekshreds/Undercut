# Program meter verification

This optional harness reads a separately supplied **EBU Loudness Test Set v05** (30 March 2016). It compares the original stereo WAVs with the Table 1 numerical targets in EBU Tech 3341 and Tech 3342 (November 2023). The EBU audio is for technical testing only and is not included here. [EBU loudness resources](https://tech.ebu.ch/loudness) [Tech 3341](https://tech.ebu.ch/docs/tech/tech3341.pdf) and [Tech 3342](https://tech.ebu.ch/docs/tech/tech3342.pdf).

```sh
cmake -S Scripts/benchmarks/ebu -B build/ebu-bench -DCMAKE_BUILD_TYPE=Release
cmake --build build/ebu-bench --target undercut_ebu_meter --config Release
python3 Scripts/benchmarks/ebu/run_ebu.py /path/to/ebu-v5 build/ebu-bench/undercut_ebu_meter_artefacts/Release/undercut_ebu_meter build/quality-qa/ebu-official
```

Use the executable's `.exe` suffix on Windows. An existing JUCE checkout can be supplied with `-DJUCE_SOURCE_DIR=/path/to/JUCE`.

The runner uses the production loudness meter and Beacon's post-output meter. The 3341 checks cover the 60 stereo files and two surround inputs, including the twenty offsets in each of cases 10 and 13, and each of the twenty successive levels in cases 11 and 14. The true-peak tests use a latency-aligned bypass and flush the delay and interpolation filter. Each file starts with a fresh measurement. For case 6, the unmasked five-channel PCM file uses the external L/R/C/Ls/Rs assignment explicitly specified in EBU's v05 readme. The six-channel WAVEEX file uses its encoded speaker mask. Both layouts exclude LFE from program loudness; the two inputs are never downmixed to stereo. The six Tech 3342 LRA checks use four dedicated tone files and the two program recordings shared with 3341. They apply 1.5 seconds of trailing silence for file-based LRA only. The published M/S/I values and duration are measured on the original audio. Listening-calibration-only files are outside these tables. The JSON report contains every target, measured result and tolerance. Passing these tests does not establish product certification.
