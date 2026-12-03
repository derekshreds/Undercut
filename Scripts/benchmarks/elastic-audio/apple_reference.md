# Elastic audio compared with Apple Time Pitch

This offline comparison drives the macOS Audio Unit `aufc/nutp/appl` and Undercut through identical 48 kHz stereo sources. The playback-rate and pitch controls are independent. The Apple host queries the component version, round-trips parameter values, reads its reported latency and pulls a quarter-second of additional output. The measurements remove the reported latency and use the requested clip duration. Undercut renders its finite clip with internal lookahead compensation.

## Replay

Use macOS with Xcode Command Line Tools, Python 3 and FFmpeg. Run from the root of the Undercut source tree, and choose a fresh destination directory. The example project provides the eight-second listening excerpt. The script reads source frames 144000 through 527999 from the complete original WAV.

```sh
python3 Scripts/benchmarks/elastic-audio/apple_compare.py \
  "/path/to/Porcelain Room/Sources/Recordings/Porcelain mallets - room take.wav" \
  "/tmp/undercut-apple-timepitch" \
  --app "/path/to/Undercut.app/Contents/MacOS/Undercut"
```

The app option runs the installed product’s ordinary `--render-project` command and compares its WAV samples with the production adapter. Omitting the option compares the production adapter directly. A sandbox that prohibits stock Audio Unit discovery must allow local access to installed Audio Units. No audio device, network access or third-party plug-in is required.

## What is measured

- Eight combinations cover unchanged audio, 0.8× and 1.25× playback, +3 and −5 semitones, a +37-cent shift and simultaneous time and pitch edits.
- The analytical tone contains a shared 330 Hz component with a known stereo phase and level difference, followed by 440 Hz on the left and 659.255 Hz on the right. Linear regression on positive-going zero crossings and an independent Hann-windowed spectral peak search measure pitch. A complex projection measures stereo phase, gain and the other channel’s tone.
- Nine original, deterministic, 5 ms tapered noise strikes test timing through both file edges. The report measures short-time energy centroids, 10–90% energy widths and peak levels. Seven interior events also estimate actual playback speed independently of the requested output length. The source strike centers have a small intrinsic centroid offset from the printed labels.
- The musical comparison takes seconds 3–11 of the original Porcelain Room mallets take, slows it to 5/6 rate and raises it three semitones. Outputs run 9.6 seconds. Channel-energy balance, correlation and side-to-mid energy describe the stereo image. For listening, FFmpeg measures integrated loudness and true peak. Each file gets one constant stereo gain and is printed to 24-bit WAV in randomized, reproducible order. The answer key is separate.

The results describe the included sources, processor settings and measured macOS version. The stereo metrics and transient widths do not establish a listener preference. Apple’s pitch, rate and overlap controls are documented in [Apple’s AVAudioUnitTimePitch reference](https://developer.apple.com/documentation/avfaudio/avaudiounittimepitch).
