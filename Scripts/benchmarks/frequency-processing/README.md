# Porcelain Room repair comparison

`verify_porcelain.py` takes five positional arguments: the Undercut executable, the independent SpectralWorkbenchAudit executable, the candidate Spectral EQ VST3, a rendered Porcelain Room project, and a new output directory. Build the audit using the neighboring `spectral-workbench` CMake project. Create the source session and normal song mix with `Scripts/render_example.py <app> <new-project> --porcelain`.

The script uses Undercut’s project renderer to print matched selective, broadband, untreated, clean and externally keyed mallet performances. It measures the originally programmed enclosure and rim frequencies in Hann-windowed stereo segments after each strike. Windows too short for a reliable projection, components below −65 dBFS or contaminated references are excluded using the original separated files. All qualifying windows, per-component gains and the selection criteria are kept. The clean and enclosure reference samples are independently summed and checked against the room take.

A fresh external VST3 instance receives the native patch through standard VST preset interchange. Its actual hosted parameter IDs are mapped to both written automation lanes before Undercut renders the entire mix. The verification compares 24-bit PCM and the installed host’s reported signal-path delay, including master inserts. All temporary versions live in a separate project copy. The integration preserves the original source and saved manifests.

See `adrc_reference.md` for the independently calibrated FFmpeg spectral comparison, and `portable/README.md` for the cross-platform arithmetic test.
