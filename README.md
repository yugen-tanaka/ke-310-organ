<p align="center">
  <img src="assets/icon_256.png" width="128" height="128" alt="KE-310 Organ Icon">
</p>

<h1 align="center">KE-310 Organ &amp; KE Rhythmbox</h1>
<p align="center">
  <strong>Retro Home Organ Collection #1</strong> by <strong>Yuguen Organ (ゆうげんオルガン)</strong><br>
  1979 Analog Transistor Home Organ &amp; Built-In / Standalone Analog Rhythm Synthesizer &mdash; VST&reg; 3 / macOS AudioUnit (AU) / Standalone
</p>
<p align="center">
  <em>Current Status: Public Alpha (<code>v0.2.2-alpha</code>) &bull; License: AGPLv3 &bull; <a href="CHANGELOG.md">Release Notes / 更新履歴</a></em>
</p>

<p align="center">
  <img src="assets/gui_screenshot.png" alt="KE-310 Organ GUI with Embedded KE Rhythmbox and Electro Chord Bass II">
</p>

<details>
<summary>Standalone <strong>KE Rhythmbox</strong> GUI &amp; <strong>KE-310 Organ</strong> Settings View Screenshots / 単体版リズムボックス＆設定画面スクリーンショット</summary>

<p align="center">
  <strong>KE Rhythmbox (Standalone / VST3 / AU)</strong><br>
  <img src="assets/gui_rhythmbox_screenshot.png" alt="KE Rhythmbox Standalone GUI">
</p>

<p align="center">
  <strong>KE-310 Organ &mdash; Settings View (Upper knobs &amp; tone levers stay visible)</strong><br>
  <img src="assets/gui_settings_screenshot.png" alt="KE-310 Organ Settings View">
</p>

</details>

---

## Overview / 概要

**KE-310 Organ** is the first instrument in the **Retro Home Organ Collection** developed by **Yuguen Organ (ゆうげんオルガン)**.
Based on system identification from hardware line-out recordings and a divider-based organ architecture, it models the tone generators, register-dependent formant filter banks, keying/envelope behavior, spring reverb, built-in **KE Rhythmbox** analog percussion synthesizer, and **Electro Chord Bass II** automatic accompaniment system of the 1979 KE-310 transistor home organ in real-time C++20 DSP (`JUCE 8`). Alongside **KE-310 Organ**, the rhythm section is also included as a dedicated standalone instrument plugin (**KE Rhythmbox**).

**KE-310 Organ** は、**Yuguen Organ（ゆうげんオルガン）** が贈る **Retro Home Organ Collection 第1弾** です。
1979年製トランジスタ電子オルガン（KE-310）の実機ラインアウト収録音をもとにシステム同定を行い、分周方式を前提とした音源・音域別フォルマントフィルタバンク・キーイング／エンベロープ挙動・スプリングリバーブ、内蔵リズムマシン **KE Rhythmbox**、および自動伴奏システム **Electro Chord Bass II** をリアルタイム C++20 DSP（JUCE 8）で再現しました。オルガン本体への内蔵に加え、**KE Rhythmbox** 単体プラグイン（VST3 / AU / Standalone）も同梱しています。

> [!NOTE]
> This is an **Alpha release (`v0.2.2-alpha`)**, adding the built-in **Electro Chord Bass II** automatic accompaniment system, a **2-Zone Split (`Lo/Up`)** MIDI mode for single-keyboard play, and an upgraded **independent integer divider** pedalboard engine. See [CHANGELOG.md](CHANGELOG.md) for what changed. Feedback, bug reports, and DAW compatibility reports via GitHub Issues are welcome.

---

## Key Features / 主な機能

### KE-310 Organ
- **v2 Organ Sound Engine (Re-identified from Hardware Line-Out Recordings)**:
  - Rebuilt Upper, Lower, and Pedal tone models (all 19 voices) with register-dependent filter banks, refined harmonic structure, subtle analog crosstalk/bleed, and multi-contact keying transients
  - Bandlimited wavetable synthesis with precomputed note caches for low-CPU real-time performance (2–5× faster in dense multi-tab / chord scenarios)
  - Eliminated digital re-strike click discontinuities on sounding notes and Pedal `STRING BASS` legato/retrigger transitions
  - Hardware-calibrated volume balances across manuals, presets, pedal, and embedded rhythmbox, including authentic non-zero volume knob floors
  - Calibrated knob curves & ranges: `REPEAT RATE` (**3.6–10.1 Hz**, linear Hz), `PERCUS. DECAY` (audio A-taper, **52–239 ms**), variable `PEDAL SUSTAIN`, and default master tuning **A4 = 440.38 Hz** (adjustable in Settings)
- **3-Manual Organ Architecture (49 / 49 / 13 Keys)**
  - **Upper Manual (49 keys, C3–C7)**: 10 tone levers (`TIBIA 16'/8'/4'/2 2/3'`, `DIAPASON 8'`, `STRING 16'/8'/4'`, `OBOE 8'`, `CLARINET 8'`) + `UPPER SUSTAIN`
  - **Lower Manual (49 keys, C2–C6)**: 6 tone levers (`TIBIA 8'/4'`, `DIAPASON 8'`, `STRING 8'/4'`, `HORN 8'`)
  - **Pedalboard (13 keys, C2–C3)**: 3 tone levers (`BOURDON 16'`, `MAJOR FLUTE 8'`, `STRING BASS`), independent integer divider tone generator with shared phase lock across foot pedal and auto-bass, deterministic RC bus switch transient, low-note priority monophonic keying + `PEDAL SUSTAIN`
- **Electro Chord Bass II (Automatic Accompaniment)**:
  - **`ECB`** master switch with two keying modes: **`SINGLE`** (one-finger play on Lower manual: `C2–B2` Major / `C3–B3` Minor with leftmost-key priority, muting the Lower organ) and **`NORMAL`** (fingered chords across Lower `C2–C5` layered with the Lower organ)
  - **`SINGLE-MEMO`** chord & auto-bass latch (holds the accompaniment pattern until the next key/chord is pressed; automatically disabled when `BREAK` is ON or in `NORMAL` mode) and **`ECB CONSTANT`** (continuous ungated chord/bass sustain)
  - Independent, layerable chord voices (**`PIANO`** & **`BANJO`**) with a dedicated **`ELECTRO-CHORD VOLUME`** knob (scales chord bus only)
  - **`1-5`** (alternating root/fifth) and **`PATTERN`** (style-matched rhythm bass patterns, prioritized over `1-5`) auto-bass driven through the enabled Pedal tone levers (`BOURDON 16'`, `MAJOR FLUTE 8'`, `STRING BASS`) with seamless manual Pedal override
  - **`7th` Bar** (upgrades Major → Dominant 7th and Minor → Minor 7th in `SINGLE` mode), operable via the front-panel bar, APVTS automation, or assignable **MIDI CC (1–119) / Pitch Bend (Any / Up / Down)** in Settings
  - Sample-locked phase synchronization with all 16 **KE Rhythmbox** patterns (`RHYTHM`, `BREAK`, `START/STOP`, `Host Tempo`, and `Host Sync`); routes through `Stationary Out` (and into `Rotor Out` when `ENSEMBLE` is ON)
- **Upper Preset Section**:
  - `ORGAN SILENT`, `PERCUS. 2 2/3'` (single-trigger legato behavior), `WOW TRUMPET` (envelope-triggered wah sweep with legato carry-over), `BANJO`, `MANDOLIN`, `MARIMBA` (alternating 8'/4' repeat VCA), `PIANO`, `HARPSICHORD`
  - Authentic shared 8'/4' decay keying behavior (`PIANO` / `HARPSICHORD` + `UPPER SUSTAIN` interaction matching hardware behavior)
- **Built-in Hornless Rotary Drum Speaker & Effects**:
  - Mechanical **single-rotor drum model** *(currently an estimated model, not yet based on acoustic measurements)* with smooth asymmetric motor acceleration/deceleration inertia: `CHORUS` (Slow), `TREMOLO` (Fast), and Brake (both OFF)
  - User-adjustable **Rotary Slow (Hz)** and **Rotary Fast (Hz)** speeds
  - `VIBRATO`, `VIBRATO FAST`, `DELAY VIBRATO` (disabled automatically when `PIANO` / `HARPSICHORD` active, just like hardware), `ENSEMBLE` (routes Stationary voices into Rotor), `REVERB` (spring tank model), and loudness-compensated `EXPRESSION` pedal
- **4-Stereo-Bus Multi-Out (DAW Flexibility)**:
  - `Main Mix` (Stereo) + `Rotor Out` (Stereo) + `Stationary Out` (Stereo) + `Rhythm Out` (Stereo)
  - When both `CHORUS` and `TREMOLO` are OFF, `Rotor Out` passes completely dry (bit-exact bypass) so DAW users can freely insert external rotary speaker or guitar/organ amp plugins per bus
  - Configurable rhythm bus routing in Settings: `Stationary (Bypass Ensemble)` (default — sums post-ensemble so `ENSEMBLE ON` never rotates drums), `Rhythm Out (+ Main)`, or `Rhythm Out (Isolated)`
- **Clean Layout & Gear Settings View**:
  - All 10 rotary knobs and 35 tone levers remain visible at all times; clicking the top-right **Gear icon** toggles the lower bay between the 3-card embedded console (**Pattern Matrix**, **Controls & Transport**, and **Electro Chord Bass II**) and **Settings** (`MIDI Routing & Manual Assignment`, `Tuning, Expression & Rotary`, `Rhythmbox & ECB2 Settings` including `7th Bar MIDI CC / Pitch Bend`)
- **28 Built-in Registration Presets & Flexible MIDI Routing**:
  - Multi-Channel mode (`Upper / Lower / Pedal` independently assignable to `Omni / Ch 1..16 / Off`), **3-Zone Split (`Ped/Lo/Up`)**, and **2-Zone Split (`Lo/Up`)** (ideal for single-keyboard players using automatic accompaniment without a pedalboard)
  - Octave shifts (`-2..+2`), optional pedal octave folding, physical key range clamp toggle, MIDI `CC#11` Expression, `CC#7` Volume, and `CC#64` Knee Sustainer

### KE Rhythmbox (Embedded & Standalone)
- **11 Analog Percussion Voices & 16 Hardware Patterns**:
  - Real-time synthesis of Bass Drum, Snare Drum, Cymbal, High-Hat, Tambourine, Low/High Congas, Low Bongo, Claves, Rim Shot, and Cowbell (no external samples)
  - 16 ROM rhythm patterns (`WALTZ`, `BALLAD`, `MARCH`, `TANGO`, `ROCK I–III`, `BOSSANOVA`, `SWING I–III`, `SAMBA`, `MAMBO`, `BEGUINE`, `CHA-CHA`, `RHUMBA`), `Multi-Pattern` Wired-OR combinator (checkbox or multi-touch simultaneous press), and 0-selection idle state
- **Hardware Action Controls & Organ Synchro-Start (`KE-310 Organ`)**:
  - **`RHYTHM`** (Red button): Arms synchro-start from Beat 1 whenever Pedal or Lower Manual (`C2–C5`) is played; turning OFF stops immediately
  - **`BREAK`** (White button): When `RHYTHM` is ON, plays from Beat 1 only while Pedal or Lower Manual (`C2–C5`) keys are held and stops immediately on release
  - **`VARIATION`** (Black button): Enables pattern variation on supported rhythms (all patterns except `TANGO`, `BEGUINE`, `RHUMBA` per manual)
- **Tone, Tempo Sync & GM MIDI Triggering**:
  - `TONE`: Hardware-modeled asymmetric cut-only passive tone circuit (Left = high-frequency roll-off / Center = flat / Right = low-frequency cut)
  - `VOLUME`: Calibrated linear B-taper range with hardware minimum floor; when embedded in **KE-310 Organ**, rhythm output is level-aligned and follows the organ `TOTAL VOLUME` knob (including Bus 3 `Rhythm Out`)
  - `TEMPO`: **64.8–301.9 BPM** (analog RC beat-period taper) + external mode readout (`HOST TEMPO` / `HOST SYNC`), pinkish-red flashing **Tempo Lamp**, and `Analog Drift`
  - Sync modes: `Internal`, `Host Tempo` (follows DAW BPM with `RHYTHM`/`BREAK` or `START/STOP`), and `Host Sync` (follows DAW transport & PPQ)
  - GM Drum Map MIDI triggering (`Omni / Ch 1..16 / Off`; defaults to `Ch 10` inside `KE-310 Organ` and `Omni` in standalone `KE Rhythmbox`, plus 11 audition trigger pads in standalone)

---

## Download & Installation / ダウンロードと導入方法

Pre-built binaries for both **KE-310 Organ** and **KE Rhythmbox** are published on the [GitHub Releases](../../releases) page (`.zip` archives for **Windows x64**, **macOS Apple Silicon (arm64)**, and **Linux x64**).

### Windows (x64)
- **VST3**: Copy `KE-310 Organ.vst3` and/or `KE Rhythmbox.vst3` into `C:\Program Files\Common Files\VST3\`
- **Standalone**: Run `KE-310 Organ.exe` and/or `KE Rhythmbox.exe` directly from any folder
- **Audio Driver Note**: The Standalone apps use **Windows Audio (WASAPI Shared / Exclusive / Low Latency)** and **DirectSound** (proprietary ASIO drivers are not bundled). If you prefer using an ASIO audio interface directly, please load the `.vst3` plugins inside an ASIO-compatible DAW or VST3 host.

### macOS (Apple Silicon / arm64)
- **VST3**: Copy `KE-310 Organ.vst3` and/or `KE Rhythmbox.vst3` to `/Library/Audio/Plug-Ins/VST3/`
- **AudioUnit (AU)**: Copy `KE-310 Organ.component` and/or `KE Rhythmbox.component` to `/Library/Audio/Plug-Ins/Components/`
- **Standalone**: Copy `KE-310 Organ.app` and/or `KE Rhythmbox.app` to `/Applications/`

> [!IMPORTANT]
> **macOS Gatekeeper Notice (Alpha Unsigned Builds)**
> Because alpha builds are not yet Apple-notarized, macOS may show a *"cannot be opened / damaged"* warning on first launch. After copying the files, clear the quarantine attribute in Terminal:
> ```bash
> xattr -cr "/Library/Audio/Plug-Ins/VST3/KE-310 Organ.vst3"
> xattr -cr "/Library/Audio/Plug-Ins/Components/KE-310 Organ.component"
> xattr -cr "/Applications/KE-310 Organ.app"
>
> xattr -cr "/Library/Audio/Plug-Ins/VST3/KE Rhythmbox.vst3"
> xattr -cr "/Library/Audio/Plug-Ins/Components/KE Rhythmbox.component"
> xattr -cr "/Applications/KE Rhythmbox.app"
> ```

### Linux (x64)
- **VST3**: Copy `KE-310 Organ.vst3` and/or `KE Rhythmbox.vst3` to `~/.vst3/`
- **Standalone**: Make `KE-310 Organ` / `KE Rhythmbox` executable (`chmod +x "KE-310 Organ" "KE Rhythmbox"`) and run them

---

## Build from Source / ソースからのビルド

Requirements: CMake >= 3.22, a C++20 compiler, Git, and internet access (to fetch JUCE 8.0.18-security and Catch2 v3.7.1 via `FetchContent`).

```bash
# Configure & Build (Release VST3 / AU / Standalone / Catch2 Tests for both plugins)
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel

# Run all 62 Catch2 DSP & Plugin unit tests
ctest --test-dir build --output-on-failure -V
```

*(On Linux, pass `-G Ninja` if using Ninja or `--parallel "$(nproc)"` with Unix Makefiles. On macOS, builds target Apple Silicon `arm64`; pass `--parallel "$(sysctl -n hw.logicalcpu)"` when using Unix Makefiles to avoid unbounded `make -j` jobs. For fast local ASan/UBSan DSP checks on Linux/macOS, run `cmake --preset dsp-asan && cmake --build --preset dsp-asan --parallel && ctest --preset dsp-asan`.)*

---

## Changelog / 更新履歴

See [CHANGELOG.md](CHANGELOG.md) for detailed release notes (Japanese & English).

---

## License & Disclaimer / ライセンス・免責事項

- **License**: Released under the **GNU Affero General Public License v3.0 (AGPLv3)** (see [LICENSE](LICENSE)). Pre-built binaries combine AGPLv3 code (this project and [JUCE 8.0.18-security](https://github.com/juce-framework/JUCE/tree/8.0.18-security)) with permissive third-party components, including the bundled Steinberg VST 3 SDK 3.8.0 (MIT License).
- **Third-Party Licenses & Notices**: See [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) and [LICENSES/Apache-2.0.txt](LICENSES/Apache-2.0.txt) for full license texts and attributions of JUCE 8.0.18-security and its bundled dependencies.
- **Corresponding Source**: Full source code for this repository is available at <https://github.com/yugen-tanaka/ke-310-organ> (matching release tags), and the exact JUCE 8.0.18-security source is available at <https://github.com/juce-framework/JUCE/tree/8.0.18-security>.
- **Trademarks**: VST is a trademark of Steinberg Media Technologies GmbH, registered in Europe and other countries.
- **Disclaimer**: *KE-310 Organ* and *KE Rhythmbox* are independent software modeling projects created by **Yuguen Organ (ゆうげんオルガン)**. They are not affiliated with, endorsed by, or sponsored by any hardware musical instrument manufacturer. All stop and rhythm names refer to traditional electronic organ terminology.
