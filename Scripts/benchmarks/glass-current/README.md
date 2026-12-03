# Glass Current verification

Build the small analysis helper with the same JUCE checkout as Undercut. The Python runner uses the actual Undercut CLI to generate or open Glass Current, write mixes and channel stems, and load the supplied Vector Poly VST3 through an isolated folder scan. Each comparison uses an additional three seconds of decay. Use an empty destination path that does not exist yet.

```sh
cmake -S Scripts/benchmarks/glass-current -B build/glass-audit -DCMAKE_BUILD_TYPE=Release -DJUCE_SOURCE_DIR=/absolute/path/to/JUCE
cmake --build build/glass-audit --config Release --target GlassAudit
python3 Scripts/benchmarks/glass-current/verify.py "/path/to/Undercut" "/path/to/Vector Poly.vst3" "/path/to/GlassAudit" build/glass-proof
```

On macOS the first argument is the executable inside the application bundle. Use `--project "/path/to/Session.undercut"` to audit an existing copy of the original arrangement. `score.json` compares notes, release velocities and authored expression events against the four collected Type 0 MIDI files. `summary.json` records the integrated loudness, sample peaks, 8× true peaks, tail levels, native/hosted mix differences and listening WAV hashes.

The listening pair holds note timing, channels, note attack/release velocities, instruments, audio automation and mix settings constant. The neutral version clears the written pitch bend, pressure and controller events, including the sustain pedal. Both stereo 24-bit PCM files receive constant gain to match the quieter integrated program. The hosted variants restore each internal synth patch into the external processor using its VST3 preset and session-state interfaces.

To replay the collected MIDI independently, run `replay_smf.py` with the same four positional arguments and the completed proof directory in the fourth position. This second pass decodes the original written SMFs and independently exported neutral SMFs into one clip per track. It checks note pairing, renders both variants with the built-in and external instruments, and measures the difference from the authored mix. 960 PPQ timing can move events by up to half a tick. Use the same `--project` option if the first run used an existing arrangement.
