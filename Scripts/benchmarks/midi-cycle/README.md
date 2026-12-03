# Night Relay MIDI cycle capture

Night Relay is an original two-instrument session. The Vector Poly lead records through Undercut’s MIDI input collector and a generated 48 kHz stereo device with 256-frame callbacks. The loop covers quarter notes 4–11, crosses from 4/4 to 3/4, and accelerates from 110 to 126 BPM. Capture starts inside the loop. The player performs two full variations between an opening and closing partial pass, with channel-specific notes, release velocity, sustain, CC1, CC74, pitch bend, channel pressure and polyphonic pressure. The fixture also sends pitch-sensitivity RPN messages. The generated callback driver advances without wall-clock pacing. Each run preserves its own actual input timestamps.

Build the console generator using the workspace's existing JUCE checkout and select a new output folder.

```sh
cmake -S Scripts/benchmarks/midi-cycle -B build/night-relay-tool \
  -DCMAKE_BUILD_TYPE=Release -DJUCE_SOURCE_DIR="$PWD/build/deps/JUCE"
cmake --build build/night-relay-tool --config Release --target NightRelay
build/night-relay-tool/NightRelay_artefacts/Release/NightRelay "/new/path/Night Relay"
python3 Scripts/benchmarks/midi-cycle/verify_relay.py \
  "/path/to/Undercut.app/Contents/MacOS/Undercut" "/new/path/Night Relay" /new/verification/folder
```

Open Session.undercut to audition the selected performance. Before recording.undercut contains the earlier lead phrase. Recovered passes.undercut was made by reading the saved receipt and placing its passes onto that previous session. The complete recording, sample-stamped journal and clock receipt are under Sources/Recordings. The edited MIDI performance is under Sources/MIDI, and Mixdowns contains the stereo song.

The verification script independently decodes the journal packet checksums, SMF running status, variable-length tick deltas, tempo and meter events. It compares every original channel message and its elapsed time. In a separate relocated project copy it exercises the app’s full, selected-pass and repeated recovery commands, checks the preserved pass identities, renders the recovered song and compares decoded PCM24 against the original reference. The script uses Python’s standard library and local FFmpeg for RIFF/PCM decoding.
