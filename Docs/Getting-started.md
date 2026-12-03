# Getting started

[Undercut documentation](README.md) › Getting started

Set up your audio interface, make a first track, and learn the main shortcuts.

## Making a track

1. Use **Project → New project** and choose a new folder name. The project starts with an audio track and an Ember Synth track.
2. Open the sliders button in the top bar and choose **Audio and MIDI settings**. Select your interface, buffer size, recording channels and any MIDI inputs. The transport shows the current sample rate and buffer size.
3. Drag a single audio file onto a gap in an audio track to place it at the cursor. Drop on the time ruler or below the last track to create a track there. Drop several audio files together to put them on separate tracks with the same start and their native durations. Hold **Alt/Option** to bypass snap. **Project → Import audio** places files at the playhead. Drag a MIDI file onto an editable instrument track to place it at the cursor with that track’s patch and effects. Choose a part when the file contains multiple MIDI tracks. Drop MIDI on the time ruler or below the tracks to create aligned instrument tracks at that position. **Project → Import MIDI performance** places new tracks at the playhead.
4. Use **Add track** to add an audio track, Vector Poly, Ember Synth or Drift Pad. Double-click an empty instrument lane to create a clip and open its piano roll. Click the grid to draw notes, drag to move them, drag their right edges to change duration, and adjust the selected note's velocity. The grid selector runs from quarter notes to thirty-second notes.
5. To record, click the small circle beside a track's M and S buttons, then press **R**. Audio takes use the enabled input channel or stereo pair. An armed instrument plays incoming MIDI and records notes into an editable clip. Press **Space** or **Stop** to finish the take. The metronome button or **C** toggles the click.
6. Click the ruler to seek. Drag a region to move it or drag its right edge to resize it. Right-click a region to rename, duplicate, split or delete it. Open **Automation** to edit the channel volume or a plug-in parameter in its own lane. Click to add a point, drag to adjust it, or select a point and press Delete. Hold Shift for a fine value change or Option/Alt for free timing.

Open **Settings → Audio performance** to capture audio callback timing while playing or recording. The latest row shows the actual callback size and time budget. Mean, P95 and peak load are fractions of each callback's own budget. **Callbacks over budget** counts calls that lasted longer than their audio block. The driver session xrun count and driver-reported input and output latency appear separately. **Pause capture** holds the measured callbacks, **Reset** clears Undercut's capture, and **Save report** writes the device configuration and measurements to JSON.

**Expand** opens the mixing desk. **Dock mixer** puts it back under the timeline, and **Minimize** gives the space to the arrangement. **Show mixer** brings the strips back. The expanded strips expose the instrument and both effect chains for each channel. Click a device to open it, or use the stage menu to reach the rest of a long chain. The miniature song overview in the top bar lets you jump across the whole arrangement while zoomed in. Choose **Project → Change project artwork** to give a song its own cover. Undercut collects the image in the project.

## Keyboard controls

| Action | Shortcut |
| --- | --- |
| Play, pause or finish recording | Space |
| Record the armed track | R |
| Return to Song In | Home |
| Loop selected clip | Cmd/Ctrl + L |
| Quantize in piano roll | Q |
| Zoom horizontally | Cmd/Ctrl + Plus or Minus |
| Toggle loop or metronome | L or C |
| Expand or dock mixer | F3 |
| Dock expanded mixer | Esc |
| Save, open or create a project | Cmd/Ctrl + S, O or N |
| Undo or redo | Cmd/Ctrl + Z or Cmd/Ctrl + Shift + Z |
| Duplicate selected region | Cmd/Ctrl + D |
| Import audio or MIDI | Cmd/Ctrl + I or Cmd/Ctrl + Shift + I |
| Export mixdown or channel stems | Cmd/Ctrl + E or Cmd/Ctrl + Shift + E |
