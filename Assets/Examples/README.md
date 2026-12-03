# Example projects

Undercut's example sessions come from two places.

**Generated from source.** Most sessions under **Project → Example projects**, including Counterweight, Back Pressure and Baixo Dub, are built from C++ in [Source/Model](../../Source/Model) when you create the project. Counterweight uses a locally modeled drum kit, original MIDI performances and the Vector Stack instrument. Its reverse transition is resampled from a chord played on the same synthesizer. Back Pressure and Baixo Dub are two full arrangements of one composition. They share locally synthesized source banks and differ in bass articulation, spacing and returns. Their sources are `Counterweight.cpp`, `CounterweightKit.cpp`, `AftertouchClub.cpp` and `BackPressureVoices.cpp`.

**Packaged files in this folder.** These are either compiled into the app or installed beside it.

| Folder | Contents | How the build uses it |
| --- | --- | --- |
| `Packaged` | 14 portable projects (`.undercutpack`) and three listening previews | Installed to **Example Projects**. CMake checks every `.undercutpack` against `SHA256SUMS` and every preview against its digest in [CMakeLists.txt](../../CMakeLists.txt), and configuration stops on a mismatch. |
| `LongDivision` | Percussion and piano recordings used by the Long Division, Pocket Dial and Contratempo studies | Compiled into the app. The archive includes `Credits.txt`, with the upstream link and SHA-256 of each recording, and the CC0 1.0 dedication. |
| `NightRelay` | A saved session, recording clock, event journal and MIDI file | Compiled into the app for **Night Relay - Recorded MIDI passes**. |

The recordings in `LongDivision` come from the [Versilian Community Sample Library](https://github.com/sgossner/VCSL) and are dedicated to the public domain under CC0 1.0. The Scatterglass lead is a print of the third-party Surge XT synthesizer playing the project's own MIDI.

## Updating a packaged example

After replacing a `.undercutpack`, update its line in `Packaged/SHA256SUMS`. Use two spaces between the digest and the file name.

```sh
cd Assets/Examples/Packaged
shasum -a 256 "Carbon Pocket.undercutpack"
```

For a listening preview, update the digest in its `install_example_preview` call in `CMakeLists.txt`. [verify_packaged_examples.py](../../Scripts/verify_packaged_examples.py) checks an installed build against the same `SHA256SUMS` file.
