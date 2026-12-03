# Elastic audio qualification

Create a fresh *Porcelain Room - Elastic edit* with `python3 Scripts/render_example.py "<Undercut executable>" "<new directory>" --elastic`. Its recorded mallets and brushes were synthesized locally at 92 BPM. The editable project contains their full source recordings, original MIDI, the shifted performance MIDI, a captured brush groove, and three editable alternative mixes.

Run `python3 verify_edit.py "<Undercut executable>" "<project>" "<new evidence directory>"` to print the original performance, unshifted tempo-follow version, transposed version and free-running recording. The verifier integrates the known conductor ramps independently from Undercut, maps the written accent locations, and measures all 36 mallet note frequencies and attack centroids. The output records each measurement window alongside aggregate results. It compares an unsplit parent with the split performance, checks the public loop export against the same part of the full render, recreates the audio from a source-only project, and exercises editable marker exchange.

`python3 verify_quantize.py "<Undercut executable>" "<new evidence directory>"` builds an original swung pulse recording and tests zero, partial and full timing strength, a custom groove, and rejecting a stale edit. The JSON records measured output audio timing and the source hash.

`apple_reference.md` describes the installed Apple Audio Unit comparison. `portable/README.md` contains the reproducible Mac and Windows x64 transformation tests.
