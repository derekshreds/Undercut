# Standard MIDI File conductor exchange

Run the audit with Python 3.9 or newer, an actual Undercut executable, and a new directory for evidence.

```sh
python3 exchange_audit.py "/path/to/Undercut.app/Contents/MacOS/Undercut" ./exchange-results
```

The script calls the public conductor export and MIDI project import commands. It generates the source manifests and reads the resulting SMF header, tracks, variable-length delta times, running status, tempo and signature bytes with the Python standard library. The output directory contains the original MIDI, its imported project, and three variants per case. One variant removes Undercut's exact-map text. Two retain it while changing the standard tempo or time signature. The audit checks which source each import follows. Independently encoded type-1 and SMPTE fixtures also check note and meter placement.

The timing oracle integrates a linear BPM-per-quarter ramp with 52-digit decimal logarithms. For each standard FF 51 span it checks endpoints, source discontinuities and interior stationary points. **portable_tick_max_us** measures error on the MIDI grid. **portable_continuous_max_us** includes positions between ticks. The suite applies a 200 µs budget to both maxima for its specified fixtures. This is a regression target. Actual SMF resolution and tempo range constrain other material.

Cropping uses the origin and end representable at the file's declared PPQN. The CSV reports the rounding of both requested locators separately. **native_max_us** measures the restored native clock against this window. Native slope and partial-bar checks also verify that small ramps and nonstandard bar boundaries survive. Use `--case grid-aligned-steep` to isolate a case.

The tool exits nonzero on an exchange or timing failure. A failed threshold still leaves the measured row in **timing.csv**, alongside the exact executable hash and test artifacts.
