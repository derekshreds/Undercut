# MIDI performance exchange

Use an empty destination with a Release build of Undercut. `verify.py` adds alternate manifests, performance exports and an immutable comparison pair to this example. Each file is published under a new name.

```sh
python3 Scripts/render_example.py "$UNDERCUT_APP" "/tmp/Night takes" --night-takes
python3 Scripts/benchmarks/night-takes/verify.py "$UNDERCUT_APP" "/tmp/Night takes" "/tmp/Night takes verification"
python3 Scripts/benchmarks/night-takes/listening.py "$(command -v ffmpeg)" "/tmp/Night takes" "/tmp/Night takes listening"
```

The verifier reads Standard MIDI events independently, including channel and note-off velocity. Notes completely inside the four selected ranges must match the corresponding collected source. Boundary events can legitimately include an outgoing release or an incoming chased voice. Full individual source exports are checked separately. The host also renders looped lead stems, a fixed-release control, a newly collected alternate and a relocated source-only copy. `Comparison.json` fingerprints the two printed performances and their project snapshots. The blind pair uses a single constant trim per render.

`WinSegmentInspection.cpp` uses the Windows DirectMusic segment loader to read the MIDI files and report duration in 768-tick quarter notes. A Windows x64 build ran under Wine against the final comp, individual sources, the original cycle recording and its edited track. The separate WinMM MCI probe needs a sequencer driver. The shipping report records which API opened the files on the tested system.
