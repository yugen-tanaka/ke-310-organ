# Changelog / 更新履歴

All notable changes to **KE-310 Organ** and **KE Rhythmbox** are documented in this file.

---

## [v0.2.0-alpha] — v2 オルガン音源・大規模アップデート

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
- ロータリードラムスピーカーは引き続き推定モデルです（今後の実機音響収録でさらに改善予定です）。

---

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
- The built-in rotary drum speaker remains an estimated model pending future acoustic measurements.

---

## Previous Releases / 過去のリリース

- **`v0.1.3-alpha`**: Upgraded JUCE to `8.0.18-security`, aligned licensing with AGPLv3 + bundled third-party notices, disabled ASIO in Standalone builds, and updated README clarifications.
- **`v0.1.2-alpha`**: Replaced the spring reverb with a measured physical 2-spring waveguide model, added rhythm `START/STOP` buttons and unified DAW sync gating, and fixed `STRING 16'` sustain and tab-switching clicks.
- **`v0.1.1-alpha`**: Added the standalone **KE Rhythmbox** plugin and integrated it into **KE-310 Organ**.
- **`v0.1.0-alpha`**: Initial public alpha release of **KE-310 Organ**.
