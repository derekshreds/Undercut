# Projects and exports

[Undercut documentation](README.md) › Projects and exports

Save, version, move and export projects.

**On this page:** [Working with projects](#working-with-projects) · [Saving, versions and exports](#saving-versions-and-exports) · [Project transfer and rack presets](#project-transfer-and-rack-presets)

## Working with projects

**Rename or branch a project.** Choose **Project → Rename project** to change the displayed title, then **Save project** to keep it. **Project → Save project as** (⌘⇧S on macOS or Ctrl+Shift+S on Windows) opens a new editable project with the current arrangement, collected media, notes and previous saves. Choose a name and a destination folder for the copy.

**Recover unsaved edits.** Undercut keeps one automatic arrangement snapshot beside the project while you edit. Reopen the project after an interruption and choose **Recover edits**, then **Save** to keep the edits. **Later** leaves the snapshot available in **Project → Recover unsaved edits** until your next named Save. The snapshot shares the project’s media and records the saved revision it belongs to. During playback Undercut uses the last captured device settings. It refreshes live device settings while transport is stopped and defers snapshot writes during recording and export.

**Write production notes.** Open **Project → Production notes** in any project. **Edit notes** changes the guide title, summary and selected chapter text. **Add chapter** uses selected clips, the active loop or the current bar for its listening range. **Save notes** writes the guide to the current project. If you close the editor, switch projects, or use **Save project as** with an open draft, you can save it, discard it, or keep editing. Pause in the main transport ends the chapter audition. Seeking in the main arrangement exits the guide’s temporary loop and monitoring and continues the mix from the requested position.

## Saving, versions and exports

When a changed session is saved, Undercut preserves the previous manifest byte-for-byte under **Versions**. **Project → Previous saves** opens an older state as a separate mix pointing to the same collected media. Unchanged saves create no duplicate revision.

In **Previous saves → Compare current loop**, select an earlier version to render those beats from both arrangements. Undercut matches the playback loudness and plays the longer version in full when the two tempos give different durations. In named view, choose **Open B as a new mix** to open a separate editable copy of the state you heard.

The default location is **Music/Undercut/Projects**. Undercut stores its preferences in **Library/Application Support/Undercut** on macOS, **%APPDATA%\Undercut** on Windows and **~/.config/Undercut** on Linux. New projects can be created elsewhere. Each session keeps its media paths relative to its own folder. Copy the whole project folder to move it between computers.

**Folder paths on Windows.** Windows limits a file path to 259 characters unless long paths are turned on. Undercut writes files up to 154 characters deep inside a project folder, so keep the folder's own path to 104 characters or fewer; the default location is well within that. Unpacking, copying or transferring a project first builds it in a hidden folder beside the destination, which needs a little more room. Undercut warns when you open a project whose folder is too deep, and stops a copy or unpack that would not fit before it starts. On a PC with long paths turned on, the limit doesn't apply. [Maximum path length limitation](https://learn.microsoft.com/en-us/windows/win32/fileio/maximum-file-path-limitation)

On Windows, run **Tools → Undercut Project Files.exe** from the extracted package to add Undercut to File Explorer’s **Open with** menu for project files and `.undercutpack` archives. Explorer handles your choice of default app. Run the tool again to remove the entry, or run it from a new location after moving the package.

```text
My Song/
  Session.undercut          Project, note events, automation, mixer and plug-in state
  Grooves/                     Exported timing and accent templates
  Sources/
    Audio/                     Copies of imported audio
    MIDI/                      Original imported Standard MIDI Files
    Recordings/                Recorded WAV takes
    Freezes/<print ID>/        Stereo float print, sidechain, source session and receipt
    Generations/
      Requests/                One JSON receipt per submitted generation
      <take ID>/               Original source.wav or source.mp3 plus take.json
  Versions/                    Previous saved manifests, organized by session filename
  Comparisons/                 Explicitly saved blind listening receipts
  Mixdowns/                    Stereo master renders
  Stems/                       Batches of aligned channel WAVs and selected MIDI exports
```

**Export** offers separate Song and Loop mixdowns, stem batches and selected-track MIDI files. Song exports run from Song In to Song Out. Loop exports run from Loop In to Loop Out. Files start at zero relative to their chosen range. Audio processing runs through the preceding material so sustained notes, automation and effect tails are present at the cut.

**WAV format** offers 44.1, 48, 88.2 and 96 kHz at 16-bit PCM, 24-bit PCM or 32-bit float. The default is 48 kHz / 24-bit. **Effect tail** adds time after the range. MIDI notes release at the marker, audio clips stop feeding the effects and automation holds its boundary value. New events beyond the marker stay outside the export. The default ends precisely at the range marker.

**Stereo mixdown** includes the master processing and master gain. **Pre-master mix** prints the actual inputs to the master at unity. Under **Stems**, choose **Master input stems** to deliver files that sum to the pre-master. A compressed drum group, for example, appears as one printed stereo file. Undercut prints all master inputs in a single pass, so modulation, random instrument voices and sidechain detection come from the same performance. The set includes a simultaneous stereo print in `Reference/Pre-master.wav` and peak levels in its track map. Use 32-bit float to retain a bus signal above 0 dBFS. **All channel prints** delivers the individual instrument, audio, return and group prints. A group print includes its members and therefore overlaps its members' own prints. Each completed stem set includes a track map in `Stems.json`. A repeated export gets a fresh destination.

**Import a stem set.** Choose **Project → Import stem set** or drop the delivery’s `Stems.json` onto Undercut. New manifests verify the original WAV bytes, including the pre-master reference. Earlier manifests still support time and format checks. Every print starts at the playhead and keeps its original audio length. Master-input stems have a unity group with a separate muted pre-master reference. Channel prints start muted so you can choose which overlapping prints to hear. The whole import takes one Undo.

**Import aligned WAV stems from another tool.** Choose **Project → Import aligned WAV stems** and select mono or stereo WAVs exported from the same start. Undercut checks that their sample rate and frame count match. Choose the playhead, Loop In, or Song In. The tracks go into an editable group at unity and keep their source duration through tempo changes. Mark a supplied full mix as the reference to keep it on a separate muted track. **Import and compare** opens the supplied mix and the stem sum at their relative levels, before the receiving project’s master chain. One Undo removes the imported tracks.

**Selected MIDI track** writes a type-0 Standard MIDI File with its expressive events. It keeps the timing divisions of the audible comp takes in the exported range. The file carries the section’s tempo and meter map. Automation edits channel gain, send levels and plug-in parameters on tracks and the master bus. Audio clips play at their recorded speed, and changing the tempo changes the beat grid.

## Project transfer and rack presets

Use **Project → Project media and devices** to review source files, retained takes, previous saves and plug-in availability. An explicit media checkpoint records the SHA-256 identity of the original files. Exact recovery can recognize a renamed source in another folder.

**Save portable project** writes a verified `.undercutpack` beside the project. Full packages include mixdowns and stems. Working packages keep all source takes and omit unreferenced exports. The recovery option includes available files and records missing or changed originals in the transfer manifest. Open a `.undercutpack` from **Project → Open project**, drop it onto the Undercut window, or open it in Finder on macOS. Undercut creates a fresh editable copy in the project library each time. Choose **Restore portable project** to pick a different destination. The standalone **Undercut Unpack** tool supports `info`, `verify`, `requirements`, `extract` and `get`.

When a portable project needs a plug-in that’s unavailable on this computer, or its recovery archive lists missing or changed media, Undercut shows the affected devices and files before extracting the project. Choose **Open editable copy** to inspect and repair the session.

Use **Project → Channel rack presets** or **Cmd/Ctrl+Shift+K** to save or recall the selected strip. The project stores presets in **Presets/Channel racks**. Rack files carry device settings, ordered pre- and post-fader effects, and plug-in automation.
