<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="Assets/Identity/Undercut.svg">
    <img src="Assets/Identity/UndercutOnLight.svg" width="320" alt="Undercut">
  </picture>
</p>

<p align="center">
  <strong>An open-source digital audio workstation for macOS, Windows and Linux.</strong><br>
  Record, arrange, mix and master with 20 built-in instruments and effects that also run in any VST3 host.
</p>

<p align="center">
  <a href="https://github.com/derekshreds/Undercut/releases/latest"><img src="https://img.shields.io/github/v/release/derekshreds/Undercut?style=flat-square&color=0E625D&label=release" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-0E625D?style=flat-square" alt="MIT License"></a>
  <img src="https://img.shields.io/badge/platforms-macOS%20%7C%20Windows%20%7C%20Linux-0E625D?style=flat-square" alt="macOS, Windows and Linux">
  <img src="https://img.shields.io/badge/plug--ins-VST3-0E625D?style=flat-square" alt="VST3 plug-ins">
</p>

<p align="center">
  <a href="https://github.com/derekshreds/Undercut/releases/latest"><strong>Download</strong></a>
  &nbsp;&nbsp;·&nbsp;&nbsp;
  <a href="Docs/README.md"><strong>Documentation</strong></a>
  &nbsp;&nbsp;·&nbsp;&nbsp;
  <a href="Docs/Building.md"><strong>Build from source</strong></a>
</p>

<br>

[![Undercut's Arrange view: audio and MIDI tracks laid out by song section above the docked mixer, with Vector Poly loaded in the device rack](Docs/Screenshots/counterweight-arrangement.webp)](Docs/Screenshots/counterweight-arrangement.webp)

## Features

- **Record and comp.** Loop-record audio or MIDI, then swipe the best phrases from each pass into a single take.
- **Arrange by section.** Name song sections, move them with their automation, and save alternate running orders such as a radio edit.
- **Elastic audio.** Warp, quantize and transpose recordings independently, or map the tempo to a live performance.
- **Expressive MIDI.** A piano roll with MPE, per-note pressure, release velocity, groove templates and reference notes from other tracks.
- **Mix with buses, sends and sidechains.** Pre- and post-fader effect chains, groups, returns and keyed dynamics, all latency-compensated.
- **Master and deliver.** Loudness-targeted masters with true-peak limiting, aligned stems, per-section exports and file analysis.
- **Portable projects.** Package a project and its media into one `.undercutpack` file that opens on another computer.
- **Optional generation.** Generate songs with Google's Lyria, or parts and samples with Stable Audio, using your own API key, then fit them to your arrangement.

<p align="center">
  <a href="Docs/Screenshots/counterweight-mixer.webp"><img src="Docs/Screenshots/counterweight-mixer.webp" width="50.5%" alt="Expanded mixer showing pre- and post-fader effects, sends and output routing for each channel"></a>
  <a href="Docs/Screenshots/vector-poly.webp"><img src="Docs/Screenshots/vector-poly.webp" width="47.5%" alt="Vector Poly's Stack voice page with the saw bank, sub, filter and keyboard"></a>
</p>

## Instruments and effects

Every device runs inside Undercut and as a standalone VST3 plug-in, and presets move between the two.

| Device | What it does |
| --- | --- |
| **Vector Poly**<br><sub>Synthesizer</sub> | Two layers, four oscillators per voice, stereo unison, an XY morph pad, an eight-row mod matrix and an arpeggiator |
| **Meridian**<br><sub>Sampler</sub> | 16 pads with velocity layers, round robin, chromatic playing, choke groups and auxiliary outputs |
| **Ember Synth**<br><sub>Synthesizer</sub> | 24-voice subtractive synth that responds to pedal, pitch bend, mod wheel and pressure |
| **Drift Pad**<br><sub>Pad synthesizer</sub> | 24-voice stereo pad with evolving harmonics and polyphonic pressure |
| **Contour EQ**<br><sub>EQ</sub> | Low shelf, mid bell and high shelf |
| **Spectral EQ**<br><sub>Dynamic EQ</sub> | 24 bands with static or keyed dynamics, mid/side and linear phase |
| **Press Compressor**<br><sub>Compressor</sub> | Adjustable knee, sidechain filters and stereo link |
| **Prism Multiband**<br><sub>Multiband dynamics</sub> | Four bands of compression and expansion, each with its own sidechain key |
| **Beacon Limiter**<br><sub>Limiter</sub> | Sample-peak and 8× true-peak limiting with adaptive release |
| **Crest Transient**<br><sub>Transient shaper</sub> | Attack and body shaping that can leave the sub untouched |
| **Pulse Duck**<br><sub>Ducker</sub> | Tempo-synced or sidechain-triggered ducking, optionally below a crossover |
| **Tide Rider**<br><sub>Level rider</sub> | Automatic level riding with a K-weighted detector |
| **Alloy Saturator**<br><sub>Saturation</sub> | Oversampled drive with mid/side placement and bass protection |
| **Grain Crusher**<br><sub>Bitcrusher</sub> | Bit-depth and sample-rate reduction that keeps the dry low end |
| **Halo Reverb**<br><sub>Reverb</sub> | Room, plate and hall with ducking and tempo-synced pre-delay |
| **Echo Delay**<br><sub>Delay</sub> | Stereo and ping-pong delay with swing, dual clocks, diffusion and hold |
| **Orbit Chorus**<br><sub>Chorus</sub> | Three modulated taps with phase lock and wet ducking |
| **Sweep Flanger**<br><sub>Flanger</sub> | Stereo cross-feedback and tempo-synced sweeps |
| **Pendulum Pan**<br><sub>Auto-pan</sub> | Tempo-synced panning with swing and a low-end anchor |
| **Parallax**<br><sub>Stereo imager</sub> | Four-band width control with generated stereo and a vectorscope |

## Get started

Download the latest build for your platform from [Releases](https://github.com/derekshreds/Undercut/releases/latest), open Undercut, and choose a finished song from **Project → Example projects**. The [documentation](Docs/README.md) covers everything from your first track to mastering.

## Build from source

You need Git, CMake 3.22 or newer and a C++17 compiler. CMake downloads JUCE while configuring.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 4
cmake --install build --config Release --prefix out
```

The app and a `VST3` folder with all 20 plug-ins are installed to `out`. [Building from source](Docs/Building.md) has the per-platform setup, Linux packages, tests and build options.

## License

Undercut is released under the [MIT License](LICENSE). It is built with [JUCE](https://juce.com), which is licensed under the AGPLv3 or a commercial license, and includes the third-party components listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
