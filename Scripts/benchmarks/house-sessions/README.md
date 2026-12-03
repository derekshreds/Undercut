# House session qualification

Run the independent music check on the three **already rendered** projects. Supply an Undercut executable, an Example Projects directory containing Long Division, Pocket Dial and Contratempo, and a new evidence directory.

```sh
python3 Scripts/benchmarks/house-sessions/verify.py "$studio" "$projects" "$new_evidence"
```

The script uses Python 3.9+, FFmpeg and FFprobe. It imports the workspace’s independent Standard MIDI reader from `Scripts/benchmarks/conductor/exchange_audit.py`. Each project needs its native session, collected source MIDI, production guide, stereo 48 kHz/24-bit WAV and MP3 master, and the simultaneous 48 kHz/32-bit float stems in `Stems/Master feeds`. Use `--stem-set master-feeds` and `--render-bits 32` when producing those stems.

## What is measured

- **MIDI and source recall.** The tool independently decodes note onset, gate end, channel, touch velocity and key-release velocity for every authored MIDI performance. It checks source expression messages and the separate piano notation against the sampled piano part. A fresh type-1 MIDI export must contain every instrument track through the same final beat.
- **Musical timing.** Both main sections of Long Division must have their full four-note saw voicings precisely stacked on the revised musical grid. The short chord and bass accents in Pocket Dial have separate checks. Contratempo must contain an active filter sweep, amplitude attack/sustain changes, fader curves, glides or pitch articulations, and a quiet breakdown before its return.
- **What was actually mastered.** The complete WAV must have the original length plus the written tail, and real signal at its beginning and ending. Program loudness, true peak and RMS are reported for the full record, breakdown and eight-bar return. Stem energy is measured in that same return window: bars 65–72 of Long Division and bars 57–64 of Pocket Dial and Contratempo. The printed feeds must sum to their simultaneous pre-master reference within 0.000001 full scale. Contratempo's 32-beat return is folded into 16 equal phase bins to locate the average bass swell relative to the kick. The ending and breakdown figures exclude the export tail.
- **Production notes and portability.** Chapter ranges, track IDs and instance IDs must resolve to the loaded session. Named parameters are checked against the instrument/effect’s stored XML control state, and the report distinguishes an authored automation lane from a manual knob. Custom Meridian sample-state parts are individually hashed and independently reassembled. The working inputs are physically copied to a new folder without stems or old mixes; Undercut renders a fresh master whose decoded PCM SHA-256 must equal the delivered original.

The checker writes a readable `Qualification.md`, a per-song JSON report, combined `Results.json` and three complete SMFs. Existing projects and listening files are read only. Meter readings and numerical checks complement listening to the delivered masters and excerpts.

## Original Back Pressure mixes and Counterweight

```sh
python3 Scripts/benchmarks/house-sessions/originals.py "$studio" "$projects" "$new_evidence"
```

This entry point checks the delivered **Counterweight**, **Back Pressure** and **Back Pressure - Baixo Dub** sessions. The three prior house arrangements can still be checked with `verify.py`.

Alongside the full MIDI, guide, master-feed and moved-project checks, the originals audit runs each native factory project generator in an empty temporary location. Every source WAV is compared by decoded PCM SHA-256 to the delivered version. Counterweight’s 48 kHz stereo reverse sweep is independently reconstructed using four staggered reversed taps of its collected eight-beat Vector recording, two filter stages and the printed fade. The Back Pressure mixes regenerate the same three original bass and percussion banks. Their distinct MIDI performances and physical fader curves are preserved. A dry or resampled file existing by itself is insufficient to satisfy the regeneration checks.

The two Back Pressure bass voices are printed individually from a moved session using the live rack and the same eight-bar return as the master feeds. Their level measurements determine which voice is in front in each mix. Sixteen equal time bins per quarter measure the phase of the bass swell and kick transient. The originals qualification also verifies that the Baixo Dub guide targets a real volume lane and an editable MIDI phrase.

## Heat Mirage and Night Transfer

```sh
python3 Scripts/benchmarks/house-sessions/showcase.py "$studio" "$projects" "$new_evidence" --auditions
```

This check expects both projects with their delivered masters, stems and MIDI. It verifies the full PCM, stem sum, MIDI, production chapters, original audio regeneration and relocation. The return is measured over eight bars. The low-band mono check measures the master below 120 Hz during that return. The report also points to passages where you can judge groove, synth motion and changes between sections. Omit `--auditions` to record the same listening positions and measurements without rendering excerpt MP3s.
