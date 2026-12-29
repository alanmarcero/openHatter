# openHatter

A tunable spun-bronze and air hi-hat synthesizer plugin for electronic and trance drums, combining a 14-model air engine, modal bronze shell resonators, and pitch-tracking stick strikes.

[Download latest release](https://github.com/alanmarcero/openHatter/releases/latest) | [Install with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager/releases/latest) | [All plugins](https://alanmarcero.com/plugins)

![openHatter](docs/screenshots/preview.png)

## Features

openHatter synthesizes closed ticks, off-beat open hats, rides, and held cymbal washes with 24-voice polyphony across four editor views (`Hat`, `Layers`, `Pattern`, and `Effects`) with an `Advanced controls` toggle for extended shaping parameters.

The `Hat` view displays an animated off-beat cymbal synchronized to the host clock (138 BPM in standalone), live Air and Body decay meters, a MIDI input monitor, the draggable ADSR `Amplitude envelope`, and the master `Output` strip. Select `One-shot` to play natural tails (release capped at 800 ms) or `Hold notes` to sustain until a matching MIDI note-off (release up to 20 s).

The `Layers` view separates the air tail from the bronze body and stick articulation:
- Air tail offers 8 models under `Air type` (`909 Crisp`, `Anjuna Silk`, `Velvet Shimmer`, `Lo-Fi Crunch`, `808 Analog Metal`, `Bronze Shimmer`, `Trance Sizzle`, `Spectral Wash`) plus 6 under `More air models` (`Pulse Stack`, `Digital Metal`, `Crash Splash`, `Ride Bell`, `Tambourine`, `Cabasa`), with `Color`, `Density`, and `Grain` controls. DSP uses 4x oversampled PolyBLEP metal oscillators, TPT ZDF state-variable filters, and split-band ADAA saturation.
- Bronze body pairs a 14-mode bronze cymbal bank with 4 shell resonators and fractional MIDI `Key tracking` (0 to 100%). MIDI 60 (`C3`) plays the hat as set; other notes transpose from it.
- Stick contact selects `Crisp Stick`, `Pedal Foot`, or `Laser Tick` with 1 to 5 micro-bounce strikes, bounce spread, decay, humanization, and stereo pan spread.

The `Pattern` view configures a velocity response curve (0.25 to 4.0) scaling air, stick, and reverb together, alongside a host-grid-aligned `Roll` generator (`1/8`, `1/16`, `1/32`). Pitch bend, sustain, CC 121 reset, and standard MIDI CC 7 (output volume) and CC 74 (air brightness) remain active unless reassigned, and CC 120/123 stop active hits and rolls. Right-click any parameter or editor button to map MIDI CC (0-127) or toggle `Lock Param`.

The `Effects` view chains a 4x oversampled `Exciter` (`Tape Warmth`, `Tube Sheen`, `Hard Clip`, `Crystal Exciter`), a parallel stereo `Dynamics` compressor, and a `Space` stage containing a 4-line Jot FDN gated shimmer reverb, a tempo-synced dotted-sixteenth stereo ping-pong echo, and a host-synced `Reverse sync` swell (`Off`, `Beat End (Sync)`, `Beat 4 Auto`, `1/2 Beat`, `1/4 Beat`). The `Output` strip provides stereo width, a note-snapped 3-band EQ (`A0`-`A2`, `A3`-`A5`, `A6`-`A8`, +/-12 dB), a brickwall limiter, output gain, and a peak meter.

Audio routing exposes the main stereo `Output` plus three optional auxiliary stereo buses (`Air`, `Chick`, `Reverb`) with 0 samples of reported latency. The plugin includes 136 factory presets across 19 styles (Uplifting, Rolling, Progressive, Psy, Tech, Classic, House, Garage, Breaks, Electro, Dub, Minimal, Hard Dance, Crash, Ride, Tambourine, Shaker, Reverse, and Synthwave), a Patch Library browser, Setup / Extended Settings, a Hover info bar, searchable user presets with favorites in `Documents/Alan Marcero/openHatter/Presets`, Undo/Redo (`Cmd/Ctrl+Z`, `Shift+Cmd/Ctrl+Z`), A/B compare (`A to B`, `B to A`), and `Lock in`, which keeps a rendered hit for `Drag WAV` export.

## Controls

| View | Controls | Range / options |
| --- | --- | --- |
| Hat | Amplitude envelope (`One-shot` / `Hold notes`), Output strip | Attack 0.05-20 ms, Decay 1-600 ms, Sustain 0-100%, Release 0-20 s; Width 0-200%, 3-band note EQ (+/-12 dB), Limiter ceiling -12 to 0 dB, Output gain -36 to +12 dB |
| Layers (Air tail) | Air type, More air models, Decay, Low-pass, Air level, Color, Density, Grain; Advanced: Attack, Hold, Curve, High-pass, Air width | 14 models, Attack 0-2500 ms (reverse cymbal riser above 40 ms), Decay 20-5000 ms, Color -100% to +100%, Density/Grain 0-100%, HPF 60 Hz-6 kHz, LPF 1.5-20 kHz, Hold 0-120 ms, Air width 0-200% |
| Layers (Body & stick) | Body level, Body tone, Body decay, Contact, Strikes, Stick tone, Stick level; Advanced: Bounce spread/decay/level/pan, Humanize, Key tracking | Body decay 25-900 ms, 3 contact types, 1-5 strikes, Stick tone 1-14 kHz, Bounce spread 2-45 ms, Key tracking 0-100% |
| Pattern | Roll on/off, Division, Velocity curve | `1/8`, `1/16`, `1/32`; Velocity 0.25-4.0 |
| Effects | Exciter (type, drive, sheen, mix), Dynamics (threshold, ratio, attack, release, makeup, mix), Space (size, decay, damping, gate, mix, echo mix, reverse sync/mix) | 4 exciter curves, Comp threshold -40 to 0 dB (1:1-20:1), Reverb decay 50-2500 ms, Gate Off or up to 1500 ms, 5 reverse modes |

## Screenshots

Amplitude envelope in Hold notes mode with a 20-second release:

![openHatter Hold notes envelope](assets/openHatter-envelope.png)

Effects view with Exciter, Dynamics, and Space panels:

![openHatter Effects panel](assets/openHatter-effects.png)

## Installation

Install with [OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager/releases/latest) (recommended) to download and place plugin binaries automatically.

For manual installation on Windows x64, download `openHatter-Windows.zip` from the [latest GitHub Release](https://github.com/alanmarcero/openHatter/releases/latest), extract it, and copy the formats you use into standard system plugin directories:

- VST3 (`openHatter.vst3`): `C:\Program Files\Common Files\VST3`
- CLAP (`openHatter.clap`): `C:\Program Files\Common Files\CLAP`
- LV2 (`openHatter.lv2`): `C:\Program Files\Common Files\LV2`
- Standalone (`openHatter.exe`): run from any folder

If macOS or Linux release archives are published later, standard plugin folders are `/Library/Audio/Plug-Ins/VST3`, `/Library/Audio/Plug-Ins/Components` (AU), and `/Library/Audio/Plug-Ins/LV2` on macOS, and `~/.vst3` and `~/.lv2` on Linux. Rescan plugins in your DAW after copying files.

## Formats and platforms

`CMakeLists.txt` configures the plugin for `VST3`, `AU`, `CLAP`, `LV2`, and `Standalone` targets (with `AU` built on macOS).

All plugins in this collection are in beta. Prebuilt GitHub releases currently ship Windows x64 binaries (`openHatter-Windows.zip`), while macOS and Linux release builds are not yet kept up to date.

## Build from source

Requires CMake 3.22 or newer and a C++20 compiler. CMake fetches JUCE 8.0.9 and Catch2 v3.9.1 via `FetchContent`.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build --output-on-failure
```

On multi-config generators such as Visual Studio or Xcode, pass `-C Release` to `ctest`.

## License

GNU Affero General Public License v3.0 (AGPL-3.0). See [LICENSE](LICENSE) and [THIRD_PARTY.md](THIRD_PARTY.md). JUCE remains under its own license.
