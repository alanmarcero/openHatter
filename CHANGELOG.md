# Changelog

## v4.12.0

- Rebuilt the factory preset bank to 128 sample-calibrated hi-hats, rides, crashes, tambourines, shakers, and reverse risers emphasizing Club, Trance, Uplifting, and Psy styles across `Uplifting`, `Trance`, `Club`, `Psy`, `Progressive`, `Classic`, `Crash`, `Ride`, `Tamb & Shaker`, and `Reverse`, matched against real drum samples and exercising all 14 air models (`Crash Splash`, `Ride Bell`, `Tambourine`, `Cabasa`), `Color`/`Density`/`Grain` shaping, 5000 ms cymbal decay tails, and convex reverse-cymbal risers.

## v4.11.0

- Extended `Air Attack` to 0-2500 ms with a convex reverse-cymbal vacuum riser law above 40 ms, upward spectral bloom, continuous modal shimmer feed during the swell, crest-aligned stick/thump impact, and post-attack one-shot release clamping so long reverse cymbals swell cleanly to peak.
- Expanded the factory preset bank from 112 to 136 presets across `Crash`, `Ride`, `Tambourine`, `Shaker`, `Reverse`, and `Synthwave` categories while keeping slots 0-111 and legacy `Preset` / `Preset Bank` automation ranges intact.

## v4.10.8

- Cut real-time audio CPU demand by more than half across 64-sample ASIO playback and 24-voice polyphony: refactored `HatEngine` to voice-outer 64-sample sub-span processing, vectorized the 14-mode bronze cymbal bank, 4-mode shell resonators, stereo 4-stage air SVF cascade, split-band sizzle filter, and 4-line Jot FDN reverb with SSE2, added settled-energy modal and silent-tank bypasses, skipped dirty-only delay buffer clears on note-on, replaced per-sample `tanh`/`log(cosh)`/trig calls with a 512-knot cubic LUT and cached block multipliers, cached raw parameter atomic pointers and MIDI CC masks, and enabled `ClangCL` `-O3` on Windows builds.
- Expanded `More air models` with `Crash Splash`, `Ride Bell`, `Tambourine`, and `Cabasa` (14 air models total), extended `Air Decay` to 5000 ms, and added `Color`, `Density`, and `Grain` shaping controls to the `Layers` view.

## v4.10.7

- The MIDI monitor now names MIDI 60 `C3`, as the DAW does. MIDI 60 is the base note: it plays the hat as set, Preview plays it before the first MIDI note, and `Key tracking` transposes other notes from it.

## v4.10.6

- Moved the plugin version readout from the top-left header to the bottom-right corner of the hover info bar.

## v4.10.5

- Expanded `HatEngine` from single-voice playback to 24-voice polyphony with deterministic per-voice noise decorrelation, per-voice Full ADSR note-off and sustain pedal tracking, release-first voice stealing, and all-voice CC 123 choking.
- Excluded Python helper processes (`python`, `python3`, `pythonw`) from overwriting `LastSessionState`.
- Added a Windows CI assertion verifying the built VST3 binary exists and is non-empty before `pluginval` validation and packaging.

## v4.10.4

- Eliminated `900x700` minimum-size `Limiter ceiling`, `Limiter release`, and `Output gain` label truncation and responsive readout crowding, and refreshed README screenshots.
- Added `Default`, `Enter Value...`, `0.0 dB`, `Copy`, and `Paste` to the right-click `Value` submenu, fixed `Cb2`/`B#1` note parsing, and hid the unbound `.syx` export button.
- Cleared active MIDI CC overrides when resetting at default, stopped `PeakMeter` timers on teardown, and cleaned temporary WAV drag files.

## v4.10.3

- The hats keep their 48 kHz level and tone at 88.2 kHz and above. At 192 kHz program 0 was 1.5 dB louder and brighter, because the sizzle drive and the drive mix changed with the sample rate.
- A high note plays the same stick partials at every sample rate. Above 48 kHz it also played partials over 24 kHz.

## v4.10.2

- The README gives the EQ band note ranges that the plugin uses (A0-A2, A3-A5, A6-A8).
- Notes released while the host bypasses openHatter stop.
- A reversed hat ends on the beat. A hat shorter than the sync window swelled early and quietly.
- pluginval, auval and the VST3 test host no longer write the last-session file.
- Switch parameters restore as fully on or off when a session loads.
- At the minimum editor size with advanced controls on, the limiter knobs show their full titles.
- Standalone crash recovery reads the settings file the app writes.
- The README screenshots show the current editor.
- The noise layers keep their level and tone at 96 and 192 kHz. Above 48 kHz the audible part of the noise got quieter.
- EQ note entry keeps the octave when an accidental crosses it: Cb2 is B1 and B#1 is C2.
- The high shelf reaches A6 (1760 Hz).
- The README says what Lock in does: it keeps a rendered hit for Drag WAV and the session, and the plugin always synthesizes.
- Pitch bend and sustain apply at their own sample at any block size. They applied from the start of the block.
- Extended Settings hides the tuning file and Reset to 12-TET buttons, which did nothing in openHatter.
- Output gain and MIDI volume changes ramp over 5 ms instead of stepping, so a CC 7 move does not click.
- The Settings Guide lists the file types that drag and drop imports (.ohtpreset, .xml, .fxp, .zip), the WAV toolbar button, the three right-click items, and Esc as a close key.
- The reported tail covers the echo at slow tempos, so offline bounces keep the last repeats. At 40 BPM the tail ended while the echo was at -40 dBFS.
- Extended Settings hides the controls that openHatter does not use, and the Post-FX tab.

## v4.10.1

- Adds an app icon to the Windows and macOS builds.
- Fixes the Windows build by defining `NOMINMAX` and `NOGDI` before `windows.h`.

## v4.10.0

- Adds CLAP plugin format, extended settings, patch library, hover info bar, and MIDI panic/pitch-bend/sustain/CC121 support.
- Guards multi-bus mono buffer bounds with zero-allocation oversized mono block chunking, preserves locked master section across state/preset recall, and fixes temp WAV overwrite and Linux standalone config path.

## v4.9.2

- Unifies parameter locking across all parameters under a single Right/Alt-click `Lock Param` menu item (checked when enabled) and removes separate lock icons and section locks.
- Adds a Value submenu alongside MIDI CC in knob/control right-click menus.

## v4.9.1

- Widen the **Limiter on** button and **Reverse sync** selector at minimum window width so Windows DirectWrite text metrics never clip.

## v4.9.0

- **Host-Grid Roll Sync:** Aligns active rolls to the host grid after seeks.

- **Expanded Air Models & Preset Bank:** Added `Pulse Stack` (asymmetric six-pulse bank with resonant bandpass + highpass shaping) and `Digital Metal` (6-bit quantized metal + noise blend) under `More Air Models` (`extra_air_type`), and expanded the factory bank from 56 to 112 presets across 13 styles via `Preset Bank` (`preset_bank`) while preserving original slot ranges and older session recall.
- **MIDI CC Parameter & Button Routing:** Added right-click MIDI CC mapping for parameters and editor action buttons (preview, preset navigation, undo/redo, A/B, preset browser controls, WAV export, page tabs, advanced view, and section locks), including sample-accurate preview triggering and headless action dispatch.
- **Preset & UI Audit:** Tuned all 56 expanded presets to match their names, genres, and level/attack targets; fixed active toggle button contrast (`EdmLookAndFeel`), narrow `Output` limiter label scaling, and panel spacing at min/default/max window sizes.

## v4.8.7

- Bounds-checks RIFF/WAV chunks and frame counts in `HatWavCache::fromWavBytes` and removes unaligned pointer casts.

## v4.8.6

- Lines the envelope drag points up with the taller hat page.

## v4.8.5

- Gives the hat page room for the full cymbal monitor, envelope, and output row.
- Right-click an EQ note to pick a note in that band.

## v4.8.4

- Aligns the suite bar, presets, WAV drag behavior, and editor layout.
- Aligns the JUCE 8 license and hardens CI.

## v4.8.3

- **Note-Snapped EQ:** Snap all three EQ bands to chromatic notes (A-G with sharps) across two-octave ranges (`E1` to `E3`, `B4` to `B6`, `A#7` to `A#9`), matching OpenKicker's EQ design and behavior.

## v4.8.2

- **Parameter Locking:** Add per-parameter locking across every plugin parameter, persisted in session state and preserved across preset loads and randomization.

## v4.8.1

- **UI & Suite Fixes:** UI polish, MIDI Learn for choke and CC, zero-level dimming, EQ collar focus, unit formatting and typed-value entry, per-slot A/B undo, inline preset confirms, and screen-reader titles.

## v4.8.0 — 2026-11-20

Upgrades the hat synth, effects DSP, and key-tracking control:

- **Oversampled metal & modal bronze/shell:** 4x PolyBLEP AnalogMetal ring-mod matrix, ZDF modal BronzeCymbal bank, and energy-storing shell resonators.
- **Filters, saturation & space:** TPT ZDF SVFs, split-band ADAA hiss saturation, Lagrange fractional-delay CombWash with HF damping, and Jot-style FDN reverb with modulated reads and smoothstep gating.
- **Stereo, distortion & echo:** Per-channel xorshift64* noise with L/R detune and orthogonal diffusion, 4x oversampled pre/de-emphasis distortion, and filtered ADAA echo loop.
- **Key Tracking:** New Key Tracking knob in the Hat Synth panel tuning metallic partials, bronze, and body modes to the played MIDI note.
