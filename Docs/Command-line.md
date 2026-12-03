# Command-line tools

[Undercut documentation](README.md) › Command-line tools

Undercut's executable can create, render, analyze and edit projects without opening a window.

These examples use the local macOS build from the source root. On Windows, use `Undercut.exe` from the extracted package. On Linux, use `./Undercut`. Supply a new output filename or directory for each operation.

```sh
app="out/macOS/Undercut.app/Contents/MacOS/Undercut"
"$app" --create-demo "/path/to/new/After Hours"
"$app" --create-demo "/path/to/new/Glass Current" --performance
"$app" --create-demo "/path/to/new/Tidal edit" --conductor
"$app" --export-conductor "/path/to/Session.undercut" --output "/path/to/Score clock.mid"
"$app" --import-midi "/path/to/Score.mid" --output "/path/to/new/Imported score"
"$app" --analyze-beats "/path/to/Session.undercut" --track 1 --clip 1 --step 1 --output "/path/to/Beat review.json"
"$app" --apply-beat-map "/path/to/Session.undercut" --review "/path/to/Beat review.json" --output "/path/to/Reviewed mix.undercut"
"$app" --score-guide "/path/to/Session.undercut" --track 1 --clip 1 --output "/path/to/Clip guide.txt"
"$app" --render-project "/path/to/Session.undercut" --output "/path/to/Mix.wav" --report "/path/to/Mix measurement.txt"
"$app" --render-project "/path/to/Session.undercut" --target-lufs -14 --ceiling-dbtp -1 --render-bits 24 --output "/path/to/Delivery.wav"
"$app" --render-project "/path/to/Session.undercut" --master-variants "/path/to/Targets.json" --output "/path/to/new/Delivery masters"
"$app" --render-project "/path/to/Session.undercut" --stem 2 --loop-range --output "/path/to/Loop stem.wav"
"$app" --render-project "/path/to/Session.undercut" --premaster --output "/path/to/Pre-master.wav"
"$app" --render-project "/path/to/Session.undercut" --loop-range --tail-seconds 2.5 --stem-set master-feeds --output "/path/to/new/Delivery stems"
"$app" --render-project "/path/to/Session.undercut" --midi-track 4 --output "/path/to/Keys.mid"
"$app" --analyze-audio "/path/to/Master.wav" --report "/path/to/Measurement.txt"
"$app" --export-factory-presets "/path/to/new/Factory presets"
```

Use `--score-guide` with `--loop-range` for the unmuted MIDI parts in the loop. Add `--grouped` to `--create-demo` for the drum and keyboard group mix, or `--takes` for the three-performance keys comp. `--conductor` creates the Tidal edit. `--lead-pocket` creates its keyed EQ mix. `--porcelain` creates the spectral repair project. `--elastic` creates its performance-timing edit. `--stem-set channels` prints every channel. CLI WAV exports accept a tail from 0 to 120 seconds. For counted-span analysis add `--count 16` or `--count estimate`. The review records source-relative seconds and musical beats. Applying an edited review creates a new sibling mix in the same project. Track and clip numbers start at 1. A render can include `--vst-folder` to scan a particular external plug-in directory. For PCM with a known, unlabeled speaker order, `--layout 5.0` means L/R/C/Ls/Rs, `5.1` means L/R/C/LFE/Ls/Rs, and `7.1` means L/R/C/LFE/back L/back R/side L/side R.

`--target-lufs` applies to a final stereo master. The default ceiling is −1 dBTP. Use `--ceiling-dbtp` to set another ceiling, `--max-peak-reduction` to allow up to 6 dB of Beacon reduction, and `--no-dither` to turn off TPDF when writing PCM. Add `--report` to save the delivery result and decoded-file measurements.

`--master-variants` reads a JSON array with a separate format and target for each WAV. The output path is a new folder. Add `--loop-range` for the current loop.

Use `--render-project <session> --master-comparison --loop-range --output <new-folder>` to keep the aligned pair as 32-bit float **Pre-master.wav** and **Master.wav** files. The command uses the project export rate and tail unless overridden.

```json
[
  {"name":"Listening","targetLufs":-14,"ceilingDbtp":-1,"bits":24,"dither":true,"maxPeakReductionDb":2},
  {"name":"Full dynamics","targetLufs":-18,"ceilingDbtp":-1,"bits":32,"dither":false}
]
```

For a machine-readable stereo compatibility report, run `--analyze-audio "Mix.wav" --stereo-report "Stereo image.json"`. The report contains sample-frame ranges, correlation, mono loss, and the measured bass range. A complete null in mono is represented by `completeCancellation: true`; silence and undefined correlations have null values. The same report can accompany an individual stereo bounce using `--render-project`.

For MIDI take folders, `--describe-midi-takes <session> --track 1 --clip 2 --output <new.json>` reports source IDs, coverage and selected ranges. `--swipe-midi-take` accepts `--take` and clip-local `--from` / `--to` quarter beats. `--add-midi-take` accepts a source SMF and an optional one-based `--source-track` or `all`. Both write a new sibling manifest. Use `--export-midi-take` for a complete selected SMF or `--midi-take-guide` for its visible score. `--compare-midi-takes` accepts `--take-a`, `--take-b` and a new output directory. `--recover-midi-cycle` accepts a stored recording, destination track, optional `--first-pass` and `--last-pass`, and a new sibling manifest.

Use `--print-clip <session> --track N --clip N --output <new.wav>` for an isolated float print; `--dry` omits the clip gain stage. `--describe-clip-gain` writes a JSON curve report. `--edit-clip-gain` accepts trim, switches, a clip-local node, or edge fades and writes a new sibling manifest. `--crossfade-clips` accepts `--incoming`, `--beats`, `--law linear|power|smooth` and optional `--move-incoming`.

Use `--slip-audio <session> --track N --clip N --ms 14 --output <new-sibling.undercut>` to move the source window by signed milliseconds.

`--match-clip-levels` accepts `--method loudness|peak|ride`, `--target-lufs`, `--ceiling`, and optional `--reference-track` and `--reference-clip`. `--restore-clip-levels` reopens a retained `--receipt` into a new sibling project version. Both take one-based `--track` and `--clip`.

**Tide Render** processes WAV files offline with the same level-rider DSP. The install places it, along with Undercut Unpack, in the **Tools** folder. Run `Tide Render --help` for its controls, including an optional aligned music bed.

Create and deliver an alternate running order from a terminal:

```sh
"$app" --list-sections "/path/to/Session.undercut"
"$app" --arrange-project "/path/to/Session.undercut" --plan "Radio edit" --output "/path/to/Single edit.undercut"
"$app" --arrange-loop-time "/path/to/Session.undercut" --edit repeat --output "/path/to/Loop repeated.undercut"
"$app" --render-sections "/path/to/Single edit.undercut" --output "/path/to/Mixdowns/Single sections"
"$app" --export-midi-arrangement "/path/to/Single edit.undercut" --output "/path/to/Stems/Single score.mid"
```

Use **--order 1,3,3,7** for an explicit list of section numbers. **--thaw-in-copy** enables frozen source tracks in the new version. **--sections-from-track** and **--track** create a marked sibling manifest from the named clips on a track. New versions live beside their source manifest so recordings, alternate takes and plug-in settings stay available.

To review a sample map from a terminal, use `--analyze-slices Session.undercut --track 2 --clip 1 --mode transients --output Slice-map.json`. To publish an editable sampler arrangement, use `--slice-clip Session.undercut --track 2 --clip 1 --mode grid --grid-beats 0.5 --output Sliced.undercut` with a new sibling filename. Explicit sample-frame boundaries can be supplied using **--frames**. `--render-bits 32` writes floating-point audio and `--render-rate` selects a supported sample rate for a single offline render.
