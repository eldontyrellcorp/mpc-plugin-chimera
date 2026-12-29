# Chimera

A wavescanning polysynth for Akai MPC standalone hardware (MPC OS 3.10.1 or later), by Stephane Schmitz,
built with the MPC Plugin SDK. Instrument, 0 in / 2 out, MIDI in. Manufacturer "Stephane Schmitz",
name "Chimera", uid `SVig`.

**Version 0.3.0 = phases 1–3** of the plan in [DESIGN.md](DESIGN.md): the core engine, the mutants,
ring mod, noise, four DAHDSR envelopes and LFOs, macros, a 16-slot matrix, an effects chain, an
arpeggiator, user wavetables, an HQ oscillator mode, 100 programs and a new touch UI with a simulated
OLED screen.

## The hardware it is modelled on

Chimera follows the architecture of the **ASM Hydrasynth** (2019), a wavetable polysynth.

- **Shared with the Hydrasynth**:
  - two WaveScan oscillators with 8 wave slots each, plus a third oscillator;
  - four "mutants" with the same family of modes: FM Linear, Osc Sync, the PW warps, Harmonic,
    Phase Diff and Wav Stack;
  - ring mod and noise;
  - a multimode filter plus a morphing LP/BP/HP filter, in series or in parallel;
  - eight macros, a modulation matrix with poly aftertouch;
  - Pre-FX → Delay → Reverb → Post-FX, and an arpeggiator.
- **Smaller than the hardware**: 4 envelopes and 4 LFOs instead of 5 each, 16 matrix slots instead
  of 32, a bank of 64 original waves (plus 8 user slots) instead of the Hydrasynth's own set, and no
  ribbon controller.

The DSP, the waves, the drawings and the name are original: no ASM code, wavetables, presets or
artwork are used. Hydrasynth is a trademark of Ashun Sound Machines; this plug-in is not affiliated
with ASM.

## Screens

| | |
|---|---|
| ![HOME: the macros, filter and amp controls](preview/01_HOME.png) | ![OSC 1: the wave slots and WaveScan](preview/03_OSC_1.png) |
| ![MUTANT 1-2](preview/04_MUTANT_1-2.png) | ![FILTERS](preview/08_FILTERS.png) |
| ![MOD 1-4: the modulation matrix](preview/12_MOD_1-4.png) | ![FX: Pre-FX and Post-FX](preview/16_FX.png) |

Every page is in [`preview/`](preview/).

## What works

- Up to 8 voices (`Voices` 1–8), Poly / Mono / Legato, glide (also polyphonic), pitch bend range,
  stereo voice spread, sustain pedal (poly mode).
- **OSC 1 and OSC 2**: 8 wave slots each. `Slots` sets how many are used; `Scan` (and the mod matrix)
  crossfades through them. With `Slots` = 1 the oscillator is a plain single-wave oscillator.
- **OSC 3**: one wave. Coarse and fine tuning on all three.
- **64 original waves** (basic, additive, formant/vowel, sync, fold, FM, phase distortion, noise-ish),
  band-limited with one mip level per octave, plus **8 user waves** ("User 1" … "User 8" at the end
  of every wave list): put `User1.wav` … `User8.wav` in the plugin's `Content/user/` folder. A file of
  up to 4096 frames is one cycle (resampled to 2048); a longer one gives its first 2048 frames. Mono or
  stereo (left channel), any bit depth. Read when the plugin loads; a missing file is a sine.
- **HQ Osc**: runs the oscillators and mutants at 2× and decimates with a half-band filter before the
  filters. Less aliasing on hard FM / sync / PW sweeps, at roughly twice the oscillator cost.
- **Mutants**: two per wavescan oscillator (M1 → M2 on OSC 1, M3 → M4 on OSC 2), each with Mode,
  Depth, Ratio, Source and Wet:
  - **FM Linear**: phase modulation by a sine at `Ratio`, or by OSC 1/2/3 (self-feedback works) or noise.
  - **Osc Sync**: hard sync; `Depth` sweeps the slave from `Ratio` to 8 × `Ratio`.
  - **PW Orig / PW Squeeze / PW Warp**: three ways of bending the phase into pulse-width-like shapes.
  - **Harmonic**: adds a sine at harmonic `Ratio` (shown as H1–H16).
  - **Phase Diff**: the wave minus a copy shifted by `Depth` (a saw becomes a variable pulse).
  - **Wav Stack**: `Ratio` copies (2–6; 2–4 on 32-bit MPCs), detuned up to ±60 cents by `Depth`.
  Warps (FM, sync, PW) bend the read phase; Harmonic, Phase Diff and Wav Stack mix extra reads in.
  A warp placed after one of those re-reads the wave, so put warps first when you chain one of each.
- **Mixer**: levels and F1/F2 routes for OSC 1–3, **ring mod** (OSC 1 × OSC 2, after the mutants) and
  **noise** (white or pink).
- **Filter 1**: Ladder 24 dB (zero-delay feedback, driven), LP 12, BP 12, HP 12, Notch, **Vowel** (three
  formant band-passes: the cutoff moves A → E → I → O → U from 80 Hz to 8 kHz, so Env 2 and the mod
  matrix make it talk; resonance narrows the formants). Drive, key tracking, Env 2 amount.
- **Filter 2**: state-variable filter morphing LP → BP → HP; key tracking, Env 2 amount.
- **Routing**: Serial (F1 → F2), Parallel (each source's route splits it between the filters), F1 Only.
- **Envelopes**: Amp (with velocity amount), Env 2 (wired to both filters), Env 3 and Env 4 (with
  **Loop**: back to the attack when the sustain stage is reached, while the key is held). All
  **DAHDSR**: Delay and Hold stages (0–5 s) and a **Curve** (−100 % = linear-ish/snappy, 0 = the
  classic analogue shape, +100 % = very exponential).
- **LFO 1–4**: Sine, Triangle, Saw, Square, S&H, Smooth random; free rate or tempo sync (1/32 … 4 bars,
  follows the MPC's tempo); key trigger or free running. Per voice.
- **Macros 1–8**: plain 0–100 % knobs that are mod sources, on the MAIN page.
- **Mod matrix**: 16 slots × (source, destination, amount ±100 %).
  - Sources: Amp Env, Env 2–4, LFO 1–4, Velocity, Mod Wheel, Aftertouch, Key Track, Random (per
    note), Bend, Macro 1–8. *Aftertouch* takes the larger of channel aftertouch and **poly
    aftertouch**, so MPC pads modulate each note separately.
  - Destinations: Pitch, O1/O2/O3 Pitch (±12 st at 100 %), O1/O2 Scan, O1/O2/O3 Level, Ring Level,
    Noise Level, F1 Cutoff, F1 Reso, F1 Drive, F2 Cutoff (±6 oct at 100 %), F2 Reso, F2 Morph, Amp,
    Pan, LFO 1–4 Rate (±4 oct), M1–M4 Depth, M1–M4 Wet; and for the effects PreFX/PostFX Depth and
    Mix, Dly Fdbk, Dly Mix, Rev Mix, Rev Tone. The effects are shared by all voices, so only the
    global sources reach them (Mod Wheel, channel Aftertouch, Bend, Macros).
- **Effects**, in series after the voices: **Pre-FX → Delay → Reverb → Post-FX**.
  - Pre-FX and Post-FX: Chorus, Ensemble (3-phase), Flanger, Phaser, Tremolo, Distortion, Lo-Fi
    (bit/rate reduction); Rate, Depth, Amount (feedback / drive / crush), Tone, Mix.
  - Delay: Stereo, Ping-Pong, Tape (wow and saturation in the loop); time in ms or synced to the
    MPC's tempo (1/32 … 1 bar, dotted and triplet), feedback up to 95 %, tone, mix.
  - Reverb: Room, Hall, Plate, Cloud (8-line feedback delay network with diffusers); time (RT60
    0.2–20 s), pre-delay, tone, mix.
- **Arpeggiator**: Up, Down, Up-Down, Down-Up, Played order, Random, Chord; 1/4 … 1/32 with triplets,
  1–4 octaves, gate, swing, hold. Follows the MPC's tempo and starts on the grid when the transport runs.
- **120 programs**, named by category: BA bass (16), LD lead (15), PD pad (17), KY keys (11),
  PL pluck (9), BL bell (6), AR arpeggio (15), ST strings/brass (7), OR organ (4), VX vox (4),
  FX effects/drones (11), PC percussion (5). Programs 101–120 were made from an analysis of a
  20-section synth demo recording (level, note timing, pitch range, brightness, noise, harmonics,
  stereo width, tails): one new patch in the spirit of each section, built from Chimera's own waves. Every program has the same **macro layout**: 1 Bright,
  2 Wave, 3 Character, 4 Resonance/Drive, 5 Motion, 6 FX, 7 Delay, 8 Reverb. Mod slots 1–8 are the
  program's own modulation (most use velocity, mod wheel and aftertouch, so play the pads with
  pressure). Levels are balanced by rendering: loud patches peak at −3 dBFS on an 8-note chord.

## Screen pages

The touch UI is drawn by `tools/make_skin.py` (see `preview/` for every page). Each page looks like the
front of a modern hardware wavetable synth: an **OLED-style screen** (violet-to-blue title bar, eight
parameter boxes with the live name, value and a bar; wave selections show the selected wave's
shape) above **eight knobs with lit rings**, and a strip of **seven page buttons** whose LED shows the
current one. The 16 Q-Links follow the layout row by row: rows 1–2 are the screen boxes, row 3 the
left four knobs, row 4 the right four. Double-tap a control for the large value overlay.

The 17 pages sit under the MPC's **seven page buttons**. A button can hold several pages: press it
again to step to the next one. The title bar shows the button, the page and its position (for
example "OSC · MUTANT 1-2 · 2/4"), and the dots under each button show how many pages it holds.

| Button | Pages (press again for the next) |
|---|---|
| **HOME** | HOME (macros; volume, glide, cutoff, reso, env, attack, release, reverb) → VOICE (mode, voices, bend, HQ, arp) |
| **OSC** | OSC 1 → MUTANT 1-2 → OSC 2 → MUTANT 3-4 (each oscillator, then its two mutants) |
| **FILTER** | MIXER (levels and filter routes) → FILTERS |
| **ENV** | ENV 1-2 → ENV 3-4 |
| **LFO** | LFO 1-4 |
| **MOD** | MOD 1-4 → MOD 5-8 → MOD 9-12 → MOD 13-16 |
| **FX** | FX (Pre-FX and Post-FX) → DELAY REVERB |

Program-mode Q-Links: Macros 1–8, cutoff, reso, filter env, attack, release, delay mix, reverb mix,
volume.

The artwork is original: no maker's name, logo or copied panel graphics.

## MIDI controllers

Chimera answers MIDI CC messages: the control moves on screen and in the sound (at the next audio block), and the MPC's
parameter display follows. A switch takes its position from an equal part of 0 to 127. Where the MIDI specification has a
standard number for the job, Chimera uses it (5 glide, 7 volume, 71 resonance, 74 cutoff, 73/75/72 amp attack, decay and
release, 76 LFO 1 rate, 91 reverb mix, 92 delay mix, 93 and 95 the pre-FX and post-FX mixes); the other controls sit on numbers it
leaves undefined or general purpose. The eight Macros are on CC 3, 9 and 14 to 19 (see the table): with the mod matrix
they turn any CC controller into whatever a patch needs.

| CC | Control | | CC | Control |
|---|---|---|---|---|
| 2 | Dly Time | | 75 | Amp Decay |
| 3 | Macro 1 | | 76 | LFO1 Rate |
| 4 | Dly Fdbk | | 80 | O1 Level |
| 5 | Glide | | 81 | O2 Level |
| 7 | Volume | | 82 | O3 Level |
| 8 | Rev Time | | 83 | O1 Coarse |
| 9 | Macro 2 | | 85 | O1 Fine |
| 10 | Arp On (switch) | | 86 | O2 Coarse |
| 12 | Arp Mode (switch) | | 87 | O2 Fine |
| 13 | Arp Div (switch) | | 89 | O3 Coarse |
| 14 | Macro 3 | | 90 | O3 Fine |
| 15 | Macro 4 | | 91 | Rev Mix |
| 16 | Macro 5 | | 92 | Dly Mix |
| 17 | Macro 6 | | 93 | PreFX Mix |
| 18 | Macro 7 | | 95 | PostFX Mix |
| 19 | Macro 8 | | 102 | Noise Level |
| 20 | Amp Sustain | | 103 | Ring Level |
| 21 | F1 Drive | | 104 | Env2 Attack |
| 22 | F1 Env | | 105 | Env2 Decay |
| 23 | F1 Key | | 106 | Env2 Sust |
| 24 | F1 Type (switch) | | 107 | Env2 Rel |
| 25 | F2 Morph | | 108 | LFO1 Shape (switch) |
| 26 | F2 Cutoff | | 109 | LFO2 Rate |
| 27 | F2 Reso | | 110 | LFO2 Shape (switch) |
| 28 | F2 Env | | 111 | Spread |
| 29 | Routing (switch) | | 112 | Bend Range |
| 30 | O1 Scan | | 113 | Voices |
| 31 | O2 Scan | | 114 | Voice Mode (switch) |
| 70 | HQ Osc (switch) | | 115 | Amp Vel |
| 71 | F1 Reso | | 116 | M1 Depth |
| 72 | Amp Release | | 117 | M1 Wet |
| 73 | Amp Attack | | 118 | M2 Depth |
| 74 | F1 Cutoff | | 119 | M2 Wet |

Also, as before: the mod wheel (CC 1), sustain (CC 64), pitch bend, channel and polyphonic aftertouch, and all notes off.
Controls not in the table (the wavetable slots, the mod matrix routing, the envelopes beyond Env 2) are for the MPC's own automation.

## Compatibility

Parameters 0–91 are exactly those of 0.1.0; phase 2 adds 92–166, phase 3 adds 167–209. Projects
store every parameter, so sounds saved with 0.1.0 / 0.2.0 load unchanged (the new parameters take
neutral defaults: no delay/hold, curve 0, effects off, arp off, HQ off). The factory programs are all
new in 0.3.0. The user waves, the Vowel filter type and the new mod destinations are appended to
their lists.

## CPU

Measured with `tests/run.sh` (8 notes held, desktop x86, % of a 128-frame block, effects included):

| Programs | avg % |
|---|---|
| all 100: median | 0.7 |
| mono basses and leads | 0.15–0.35 |
| heaviest (PD Lush Stack, FX Riser, FX Mutant Drone) | 1.9–2.2 |

The SDK's rule of thumb is ×15–25 for a Cortex-A17. So on MPC X / Live / One, **8 voices of the heavy
patches could take roughly 20–35 % of a core**, well above the SDK's 15 % target. Wav Stack is capped
at 4 copies there, which helps Super Stack. Lower `Voices` to 4–6 on those models for the heavy
patches. Newer models (Cortex-A55/A76) have much more headroom. **Not yet measured on hardware.**
Unused envelopes, silent oscillators and oscillators without mutants are skipped or take a fast path.

## Build and test

```
python3 tools/build.py      # the SDK's build, then LICENSE into the plugin folder
./tests/run.sh
```

`tests/run.sh` renders every program (8-note chord, mod wheel and aftertouch ramps) to
`build/tests/*.wav`, checks for silence / clipping / NaN, prints level and CPU per program and writes
`build/levels.json`. It then sweeps the features on a chord: every mutant mode, every Pre/Post-FX type,
delay and reverb type, arp mode, HQ, envelope delay/hold/curve and the Vowel filter (finite, audible,
not clipping, different from the dry sound), and runs the SDK's host simulator.

The programs are defined in `tools/make_presets.py` (by parameter and choice *names*, checked against
`build/params.json`) and written to `src/presets_gen.h`. `tests/balance.sh` levels them: build,
render, correct each program's Volume, regenerate, rebuild. The skin is regenerated with
`python3 tools/make_skin.py` (needs Pillow) after a build.

The wave bank is regenerated with `python3 tools/make_wavetables.py` (needs numpy). It writes
`Content/wavetables.bin` and `src/wavetable_names.h`. **Only append waves**: projects store wave choices
by index. If `Content/wavetables.bin` is missing, the plugin falls back to sine/triangle/saw/square.

## Install

Copy `build/Stephane Schmitz - VST - Chimera/` into a folder named `VST2 Plugins` on a drive used by
the MPC. The MPC needs MPC OS 3.10.1 or later, and external plugins must be enabled: Preferences →
Enhancements (Beta) → Enable Enhancements and External Plugin Support.

## Project layout

- `src/Chimera.cpp`: parameter declarations, MIDI, arpeggiator hookup, voice allocation, effects chain,
  program loading.
- `src/engine.h`: the voice (oscillators, mutants, HQ decimator, mixer, filters, envelopes, LFOs, mod matrix).
- `src/envelope.h`: DAHDSR envelope with curve. `src/fx.h`: Pre/Post-FX, delay, reverb. `src/arp.h`: arpeggiator.
- `src/presets_gen.h`: the 100 programs, generated by `tools/make_presets.py`.
- `src/params.h`: parameter indices, choice lists, modulation scaling.
- `src/wavetable.h`: wave bank loading (shared between instances), table reads, mip selection.
- `src/ladder.h`: the 24 dB ladder filter.
- `src/wavetable_names.h`, `Content/wavetables.bin`: generated by `tools/make_wavetables.py`.
- `skins/`: the touch UI (TUI.json, Q-Links.json, images), generated by `tools/make_skin.py`;
  `preview/`: pictures of every page.
- `tests/`: render and feature tests, level balancing.

## Changes

**0.4.0**
- MIDI CC control: 66 controllers move the knobs and switches, with the standard numbers where the MIDI specification has one. The screen and the MPC's parameter display follow. See "MIDI controllers".
- The parameters are unchanged (same numbers): projects saved with 0.3.0 load as they were.

## Licence

GPL-3.0 (see [LICENSE](LICENSE)). All code and every wave are original to this project; the SDK
framework (`svf.h`, `wav.h`, math helpers) is used under its MIT licence, which is compatible with
the GPL.
