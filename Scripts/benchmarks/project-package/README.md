# Undercut Unpack

Undercut Unpack verifies and restores a portable Undercut project. It can list every member, show the arrangement’s plug-in requirements or recover one file. Choose a new destination for a restoration.

```powershell
& '.\Undercut Unpack.exe' info '.\Umbra Circuit.undercutpack' --list
& '.\Undercut Unpack.exe' requirements '.\Umbra Circuit.undercutpack'
& '.\Undercut Unpack.exe' verify '.\Umbra Circuit.undercutpack'
& '.\Undercut Unpack.exe' extract '.\Umbra Circuit.undercutpack' '.\Umbra Circuit - restored'
& '.\Undercut Unpack.exe' get '.\Umbra Circuit.undercutpack' 'Sources/Audio/Umbra Circuit Drums/Anchor kick.wav' '.\Anchor kick.wav'
```

On macOS, use `"./Undercut Unpack"` in place of `& '.\Undercut Unpack.exe'`. Open `Session.undercut` in the restored directory with Undercut. A working package carries the arrangement and its project media. A full package also carries the mixdowns and stem exports collected by the project. The requirements command reads the package report. External VST3 installations are managed separately.

The verifier streams and hashes every archived member. Extraction checks the name, length, CRC and SHA-256 of each file. It writes into a private staging directory and publishes the completed file or project at the new destination. Existing destinations are preserved. UTF-16 Windows filenames and Unicode archive paths are supported. Ctrl+C cancels an ongoing transfer; the program returns a nonzero status for cancellation or failure.

## Reproduce a transfer check

Use the normal Undercut command to create the archive. The optional `--working` leaves out previously rendered exports. Run these commands from the workspace on Mac, substituting your executable and project paths.

```sh
"$studio" --pack-project "$project/Session.undercut" --working --output "$qa/Song.undercutpack"
"$unpack" verify "$qa/Song.undercutpack"
"$unpack" extract "$qa/Song.undercutpack" "$qa/Restored session"
python3 Scripts/benchmarks/project-package/verify_restore.py "$qa/Song.undercutpack" "$qa/Restored session" "$qa/Receipt.json" --original "$project"
```

The Python verifier uses the standard ZIP reader and SHA-256 implementation, checks every restored path and byte, and identifies any differences between the original directory and the archive snapshot. A working-profile `ProjectMedia.json` describes the included material only. The active session snapshot reflects in-memory edits when saving from the app.

## Archive name comparison data

`generate_casefold.py` regenerates `Source/Transfer/UnicodeFoldData.h` from Unicode 17.0.0 `CaseFolding.txt`. The archive uses the same full non-Turkic case folding and canonical normalization on all platforms when checking candidate file names. See `Source/Transfer/Unicode-LICENSE.txt`.
