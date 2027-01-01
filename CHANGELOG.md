# Changelog / 更新履歴

All notable changes to **KE-310 Organ** and **KE Rhythmbox** are documented in this file.

---

## [v0.2.2-alpha] — CI Test Heap Buffer Overflow Fix & CI Improvements / CIテスト修正・CI基盤整備

### English

#### Fix
- Fixed a heap buffer overflow in `tests/test_ke310_ecb2_dsp.cpp` (Test #28: `ECB2 stays step-locked with RhythmboxEngine under shared HostTransportInfo`), where the seek check passed a block size of 512 samples to buffers allocated for 256 samples. This caused `v0.2.1-alpha` CI failures on Linux (`SIGABRT` / `Subprocess aborted`) and Windows (`0xc0000374` `STATUS_HEAP_CORRUPTION`).
- Dedicated 512-sample buffers are now allocated for the seek check.

#### CI & Platform Changes
- Added cross-platform pull request CI (`.github/workflows/ci.yml`) running Linux ASan/UBSan DSP tests, Linux x64, Windows x64 (MSVC), and macOS arm64 builds/tests on every PR to `main`.
- Dropped macOS Intel (`x86_64`) support; macOS releases now target Apple Silicon (`arm64`) only.
- Added `CMakePresets.json` (`release`, `dsp-release`, `dsp-asan`) and hardened CPU benchmark tests (`tests/test_ke310_dsp.cpp`) against transient CPU jitter and sanitizer instrumentation overhead.

#### Notes
- DSP and plugin behavior are unchanged from `v0.2.1-alpha`.
- Verified with all 62/62 Catch2 Release tests passing and ASan/UBSan DSP tests passing.

---

### 日本語

#### 修正内容
- `tests/test_ke310_ecb2_dsp.cpp` の Test #28（`ECB2 stays step-locked with RhythmboxEngine under shared HostTransportInfo`）にて、256サンプルで確保したバッファに対してシーク検証で512サンプルを書き込んでいたヒープバッファオーバーフローを修正しました。これが `v0.2.1-alpha` の GitHub Actions で Linux（`SIGABRT` / `Subprocess aborted`）および Windows（`0xc0000374` `STATUS_HEAP_CORRUPTION`）が失敗した原因です。
- シーク検証用に512サンプルの専用バッファを別途確保するように変更しました。

#### CI・対応環境の変更
- PR ごとに `Linux ASan/UBSan`（DSP テスト）、`Linux x64`、`Windows x64 (MSVC)`、`macOS arm64` を自動検証するクロスプラットフォーム CI（`.github/workflows/ci.yml`）を追加しました。
- macOS Intel（`x86_64`）のサポートを終了し、Apple Silicon（`arm64`）のみを対象としました。
- ローカル検証用の `CMakePresets.json`（`release` / `dsp-release` / `dsp-asan`）を追加し、`tests/test_ke310_dsp.cpp` の CPU ベンチマークテストを一時的な CPU 揺らぎおよびサニタイザ負荷に対して安定化しました。

#### 補足
- DSP およびプラグイン本体の挙動は `v0.2.1-alpha` から変更ありません。
- Release ビルドの Catch2 テスト全 62/62 PASS、および ASan/UBSan DSP テストの PASS を確認済みです。

---

## [v0.2.1-alpha] — Electro Chord Bass II, 2-Zone Split & Pedal Engine Upgrade / 自動伴奏 Electro Chord Bass II・2ゾーンスプリット・ペダル音源改良

### English

#### Overview
This release adds the built-in **Electro Chord Bass II** automatic accompaniment system, a new **2-Zone Split (`Lo/Up`)** MIDI mode for single-keyboard play (addressing #10), and a refined **Pedalboard** sound engine using an independent integer divider and measured RC bus switch transient.

#### 1. Electro Chord Bass II Automatic Accompaniment (`#10`)
- **`SINGLE` & `NORMAL` Keying Modes**:
  - **`SINGLE`** (one-finger chords on Lower manual: `C2–B2` Major / `C3–B3` Minor with leftmost-key priority, muting the Lower organ) with **`SINGLE-MEMO`** latch to keep the chord and auto-bass pattern playing until the next key/chord is pressed (disabled when `BREAK` is ON), plus the **`7th` Bar** upgrading Major → Dominant 7th and Minor → Minor 7th.
  - **`NORMAL`** (fingered chords across Lower `C2–C5`, layered with the Lower organ; memory disabled).
- **Chord Voices & Auto-Bass**:
  - Independent, layerable **`PIANO`** and **`BANJO`** chord voices with a dedicated **`ELECTRO-CHORD VOLUME`** knob (scales chord bus only).
  - **`1-5`** (alternating root/fifth) and **`PATTERN`** (style-matched bass patterns, prioritized over `1-5`) auto-bass driven through enabled Pedal tone levers (`BOURDON 16'`, `MAJOR FLUTE 8'`, `STRING BASS`), with smooth manual Pedal override.
- **Sustain & Rhythm Synchronization**:
  - **`ECB CONSTANT`** continuous ungated chord/bass hold mode.
  - Sample-locked phase synchronization with all 16 **KE Rhythmbox** patterns across `RHYTHM`, `BREAK`, `START/STOP`, `Host Tempo`, and `Host Sync`.
  - Routes through `Stationary Out` (and into `Rotor Out` when `ENSEMBLE` is ON).
- **Redesigned 3-Card Lower Console UI**:
  - Adds the dedicated **Electro Chord Bass II** panel with recessed button banks, `ELECTRO-CHORD VOLUME` knob, front-panel `7th` bar, and vintage curved logo.

#### 2. Single-Keyboard Workflow: 2-Zone Split & Assignable 7th Bar (`#10`)
- Added **`Split (2-Zone: Lo/Up)`** MIDI mode alongside `Multi-Channel` and `Split (3-Zone: Ped/Lo/Up)` so players with a single keyboard and no pedalboard can drive Lower / automatic accompaniment + bass with the left hand and Upper melody with the right hand.
- Added **`7th Bar` MIDI assignment** in **Settings (`RHYTHMBOX & ECB2 SETTINGS`)** supporting `Off`, `Pitch Bend` (`Any` / `Up` / `Down`), and `CC 1–119`.

#### 3. Pedalboard Engine Refinement
- Replaced the analog VCO approximation with the measured **independent integer divider** architecture, phase-locked across both manual foot pedal and ECB2 auto-bass.
- Replaced synthetic 6 kHz pedal onset click noise with the measured deterministic **RC bus switch step** transient for cleaner, more authentic low-end attacks.

#### 4. Verification & Notes
- Verified Release build with zero compiler warnings on project sources, **62/62 Catch2 tests passing**, and verified **Windows 11 Pro (MSVC / Developer Shell for VS)** build & Standalone app startup.
- Some unmeasured rhythm accompaniment patterns and the `ELECTRO-CHORD VOLUME` linear taper are currently provisional and will be refined as further measurements become available.
- The built-in rotary drum speaker remains an estimated model.

---

### 日本語

#### 概要
内蔵の自動伴奏システム **Electro Chord Bass II** を新たに実装し、単一鍵盤（ペダル鍵盤なし）で演奏しやすい **2ゾーンスプリット（`Lo/Up`）** モード（Issue #10 対応）および、実測に基づく **独立整数分周器＋決定論的 RC バススイッチ過渡応答** を採用したペダル音源エンジンへの改良を行いました。

#### 1. 自動伴奏システム Electro Chord Bass II（`#10`）
- **`SINGLE` / `NORMAL` の2つの演奏モード**:
  - **`SINGLE`**（下鍵盤の指1本演奏：`C2–B2` でメジャー、`C3–B3` でマイナー、左端キー優先、下鍵盤オルガン音はミュート）。**`SINGLE-MEMO`** を ON にすると、次のキー／コードを押すまでコード＆ベース伴奏パターンが維持されます（`BREAK` が ON のときは無効）。**`7th` バー** でメジャー→7th、マイナー→m7 へ切り替えられます。
  - **`NORMAL`**（下鍵盤 `C2–C5` で和音を押さえる演奏モード。下鍵盤オルガン音とレイヤー可能、メモリー無効）。
- **コード音色と自動ベース**:
  - レイヤー可能な **`PIANO`** / **`BANJO`** コード音色と、コードバス専用の **`ELECTRO-CHORD VOLUME`** ツマミを追加しました。
  - **`1-5`**（ルート／5度交互）および **`PATTERN`**（リズムに合わせたベースパターン、`1-5` より優先）の自動ベースは、有効なペダルトーンレバー（`BOURDON 16'` / `MAJOR FLUTE 8'` / `STRING BASS`）を通って発音し、ペダル手動演奏時には滑らかに手動側が優先されます。
- **持続モードとリズム完全同期**:
  - リズムの刻みに関わらずコード・ベースを連続持続させる **`ECB CONSTANT`** モードを搭載しました。
  - **KE Rhythmbox** 全16パターンとサンプル単位で位相同期し、`RHYTHM` / `BREAK` / `START/STOP` / `Host Tempo` / `Host Sync` のすべてで連動します。
  - 出力は `Stationary Out` 系統（`ENSEMBLE` ON 時は `Rotor Out` へ送出）に統合されています。
- **下部3カードUIへの刷新**:
  - 凹みベゼル付きボタンバンク、`ELECTRO-CHORD VOLUME` ツマミ、前面 `7th` バー、ヴィンテージ調カーブロゴを備えた **Electro Chord Bass II** パネルを追加しました。

#### 2. 単一鍵盤向けワークフロー：2ゾーンスプリットと 7th バー割り当て（`#10`）
- 従来の `Multi-Channel` / `Split (3-Zone: Ped/Lo/Up)` に加え、**`Split (2-Zone: Lo/Up)`** を追加しました。単一キーボード・ペダル鍵盤なしの環境でも、左手で自動伴奏＋ベース、右手で上鍵盤メロディを演奏できます。
- **設定画面（`RHYTHMBOX & ECB2 SETTINGS`）** に **`7th Bar` の MIDI 割り当て**（`Off` / `Pitch Bend` (`Any` / `Up` / `Down`) / `CC 1–119`）を追加しました。

#### 3. ペダル音源エンジンの改良
- 従来のアナログ VCO 近似を廃止し、実測で同定した **独立整数分周器** アーキテクチャへ移行しました（足鍵盤の手動演奏と ECB2 自動ベースで共通位相ロック）。
- ペダル発音時の合成 6 kHz クリックノイズを、実測された決定論的 **RC バススイッチステップ** 過渡応答に置き換え、より自然でクリーンなアタックへ改善しました。

#### 4. 検証状況・注意事項
- Release ビルドで自前ソースのコンパイル警告ゼロ、Catch2 テスト **62/62 PASS** を確認済みです。あわせて **Windows 11 Pro（Developer Shell for VS / MSVC）** でのビルド成功およびスタンドアロンアプリの起動も確認しました。
- 一部の未計測リズムの伴奏パターンおよび `ELECTRO-CHORD VOLUME` のリニアテーパーは暫定値であり、今後の計測・聴感確認に応じて更新予定です。
- 内蔵ロータリードラムスピーカーは引き続き推定モデルです。

---

## [v0.2.0-alpha] — v2 Organ Sound Engine Major Update / v2 オルガン音源・大規模アップデート

### English

#### Overview
This is a major update featuring the completely rebuilt **v2 organ sound engine**, re-identified from newly captured hardware line-out recordings. It delivers substantial improvements across **tone authenticity, playing feel, level balance between sections, knob ranges, and CPU efficiency**.

#### 1. Completely Rebuilt Organ Sound Engine (All 19 Voices)
- **Upper (10 voices) & Lower (6 voices) Redesigned**
  - Rebuilt with register-dependent filter banks, refined harmonic structure, and subtle analog crosstalk/bleed derived from hardware measurements.
  - Low-to-high register volume contours and multi-stop blending are significantly smoother and closer to the real instrument.
- **More Natural Keying Response & Click-Free Re-strikes**
  - Reworked multi-contact keying attack and release transients.
  - Eliminated unnatural digital click discontinuities when rapidly re-striking sounding notes or re-triggering keys during sustain.
- **Improved Pedalboard (3 Voices)**
  - Re-modeled `BOURDON 16'`, `MAJOR FLUTE 8'`, and `STRING BASS`.
  - Updated `PEDAL SUSTAIN` to a hardware-matched variable decay curve and eliminated click discontinuities during `STRING BASS` legato/retrigger playing.

#### 2. Hardware-Calibrated Knob Ranges & Level Balances
- **Balanced Levels Across Sections**
  - Calibrated relative loudness across Upper, Lower, Presets, Pedal (including `STRING BASS`), and the embedded rhythmbox.
  - Embedded **KE Rhythmbox now follows the organ `TOTAL VOLUME` knob** across both Main/Stationary and isolated `Rhythm Out` (Bus 3).
- **Authentic Volume Knob Floors**
  - Applied measured minimum gain floors for Lower, Pedal, Upper Preset, and Rhythm volume knobs to match hardware trim behavior.
- **Upper Preset Controls**
  - Expanded `REPEAT RATE` to the measured **3.6–10.1 Hz** range (restoring the slower lower half that was previously missing).
  - Applied an authentic audio A-taper response to `PERCUS. DECAY` (**52–239 ms**).
- **KE Rhythmbox `TEMPO` & `TONE` Upgrades**
  - Updated `TEMPO` to **64.8–301.9 BPM** with an analog RC beat-period taper (tooltip updated to match).
  - Replaced the symmetric boost/cut `TONE` filter with a hardware-modeled asymmetric cut-only passive tone circuit (Left rolls off highs, Center is flat, Right cuts lows).
- **Default Master Tuning**
  - Updated default pitch to the measured **A4 = 440.38 Hz** (still freely adjustable in Settings).

#### 3. Major Real-Time Performance Boost (2–5× Faster)
- Introduced bandlimited wavetable synthesis with precomputed note caches and block-level optimizations, making heavy multi-stop, chord, and glissando playing **2.0–5.0× faster** with far better stability at low buffer sizes.

#### 4. Compatibility Notes
- Existing DAW projects saved with `v0.1.x-alpha` may require minor level or knob adjustments due to the expanded `REPEAT RATE` / `Rhythm TEMPO` ranges and recalibrated balances.
- The built-in rotary drum speaker remains an estimated model.

---

### 日本語

#### 概要
新規に収録した実機ラインアウト音源をもとに、オルガン音源エンジンを **v2** として全面的に作り直した大規模アップデートです。**音色のリアルさ・弾いたときの自然なレスポンス・各パートの音量バランス・ツマミの操作感・CPU負荷の軽さ** のすべてが大きく改善されました。

#### 1. オルガン音源の全面刷新（Upper / Lower / Pedal 全19音色）
- **Upper（上鍵盤 10音色）・Lower（下鍵盤 6音色）を再設計**
  - 音域ごとの音色変化（音域別フィルタバンク）や倍音バランス、アナログ回路特有のほのかなクロストーク／ブリード（隣り合う音やオクターブのにじみ）を実機に合わせて再構築しました。
  - 低い音から高い音までの音量カーブが自然になり、複数の音色レバーを重ねたときの調和（混ざり方）も大きく向上しています。
- **鍵盤を押した瞬間・離した瞬間の心地よさを改善**
  - 実機の多列接点鍵盤ならではの立ち上がり・離鍵時のニュアンスを刷新しました。
  - 発音中の同じ鍵盤を素早く連打したときや、サスティン中に再打鍵したときに起きていた **不自然なクリックノイズ（プツッという音）を解消** しました。
- **ペダル（足鍵盤 3音色）の再現度向上**
  - `BOURDON 16'` / `MAJOR FLUTE 8'` / `STRING BASS` を再モデル化しました。
  - `PEDAL SUSTAIN` の可変減衰がより実機らしく滑らかになり、`STRING BASS` をレガートや連打で弾いたときのクリックノイズも解消しました。

#### 2. 実機どおりのツマミ操作感と音量バランス
- **パート間の音量バランスを実機基準で校正**
  - 上鍵盤・下鍵盤・プリセット・ペダル（`STRING BASS` を含む）・内蔵リズムボックスの音量バランスを整えました。
  - **内蔵リズムボックスが `TOTAL VOLUME` ツマミに連動** するようになりました（パラアウト `Rhythm Out` 出力時にも連動します）。
- **ボリュームツマミの下限（フロア）を再現**
  - 実機の設計に合わせ、Lower / Pedal / Upper Preset / Rhythm の各ボリュームツマミの最小位置での音量レンジを校正しました。
- **プリセット関連ツマミの改善**
  - `REPEAT RATE` の可変範囲を実機どおり **3.6–10.1 Hz** に拡張しました（これまで使えなかったゆっくりしたリピート領域が復活）。
  - `PERCUS. DECAY` に実機に近い自然なカーブ（オーディオテーパー、約 **52–239 ms**）を適用しました。
- **KE Rhythmbox の `TEMPO` と `TONE` を刷新**
  - `TEMPO` の範囲とカーブを実機測定値に合わせて **64.8–301.9 BPM**（アナログ発振器らしい回転カーブ）に更新し、ツールチップ表記も統一しました。
  - `TONE` を不要な持ち上げ（ブースト）のない実機パッシブ減衰型トーン回路へ刷新しました（左に回すと高音がまろやかに減衰、中央はフラット、右に回すと低音がすっきり減衰）。
- **マスターチューニングの初期値を更新**
  - デフォルトの基準ピッチを実機測定値の **A4 = 440.38 Hz** に更新しました（設定画面からいつでも自由に変更できます）。

#### 3. 動作が大幅に軽くなりました（CPU負荷の削減）
- 内部の音の計算方式（帯域制限ウェーブテーブル合成・事前計算キャッシュ）を最適化し、多くの音色レバーを重ねた演奏や和音・グリッサンド演奏での処理速度が **従来比 2.0〜5.0 倍高速化** しました。
- 小さなオーディオバッファサイズでも音切れしにくくなり、演奏時の安定性が向上しています。

#### 4. 既存プロジェクトとの互換性について
- `v0.1.x-alpha` で保存した DAW プロジェクトを `v0.2.0-alpha` で開く場合、`REPEAT RATE` や `Rhythm TEMPO` などの可変範囲変更・音量バランス校正により、音色バランスやツマミ位置の微調整が必要になることがあります。
- ロータリードラムスピーカーは引き続き推定モデルです。

---

## Previous Releases / 過去のリリース

- **`v0.1.3-alpha`**: Upgraded JUCE to `8.0.18-security`, aligned licensing with AGPLv3 + bundled third-party notices, disabled ASIO in Standalone builds, and updated README clarifications.
- **`v0.1.2-alpha`**: Replaced the spring reverb with a measured physical 2-spring waveguide model, added rhythm `START/STOP` buttons and unified DAW sync gating, and fixed `STRING 16'` sustain and tab-switching clicks.
- **`v0.1.1-alpha`**: Added the standalone **KE Rhythmbox** plugin and integrated it into **KE-310 Organ**.
- **`v0.1.0-alpha`**: Initial public alpha release of **KE-310 Organ**.
