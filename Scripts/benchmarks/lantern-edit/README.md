# Lantern clip-level calibration

Build Undercut and Tide Render. Create a new factory project before running the verifier; it publishes new example mix versions, source prints and comparison receipts in that folder.

```sh
python3 Scripts/render_example.py "$UNDERCUT_APP" "/tmp/Lantern edit" --lantern
python3 Scripts/benchmarks/lantern-edit/verify.py "$UNDERCUT_APP" "$TIDE_RENDER" "/tmp/Lantern edit" "/tmp/Lantern proof"
```

The tests compare a signed clip-gain ramp with independent frame-domain arithmetic, and the editable ride with the continuously running Tide Rider kernel at unity output trim plus the measured peak correction. They also check matching to a different clip, an unreachable loudness target under a true-peak ceiling, pure peak normalization, source-only project relocation, modified proposal rejection and retention of the original source hashes. The Windows executable accepts the same Tide Render arguments. The separate `tide-rider` host calibrates the actual VST3 against FFmpeg.
