# Third-party notices

Undercut's own source code is released under the [MIT License](LICENSE). It includes and builds on the third-party components below, each under its own license. An installed build copies these license texts into its `Licenses` folder.

## JUCE and binary distribution

Undercut is built with [JUCE 8.0.12](https://github.com/juce-framework/JUCE/tree/8.0.12), which CMake downloads when you configure. The JUCE framework modules are dual-licensed under the [GNU Affero General Public License v3](https://www.gnu.org/licenses/agpl-3.0.en.html) and the commercial [JUCE 8 license](https://juce.com/legal/juce-8-licence/). See [JUCE's LICENSE.md](https://github.com/juce-framework/JUCE/blob/8.0.12/LICENSE.md).

The MIT License covers Undercut's source code. A compiled Undercut app or plug-in also contains JUCE, so anyone who distributes those binaries must meet JUCE's terms as well: either the AGPLv3, which requires offering the corresponding source code, or a commercial JUCE license.

## Included in this repository

| Component | Location | Used for | License |
| --- | --- | --- | --- |
| [miniz](https://github.com/richgel999/miniz) | `Source/Transfer/miniz` | Reading and writing `.undercutpack` archives | MIT ([LICENSE](Source/Transfer/miniz/LICENSE)) |
| Unicode Character Database | `Source/Transfer/UnicodeFoldData.h` | Comparing file names inside portable projects | Unicode License v3 ([text](Source/Transfer/Unicode-LICENSE.txt)) |
| [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) | `Source/Engine/third_party/signalsmith` | Elastic audio and pitch shifting | MIT ([text](Source/Engine/third_party/signalsmith/Stretch-LICENSE.txt)) |
| [Signalsmith Linear](https://github.com/Signalsmith-Audio/linear) | `Source/Engine/third_party/signalsmith/signalsmith-linear` | FFT and vector math for the stretcher | MIT ([text](Source/Engine/third_party/signalsmith/Linear-LICENSE.txt)) |
| [PFFFT](https://github.com/marton78/pffft) | `Plugins/third_party/pffft` | Spectral processing on Windows | BSD-style FFTPACK license ([text](Plugins/third_party/pffft/LICENSE.txt)) |
| [Inter](https://github.com/rsms/inter) | `Assets/Fonts` | Interface type | SIL Open Font License 1.1 ([text](Assets/Fonts/Inter-OFL.txt)) |
| [IBM Plex Mono](https://github.com/IBM/plex) | `Assets/Fonts` | Monospaced readouts | SIL Open Font License 1.1 ([text](Assets/Fonts/IBMPlexMono-OFL.txt)) |
| [Versilian Community Sample Library](https://github.com/sgossner/VCSL) | `Assets/Examples/LongDivision` | Percussion and piano in three example studies | CC0 1.0 (dedication and per-file credits inside the archive) |

## Included with JUCE

These libraries ship inside the JUCE checkout and are compiled into Undercut. Their license files are in the JUCE source tree at the paths shown.

| Component | Used for | License | Path under `modules/` |
| --- | --- | --- | --- |
| Steinberg VST3 SDK | Hosting VST3 plug-ins and building Undercut's own | MIT | `juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt` |
| zlib | Compression | zlib License | `juce_core/zip/zlib/LICENSE` |
| FLAC | FLAC audio files | BSD-style (Xiph.Org) | `juce_audio_formats/codecs/flac/Flac Licence.txt` |
| Ogg Vorbis | Ogg Vorbis audio files and codec previews | BSD-style (Xiph.Org) | `juce_audio_formats/codecs/oggvorbis/Ogg Vorbis Licence.txt` |
| libpng | PNG images | PNG Reference Library License v2 | `juce_graphics/image_formats/pnglib/LICENSE` |
| IJG libjpeg | JPEG images | Independent JPEG Group License | `juce_graphics/image_formats/jpglib/README` |
| HarfBuzz | Text shaping | Old MIT | `juce_graphics/fonts/harfbuzz/COPYING` |
| SheenBidi | Bidirectional text | Apache License 2.0 | `juce_graphics/unicode/sheenbidi/LICENSE` |

### Optional: ASIO on Windows

Builds configured with `-DUNDERCUT_ENABLE_ASIO=ON` include Steinberg's ASIO SDK from JUCE (`juce_audio_devices/native/asio/LICENSE.txt`). Steinberg licenses it under either the proprietary Steinberg ASIO License or the GNU General Public License v3. The default build leaves ASIO out.

## Generation services

Song, part and sample generation sends requests to Google AI Studio or Stability AI using the API key you enter. Those services, and the audio they return, are governed by the providers' own terms.
