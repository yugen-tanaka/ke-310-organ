// Pure C++20, JUCE-free, header-only, zero-allocation Electro Chord Bass II (ECB2) DSP engine.
// Implements KE-310 Manual P.11 hardware controls and behavior:
//   - SINGLE mode: C2..B2 (36..47) = Maj, C3..B3 (48..59) = Min (leftmost priority), Lower organ muted,
//                  SINGLE-MEMO active (disabled when BREAK is ON), 7th-bar hook upgrades Maj->7 / Min->m7.
//   - NORMAL mode: Lower C2..C5 (36..72) chord detection, Lower organ stays active (layered), memory disabled.
//   - Independent PIANO / BANJO chord buttons (layerable) & 1-5 / PATTERN bass buttons (PATTERN priority).
//   - ELECTRO-CHORD VOLUME scales chord bus only; auto-bass uses enabled Pedal tone levers (16' / 8' / String Bass).
//   - ECB CONSTANT sustains both chord and bass continuously; manual Pedal press overrides auto-bass
//     (resumes on release in AutoRhythm; stays suppressed in Constant until next Lower press).
// Zero heap allocations in any method (including prepare()).
#pragma once

#include "Biquad.hpp"
#include "ElectroChordParams.hpp"
#include "KE310V2Params.hpp"
#include "Oscillators.hpp"
#include "V2Components.hpp"
#include "rhythmbox/RhythmboxClock.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace ke310::dsp
{

inline constexpr int kEcbSingleFingerMinMidi = 36;    // Lower C2
inline constexpr int kEcbSingleFingerMajMaxMidi = 47; // Lower B2 (36..47 -> Major)
inline constexpr int kEcbSingleFingerMinMaxMidi = 59; // Lower B3 (48..59 -> Minor)

enum class EcbKeyingMode : int
{
    Off = 0,
    SingleFinger = 1,
    Normal = 2
};

enum class EcbChordMode : int
{
    AutoRhythm = 0, // Gated by rhythm pattern hits (sf)
    Constant = 1    // Continuous ungated hold (const)
};

enum class EcbChordVoice : int
{
    Off = 0,
    Piano = 1,
    Banjo = 2,
    PianoAndBanjo = 3
};

enum class EcbBassMode : int
{
    Off = 0,
    OneFive = 1,
    Pattern = 2
};

enum class EcbEnvelopeModel : int
{
    SaturatedRc = 0, // exp78 measured saturated-RC keyer gate (default)
    Exponential = 1  // exp76 baseline 1-pole attack + exponential decay
};

enum class EcbChordQuality : int
{
    Maj = 0,
    Min = 1,
    Dom7 = 2,
    Min7 = 3,
    Maj7 = 4,
    Dim = 5,
    Aug = 6
};

struct EcbChord
{
    int rootPc = 0;
    EcbChordQuality quality = EcbChordQuality::Maj;
    bool valid = false;

    bool operator==(const EcbChord&) const noexcept = default;
};

struct EcbVoicing
{
    std::array<int, 4> notes{};
    std::size_t count = 0;
};

struct ElectroChordState
{
    bool enabled = false;
    EcbKeyingMode keyingMode = EcbKeyingMode::SingleFinger;
    EcbChordMode chordMode = EcbChordMode::AutoRhythm;

    // Independent hardware panel buttons
    bool chordPiano = true;
    bool chordBanjo = false;
    bool bass15 = false;
    bool bassPattern = false;
    bool memory = false;
    bool breakActive = false;    // When true, disables SINGLE-MEMO per KE-310 Manual P.11
    bool seventhBarHeld = false; // Hook for future 7th bar: SINGLE mode upgrades Maj->7 / Min->m7

    // Synced from Pedal tone levers in KE310Engine (auto-bass sounds when any Pedal voice is ON)
    bool enableBassBourdon16 = false;
    bool enableBassMajorFlute8 = true;
    bool enableBassStringBass = false;
    bool rawCalibrationGain = true;

    // Lower manual detection zone for NORMAL mode: lowest 3 octaves (C2..C5, MIDI 36..72)
    int lowerDetectMinMidi = kLowerAccompMinMidi;
    int lowerDetectMaxMidi = kLowerAccompMaxMidi;

    std::size_t patternIndex = 4; // ROCK_1
    ke310::rhythmbox::ClockMode clockMode = ke310::rhythmbox::ClockMode::Internal;
    double bpm = 106.8;
    bool clockRunning = false;

    bool vintageTos = true;
    bool vintageBassDivider = true;
    double a4Hz = kElectroChordParams.tosA4Hz;

    // ELECTRO-CHORD VOLUME (scales chord bus only; Provisional linear taper, 1.0 preserves exp76/78 calibration)
    double chordVolume = 1.0;
    double chordGainDb = 0.0;
    double bassGainDb = 0.0;
    double phaseSeedOffset = 0.0;
    EcbEnvelopeModel envelopeModel = EcbEnvelopeModel::SaturatedRc;

    EcbChordVoice effectiveChordVoice() const noexcept
    {
        if (chordPiano && chordBanjo) return EcbChordVoice::PianoAndBanjo;
        if (chordPiano) return EcbChordVoice::Piano;
        if (chordBanjo) return EcbChordVoice::Banjo;
        return EcbChordVoice::Off;
    }

    EcbBassMode effectiveBassMode() const noexcept
    {
        // Manual / user rule: both 1-5 and PATTERN may be latched; PATTERN takes priority.
        if (bassPattern) return EcbBassMode::Pattern;
        if (bass15) return EcbBassMode::OneFive;
        return EcbBassMode::Off;
    }

    bool anyBassVoiceEnabled() const noexcept
    {
        return enableBassBourdon16 || enableBassMajorFlute8 || enableBassStringBass;
    }

    bool effectiveMemory() const noexcept
    {
        return memory && (keyingMode == EcbKeyingMode::SingleFinger) && !breakActive;
    }
};

inline double ecb2WrapTwoPi(double rad) noexcept
{
    constexpr double kTwoPi = 2.0 * std::numbers::pi;
    double w = rad - kTwoPi * std::floor(rad / kTwoPi);
    if (w >= kTwoPi)
    {
        w -= kTwoPi;
    }
    return w;
}

inline double ecb2WrapFourPi(double rad) noexcept
{
    constexpr double kFourPi = 4.0 * std::numbers::pi;
    double w = rad - kFourPi * std::floor(rad / kFourPi);
    if (w >= kFourPi)
    {
        w -= kFourPi;
    }
    return w;
}

inline EcbVoicing chordToMidiNotes(int rootPc,
                                   EcbChordQuality quality,
                                   int lowMidi = kEcbChordLowMidi,
                                   int highMidi = kEcbChordHighMidi) noexcept
{
    static constexpr std::array<std::array<int, 4>, 7> kIntervals = {{
        {{0, 4, 7, -1}},  // Maj
        {{0, 3, 7, -1}},  // Min
        {{0, 4, 7, 10}},  // Dom7
        {{0, 3, 7, 10}},  // Min7
        {{0, 4, 7, 11}},  // Maj7
        {{0, 3, 6, -1}},  // Dim
        {{0, 4, 8, -1}},  // Aug
    }};

    EcbVoicing out{};
    if (highMidi - lowMidi < 11)
    {
        return out;
    }
    const int rpc = ((rootPc % 12) + 12) % 12;
    const int lowPc = ((lowMidi % 12) + 12) % 12;
    const auto& ivs = kIntervals[static_cast<std::size_t>(quality)];

    std::array<bool, 12> seen{};
    for (int iv : ivs)
    {
        if (iv < 0)
        {
            continue;
        }
        const int pc = (rpc + iv) % 12;
        if (!seen[static_cast<std::size_t>(pc)])
        {
            seen[static_cast<std::size_t>(pc)] = true;
            const int n = lowMidi + (((pc - lowPc) + 12) % 12);
            if (out.count < out.notes.size())
            {
                out.notes[out.count++] = n;
            }
        }
    }

    for (std::size_t i = 1; i < out.count; ++i)
    {
        const int key = out.notes[i];
        std::size_t j = i;
        while (j > 0 && out.notes[j - 1] > key)
        {
            out.notes[j] = out.notes[j - 1];
            --j;
        }
        out.notes[j] = key;
    }
    return out;
}

inline int resolveBassDegree(int rootPc, EcbChordQuality quality, EcbBassDegree degree) noexcept
{
    if (degree == EcbBassDegree::Rest)
    {
        return -1;
    }
    int semi = static_cast<int>(degree);
    if (degree == EcbBassDegree::D3 &&
        (quality == EcbChordQuality::Min || quality == EcbChordQuality::Min7 || quality == EcbChordQuality::Dim))
    {
        semi = 3;
    }
    else if (degree == EcbBassDegree::D5 && quality == EcbChordQuality::Dim)
    {
        semi = 6;
    }
    else if (degree == EcbBassDegree::D5 && quality == EcbChordQuality::Aug)
    {
        semi = 8;
    }
    const int rpc = ((rootPc % 12) + 12) % 12;
    int midi = kEcbBassLowMidi + rpc + semi;
    while (midi > kEcbBassHighMidi)
    {
        midi -= 12;
    }
    while (midi < kEcbBassLowMidi)
    {
        midi += 12;
    }
    return midi;
}

// KE-310 Manual P.11 Single-Finger chord detection:
//   - Lowest (leftmost) held key in C2..B3 (MIDI 36..59) wins.
//   - C2..B2 (36..47) -> Major (or Dom7 when 7th bar held).
//   - C3..B3 (48..59) -> Minor (or Min7 when 7th bar held).
//   - Keys outside 36..59 are ignored.
inline EcbChord detectSingleFingerChord(const int* heldMidis,
                                        std::size_t count,
                                        bool seventhBarHeld = false) noexcept
{
    if (heldMidis == nullptr || count == 0)
    {
        return EcbChord{};
    }
    int lowest = 128;
    for (std::size_t i = 0; i < count; ++i)
    {
        const int m = heldMidis[i];
        if (m >= kEcbSingleFingerMinMidi && m <= kEcbSingleFingerMinMaxMidi && m < lowest)
        {
            lowest = m;
        }
    }
    if (lowest > kEcbSingleFingerMinMaxMidi)
    {
        return EcbChord{};
    }
    if (lowest <= kEcbSingleFingerMajMaxMidi)
    {
        return EcbChord{
            (lowest - kEcbSingleFingerMinMidi) % 12,
            seventhBarHeld ? EcbChordQuality::Dom7 : EcbChordQuality::Maj,
            true
        };
    }
    return EcbChord{
        (lowest - (kEcbSingleFingerMajMaxMidi + 1)) % 12,
        seventhBarHeld ? EcbChordQuality::Min7 : EcbChordQuality::Min,
        true
    };
}

// KE-310 NORMAL mode chord detection from pitch classes of held keys.
inline EcbChord detectFingeredChord(const int* heldMidis, std::size_t count) noexcept
{
    if (heldMidis == nullptr || count == 0)
    {
        return EcbChord{};
    }

    std::array<bool, 12> pcs{};
    int lowestMidi = heldMidis[0];
    std::size_t uniqueNotes = 0;
    bool sawDiffNote = false;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (heldMidis[i] < lowestMidi)
        {
            lowestMidi = heldMidis[i];
        }
        if (heldMidis[i] != heldMidis[0])
        {
            sawDiffNote = true;
        }
        const int pc = ((heldMidis[i] % 12) + 12) % 12;
        if (!pcs[static_cast<std::size_t>(pc)])
        {
            pcs[static_cast<std::size_t>(pc)] = true;
            ++uniqueNotes;
        }
    }
    const int bassPc = ((lowestMidi % 12) + 12) % 12;
    if (!sawDiffNote || uniqueNotes == 0)
    {
        return EcbChord{bassPc, EcbChordQuality::Maj, true};
    }

    static constexpr std::array<std::array<int, 4>, 7> kIntervals = {{
        {{0, 4, 7, -1}},
        {{0, 3, 7, -1}},
        {{0, 4, 7, 10}},
        {{0, 3, 7, 10}},
        {{0, 4, 7, 11}},
        {{0, 3, 6, -1}},
        {{0, 4, 8, -1}},
    }};

    double bestScore = -1.0;
    EcbChord best{};
    for (int rootPc = 0; rootPc < 12; ++rootPc)
    {
        for (int qIdx = 0; qIdx < 7; ++qIdx)
        {
            std::array<bool, 12> tpl{};
            for (int iv : kIntervals[static_cast<std::size_t>(qIdx)])
            {
                if (iv >= 0)
                {
                    tpl[static_cast<std::size_t>((rootPc + iv) % 12)] = true;
                }
            }
            int hit = 0;
            int extra = 0;
            int miss = 0;
            for (int pc = 0; pc < 12; ++pc)
            {
                const bool inP = pcs[static_cast<std::size_t>(pc)];
                const bool inT = tpl[static_cast<std::size_t>(pc)];
                if (inP && inT) { ++hit; }
                else if (inP && !inT) { ++extra; }
                else if (!inP && inT) { ++miss; }
            }
            double score = hit * 2.0 - extra * 1.2 - miss * 0.6;
            if (rootPc == bassPc)
            {
                score += 0.35;
            }
            if (score > bestScore)
            {
                bestScore = score;
                best = EcbChord{rootPc, static_cast<EcbChordQuality>(qIdx), true};
            }
        }
    }
    return best;
}

inline double ecb2TosChordFreqHz(int midiNote,
                                 double a4Hz = kElectroChordParams.tosA4Hz,
                                 bool vintageTos = true) noexcept
{
    const int pc = ((midiNote % 12) + 12) % 12;
    const int oct = ((midiNote - pc) / 12) - 1;
    if (!vintageTos)
    {
        return a4Hz * std::pow(2.0, static_cast<double>(midiNote - 69) / 12.0);
    }
    const double divA = static_cast<double>(kElectroChordParams.tosDividers[9]);
    const int rawDiv = kElectroChordParams.tosDividers[static_cast<std::size_t>(pc)];
    const double normDiv = (pc == 0 && rawDiv < 300) ? static_cast<double>(rawDiv * 2) : static_cast<double>(rawDiv);
    return a4Hz * (divA / normDiv) * std::pow(2.0, static_cast<double>(oct - 4));
}

inline double ecb2BassFreqHz(int midiNote,
                             double a4Hz = kElectroChordParams.tosA4Hz,
                             bool vintageDivider = true) noexcept
{
    if (!vintageDivider)
    {
        return a4Hz * std::pow(2.0, static_cast<double>(midiNote - 69) / 12.0);
    }
    const auto& bd = kElectroChordParams.bassDivider;
    if (midiNote >= 36 && midiNote <= 48)
    {
        return bd.clockFpHz / static_cast<double>(bd.dividersC2ToC3[static_cast<std::size_t>(midiNote - 36)]);
    }
    if (midiNote >= 49 && midiNote <= 59)
    {
        return (2.0 * bd.clockFpHz) / static_cast<double>(bd.dividersC2ToC3[static_cast<std::size_t>(midiNote - 48)]);
    }
    return 0.0;
}

class EcbSatRcGateEnv
{
public:
    void prepare(double sampleRate, const EcbSatRcGateSpec& spec, double fallbackBoostDb) noexcept
    {
        const double fs = std::max(8000.0, sampleRate);
        const double dt = 1.0 / fs;
        aAtk_ = std::exp(-dt / std::max(1e-4, spec.tauAMs * 1e-3));
        aDec_ = std::exp(-dt / std::max(1e-3, spec.tauDMs * 1e-3));
        kSat_ = std::max(spec.kSat, 1e-3);
        invTanhK_ = 1.0 / std::tanh(kSat_);
        const double boostDb = (spec.sfBoostDb > 0.0) ? spec.sfBoostDb : fallbackBoostDb;
        const double peakGain = std::pow(10.0, boostDb / 20.0);
        scale_ = peakGain / std::max(spec.envPeakNorm, 1e-6);
    }

    void reset() noexcept
    {
        uAtk_ = 0.0;
        uDec_ = 0.0;
        started_ = false;
    }

    void trigger() noexcept
    {
        uAtk_ = 0.0;
        uDec_ = 1.0;
        started_ = true;
    }

    double processSample() noexcept
    {
        if (!started_)
        {
            return 0.0;
        }
        uAtk_ = 1.0 + aAtk_ * (uAtk_ - 1.0);
        uDec_ *= aDec_;
        if (uDec_ < 1e-30)
        {
            uDec_ = 0.0;
        }
        return scale_ * uAtk_ * (std::tanh(kSat_ * uDec_) * invTanhK_);
    }

    bool isStarted() const noexcept { return started_; }

private:
    double aAtk_ = 0.0;
    double aDec_ = 0.0;
    double kSat_ = 1.0;
    double invTanhK_ = 1.0;
    double scale_ = 1.0;
    double uAtk_ = 0.0;
    double uDec_ = 0.0;
    bool started_ = false;
};

class EcbExpPercEnv
{
public:
    void prepare(double sampleRate, double attack10_90Ms, double tauDecayMs, double peakGain) noexcept
    {
        const double fs = std::max(8000.0, sampleRate);
        const double dt = 1.0 / fs;
        const double tauA = std::max(1e-4, (attack10_90Ms * 1e-3) / std::log(9.0));
        const double tauD = std::max(1e-3, tauDecayMs * 1e-3);
        aAtk_ = std::exp(-dt / tauA);
        aDec_ = std::exp(-dt / tauD);
        const double r = tauA / tauD;
        const double tPeak = tauA * std::log(1.0 + 1.0 / r);
        const double norm = (1.0 - std::exp(-tPeak / tauA)) * std::exp(-tPeak / tauD);
        scale_ = peakGain / std::max(norm, 1e-6);
    }

    void reset() noexcept
    {
        atk_ = 0.0;
        dec_ = 0.0;
        started_ = false;
    }

    void trigger() noexcept
    {
        atk_ = 0.0;
        dec_ = 1.0;
        started_ = true;
    }

    double processSample() noexcept
    {
        if (!started_)
        {
            return 0.0;
        }
        atk_ = 1.0 + aAtk_ * (atk_ - 1.0);
        dec_ *= aDec_;
        if (dec_ < 1e-30)
        {
            dec_ = 0.0;
        }
        return scale_ * atk_ * dec_;
    }

    bool isStarted() const noexcept { return started_; }

private:
    double aAtk_ = 0.0;
    double aDec_ = 0.0;
    double scale_ = 1.0;
    double atk_ = 0.0;
    double dec_ = 0.0;
    bool started_ = false;
};

class EcbBassSustainEnv
{
public:
    void prepare(double sampleRate, double tauAttackMs, double tauDecayMs) noexcept
    {
        const double fs = std::max(8000.0, sampleRate);
        const double dt = 1.0 / fs;
        aAtk_ = std::exp(-dt / std::max(1e-4, tauAttackMs * 1e-3));
        aDec_ = std::exp(-dt / std::max(1e-3, tauDecayMs * 1e-3));
    }

    void reset() noexcept
    {
        atk_ = 0.0;
        dec_ = 0.0;
        started_ = false;
    }

    void trigger() noexcept
    {
        atk_ = 0.0;
        dec_ = 1.0;
        started_ = true;
    }

    double processSample() noexcept
    {
        if (!started_)
        {
            return 0.0;
        }
        atk_ = 1.0 + aAtk_ * (atk_ - 1.0);
        dec_ *= aDec_;
        if (dec_ < 1e-30)
        {
            dec_ = 0.0;
        }
        return atk_ * dec_;
    }

    bool isStarted() const noexcept { return started_; }

private:
    double aAtk_ = 0.0;
    double aDec_ = 0.0;
    double atk_ = 0.0;
    double dec_ = 0.0;
    bool started_ = false;
};

class ElectroChordEngine
{
public:
    static constexpr int kMaxChunk = 128;

    void prepare(double sampleRate) noexcept
    {
        fs_ = std::max(8000.0, sampleRate);
        invFs_ = 1.0 / fs_;

        lastA4Hz_ = state_.a4Hz;
        lastVintageTos_ = state_.vintageTos;
        lastVintageBass_ = state_.vintageBassDivider;
        lastEnvModel_ = state_.envelopeModel;

        bassStringBass_.prepare(fs_);
        designChordFilters();
        designBassFilters();
        rebuildChordPitchTables();
        rebuildBassPitchTables();
        prepareEnvelopes();
        reset();
    }

    void reset() noexcept
    {
        heldLower_.fill(false);
        latchedChord_ = EcbChord{};
        seventhLatched_ = false;
        prevSeventhBarHeld_ = state_.seventhBarHeld;
        overrideChord_ = EcbChord{};
        hasOverrideChord_ = false;

        for (std::size_t i = 0; i < kEcbNumChordPitches; ++i)
        {
            chordPhaseRad_[i] = ecb2WrapTwoPi(
                state_.phaseSeedOffset + 0.61803398875 * static_cast<double>(kEcbChordLowMidi + static_cast<int>(i)));
        }
        satRcEnv_.reset();
        expEnv_.reset();
        constEnv_ = 0.0;
        lastEnvVoice_ = state_.effectiveChordVoice();

        pianoFilter_.reset();
        banjoFilter_.reset();

        bassActive_ = false;
        bassMidi_ = kEcbBassLowMidi;
        bassPhaseRad_ = 0.0;
        bassEnv_.reset();
        bassConstEnv_ = 0.0;
        bassConstWasOn_ = false;
        bassSuppressGain_ = 1.0;
        manualPedalHeld_ = false;
        bassSuppressedByPedal_ = false;
        bassBleedLp_.reset();
        bassToneFilter_.reset();
        bassBourdonFilter_.reset();
        bassStringBass_.reset();

        beatPos_ = 0.0;
        lastStepIndex_ = -1;
        wasRunning_ = false;
        hasExpectedPpq_ = false;
        expectedNextPpq_ = 0.0;
        lastPatternIndex_ = std::min(state_.patternIndex, kNumEcbPatterns - 1);
    }

    void restartSequencer() noexcept
    {
        wasRunning_ = false;
        hasExpectedPpq_ = false;
        beatPos_ = 0.0;
        lastStepIndex_ = -1;
    }

    double currentBeatPosition() const noexcept { return beatPos_; }
    bool isSequencerRunning() const noexcept { return wasRunning_; }

    void syncClockToBeatPosition(double beatPos) noexcept
    {
        const std::size_t patIdx = std::min(state_.patternIndex, kNumEcbPatterns - 1);
        beatPos_ = beatPos;
        wasRunning_ = true;
        hasExpectedPpq_ = false;
        lastPatternIndex_ = patIdx;
        lastStepIndex_ = computeInitialLastStepForPpq(beatPos_, kEcbPatterns[patIdx]);
    }

    void applyState(const ElectroChordState& newState) noexcept
    {
        const bool wasEnabled = state_.enabled;
        const bool rising7th = newState.seventhBarHeld && !prevSeventhBarHeld_;
        prevSeventhBarHeld_ = newState.seventhBarHeld;
        const bool tosChanged = (newState.a4Hz != lastA4Hz_) || (newState.vintageTos != lastVintageTos_);
        const bool bassPitchChanged = (newState.a4Hz != lastA4Hz_) || (newState.vintageBassDivider != lastVintageBass_);
        const bool envModelChanged = (newState.envelopeModel != lastEnvModel_);
        const EcbChordVoice newVoice = newState.effectiveChordVoice();
        const bool voiceChanged = (newVoice != lastEnvVoice_);
        const bool seedChanged = (std::abs(newState.phaseSeedOffset - state_.phaseSeedOffset) > 1e-12);
        const bool chordModeToAuto = (state_.chordMode == EcbChordMode::Constant && newState.chordMode == EcbChordMode::AutoRhythm);
        const bool detectChanged = (newState.keyingMode != state_.keyingMode)
                                || (newState.lowerDetectMinMidi != state_.lowerDetectMinMidi)
                                || (newState.lowerDetectMaxMidi != state_.lowerDetectMaxMidi)
                                || (newState.memory != state_.memory)
                                || (newState.breakActive != state_.breakActive);

        state_ = newState;
        state_.patternIndex = std::min(state_.patternIndex, kNumEcbPatterns - 1);

        if (!state_.enabled)
        {
            wasRunning_ = false;
            hasExpectedPpq_ = false;
            seventhLatched_ = false;
            if (wasEnabled)
            {
                // Clear frozen audio/envelope/filter tails while keeping heldLower_ & latchedChord_ for SINGLE-MEMO
                satRcEnv_.reset();
                expEnv_.reset();
                constEnv_ = 0.0;
                pianoFilter_.reset();
                banjoFilter_.reset();
                bassActive_ = false;
                bassEnv_.reset();
                bassConstEnv_ = 0.0;
                bassConstWasOn_ = false;
                bassStringBass_.reset();
                bassToneFilter_.reset();
                bassBourdonFilter_.reset();
                bassBleedLp_.reset();
            }
        }

        if (chordModeToAuto && !manualPedalHeld_)
        {
            bassSuppressedByPedal_ = false;
        }
        if (tosChanged)
        {
            lastA4Hz_ = state_.a4Hz;
            lastVintageTos_ = state_.vintageTos;
            rebuildChordPitchTables();
        }
        if (bassPitchChanged)
        {
            lastA4Hz_ = state_.a4Hz;
            lastVintageBass_ = state_.vintageBassDivider;
            rebuildBassPitchTables();
        }
        if (envModelChanged)
        {
            lastEnvModel_ = state_.envelopeModel;
            designChordFilters();
        }
        if (envModelChanged || voiceChanged)
        {
            prepareEnvelopes();
        }
        if (seedChanged)
        {
            for (std::size_t i = 0; i < kEcbNumChordPitches; ++i)
            {
                chordPhaseRad_[i] = ecb2WrapTwoPi(
                    state_.phaseSeedOffset + 0.61803398875 * static_cast<double>(kEcbChordLowMidi + static_cast<int>(i)));
            }
        }
        if (detectChanged)
        {
            updateDetectedChord();
        }
        if (!state_.enabled || state_.keyingMode != EcbKeyingMode::SingleFinger)
        {
            seventhLatched_ = false;
        }
        else if (rising7th && latchedChord_.valid)
        {
            // Toggle 7th on/off immediately on the current chord (works while held or memorized)
            seventhLatched_ = !seventhLatched_;
            if (seventhLatched_)
            {
                applySeventhUpgrade(latchedChord_);
            }
            else
            {
                removeSeventhFromChord(latchedChord_);
            }
        }
    }

    void setManualPedalHeld(bool held) noexcept
    {
        if (held)
        {
            manualPedalHeld_ = true;
            bassSuppressedByPedal_ = true;
        }
        else
        {
            manualPedalHeld_ = false;
            if (state_.chordMode == EcbChordMode::AutoRhythm)
            {
                bassSuppressedByPedal_ = false;
            }
            // In ECB CONSTANT mode, keep auto-bass suppressed until next in-range Lower key press
        }
    }

    bool isBassSuppressedByPedal() const noexcept { return bassSuppressedByPedal_; }

    void noteOnLower(int midiNote) noexcept
    {
        if (midiNote < 0 || midiNote >= 128)
        {
            return;
        }
        heldLower_[static_cast<std::size_t>(midiNote)] = true;
        if (state_.keyingMode == EcbKeyingMode::SingleFinger && isMidiInActiveDetectRange(midiNote))
        {
            // Next chord clears previous 7th latch unless the 7th bar is still physically held
            seventhLatched_ = state_.seventhBarHeld;
        }
        if (isMidiInActiveDetectRange(midiNote) && !manualPedalHeld_)
        {
            bassSuppressedByPedal_ = false;
        }
        updateDetectedChord();
    }

    void noteOffLower(int midiNote) noexcept
    {
        if (midiNote < 0 || midiNote >= 128)
        {
            return;
        }
        heldLower_[static_cast<std::size_t>(midiNote)] = false;
        updateDetectedChord();
    }

    void clearLowerNotes() noexcept
    {
        heldLower_.fill(false);
        seventhLatched_ = false;
        updateDetectedChord();
    }

    bool hasHeldLowerNoteInRange(int minMidi, int maxMidi) const noexcept
    {
        const int lo = std::clamp(minMidi, 0, 127);
        const int hi = std::clamp(maxMidi, lo, 127);
        for (int m = lo; m <= hi; ++m)
        {
            if (heldLower_[static_cast<std::size_t>(m)])
            {
                return true;
            }
        }
        return false;
    }

    void setChordOverride(EcbChord chord) noexcept
    {
        overrideChord_ = chord;
        hasOverrideChord_ = chord.valid;
    }

    void clearChordOverride() noexcept
    {
        overrideChord_ = EcbChord{};
        hasOverrideChord_ = false;
    }

    void triggerChordHit() noexcept
    {
        if (state_.effectiveChordVoice() == EcbChordVoice::Off)
        {
            return;
        }
        if (state_.envelopeModel == EcbEnvelopeModel::SaturatedRc)
        {
            satRcEnv_.trigger();
        }
        else
        {
            expEnv_.trigger();
        }
    }

    void triggerBassNote(int midiNote) noexcept
    {
        if (midiNote < kEcbBassLowMidi || midiNote > kEcbBassHighMidi)
        {
            return;
        }
        bassMidi_ = midiNote;
        bassActive_ = true;
        bassEnv_.trigger();
        if (state_.enableBassStringBass)
        {
            const std::size_t bi = static_cast<std::size_t>(midiNote - kEcbBassLowMidi);
            bassStringBass_.triggerOn(midiNote, bassFreqsHz_[bi], bassPhaseRad_);
        }
    }

    void processDirect(int numSamples, double* chordOut, double* bassOut) noexcept
    {
        if (numSamples <= 0)
        {
            return;
        }
        const EcbChord activeChord = currentChord();
        renderChunk(numSamples, chordOut, bassOut, activeChord);
    }

    void processBlock(int numSamples,
                      double* chordOut,
                      double* bassOut,
                      const ke310::rhythmbox::HostTransportInfo& host = {}) noexcept
    {
        if (numSamples <= 0)
        {
            return;
        }

        const bool hostHasBpm = host.hasBpm && host.bpm >= 10.0;
        const bool useHostClock = (state_.clockMode == ke310::rhythmbox::ClockMode::HostSync) && host.hasTransport;

        bool isRunning = false;
        double effectiveBpm = state_.bpm;
        bool useHostPpq = false;

        if (useHostClock)
        {
            isRunning = state_.enabled && state_.clockRunning && host.isPlaying;
            effectiveBpm = std::max(10.0, hostHasBpm ? host.bpm : state_.bpm);
            useHostPpq = host.hasPpqPosition;
        }
        else if (state_.clockMode == ke310::rhythmbox::ClockMode::TempoSync)
        {
            isRunning = state_.enabled && state_.clockRunning;
            effectiveBpm = std::max(10.0, hostHasBpm ? host.bpm : state_.bpm);
        }
        else
        {
            isRunning = state_.enabled && state_.clockRunning;
            effectiveBpm = std::max(10.0, state_.bpm);
        }

        const std::size_t patIdx = std::min(state_.patternIndex, kNumEcbPatterns - 1);
        const EcbPatternSpec& pat = kEcbPatterns[patIdx];
        const EcbChord activeChord = currentChord();
        const EcbChordVoice effVoice = state_.effectiveChordVoice();
        const EcbBassMode effBass = state_.effectiveBassMode();

        if (!isRunning)
        {
            wasRunning_ = false;
            hasExpectedPpq_ = false;
            if (state_.enabled)
            {
                renderChunk(numSamples, chordOut, bassOut, activeChord);
            }
            else
            {
                if (chordOut != nullptr) { std::fill_n(chordOut, numSamples, 0.0); }
                if (bassOut != nullptr) { std::fill_n(bassOut, numSamples, 0.0); }
            }
            return;
        }

        if (useHostPpq)
        {
            const bool needResync = !wasRunning_ || !hasExpectedPpq_
                                 || std::abs(host.ppqPosition - expectedNextPpq_) > 0.05
                                 || (patIdx != lastPatternIndex_);
            if (needResync)
            {
                beatPos_ = host.ppqPosition;
                lastStepIndex_ = computeInitialLastStepForPpq(beatPos_, pat);
            }
        }
        else
        {
            if (!wasRunning_)
            {
                beatPos_ = 0.0;
                lastStepIndex_ = -1;
            }
            else if (patIdx != lastPatternIndex_)
            {
                lastStepIndex_ = computeInitialLastStepForPpq(beatPos_, pat);
            }
        }
        lastPatternIndex_ = patIdx;

        const double beatsPerSample = effectiveBpm / (60.0 * fs_);
        const double stepsPerBeat = static_cast<double>(pat.stepsPerBar) / static_cast<double>(pat.beatsPerBar);

        int pos = 0;
        while (pos < numSamples)
        {
            const int rem = numSamples - pos;

            if (beatPos_ >= -1e-9)
            {
                const std::int64_t stepIdxAbs = static_cast<std::int64_t>(std::floor(beatPos_ * stepsPerBeat + 1e-9));
                if (stepIdxAbs > lastStepIndex_)
                {
                    lastStepIndex_ = stepIdxAbs;
                    const int stepMod = positiveMod(stepIdxAbs, pat.totalSteps);
                    if (activeChord.valid && state_.chordMode == EcbChordMode::AutoRhythm)
                    {
                        if (effVoice != EcbChordVoice::Off
                            && ((pat.chordMask >> static_cast<unsigned>(stepMod)) & 1ULL) != 0ULL)
                        {
                            triggerChordHit();
                        }
                        if (effBass != EcbBassMode::Off
                            && state_.anyBassVoiceEnabled()
                            && !bassSuppressedByPedal_)
                        {
                            const EcbBassDegree deg = (effBass == EcbBassMode::OneFive)
                                ? pat.bass15Degrees[static_cast<std::size_t>(stepMod)]
                                : pat.bassPatternDegrees[static_cast<std::size_t>(stepMod)];
                            const int midi = resolveBassDegree(activeChord.rootPc, activeChord.quality, deg);
                            if (midi >= 0)
                            {
                                triggerBassNote(midi);
                            }
                        }
                    }
                }
            }

            const double curStepFloat = beatPos_ * stepsPerBeat + 1e-9;
            const double nextStepInt = std::floor(curStepFloat) + 1.0;
            const int samplesToNext = static_cast<int>(
                std::ceil((nextStepInt / stepsPerBeat - beatPos_) / beatsPerSample - 1e-6));
            const int chunk = std::min({kMaxChunk, rem, std::max(1, samplesToNext)});

            double* cPtr = (chordOut != nullptr) ? (chordOut + pos) : nullptr;
            double* bPtr = (bassOut != nullptr) ? (bassOut + pos) : nullptr;
            renderChunk(chunk, cPtr, bPtr, activeChord);

            beatPos_ += static_cast<double>(chunk) * beatsPerSample;
            pos += chunk;
        }

        wasRunning_ = true;
        if (useHostPpq)
        {
            expectedNextPpq_ = beatPos_;
            hasExpectedPpq_ = true;
        }
        else
        {
            hasExpectedPpq_ = false;
        }
    }

    double maxPoleRadius() const noexcept
    {
        double r = pianoFilter_.maxPoleRadius();
        r = std::max(r, banjoFilter_.maxPoleRadius());
        r = std::max(r, bassToneFilter_.maxPoleRadius());
        r = std::max(r, bassBourdonFilter_.maxPoleRadius());
        r = std::max(r, bassStringBass_.maxPoleRadius());
        if (kElectroChordParams.bassVoice.bleed16Active)
        {
            r = std::max(r, bassBleedLp_.maxPoleRadius());
        }
        return r;
    }

    // Read-only accessors for white-box testing & telemetry
    const ElectroChordState& state() const noexcept { return state_; }
    EcbChord currentChord() const noexcept { return hasOverrideChord_ ? overrideChord_ : latchedChord_; }
    bool isSeventhActive() const noexcept
    {
        return state_.enabled
            && state_.keyingMode == EcbKeyingMode::SingleFinger
            && seventhLatched_;
    }
    double sampleRate() const noexcept { return fs_; }
    const BiquadCascade<kMaxFilterSections>& pianoFilter() const noexcept { return pianoFilter_; }
    const BiquadCascade<kMaxFilterSections>& banjoFilter() const noexcept { return banjoFilter_; }
    const BiquadCascade<kMaxFilterSections>& bassToneFilter() const noexcept { return bassToneFilter_; }
    const BiquadCascade<kMaxFilterSections>& bassBourdonFilter() const noexcept { return bassBourdonFilter_; }
    const BiquadCascade<1>& bassBleedLp() const noexcept { return bassBleedLp_; }
    double chordFreqHz(int midi) const noexcept
    {
        if (midi < kEcbChordLowMidi || midi > kEcbChordHighMidi)
        {
            return 0.0;
        }
        return chordFreqsHz_[static_cast<std::size_t>(midi - kEcbChordLowMidi)];
    }
    double bassFreqHz(int midi) const noexcept
    {
        if (midi < kEcbBassLowMidi || midi > kEcbBassHighMidi)
        {
            return 0.0;
        }
        return bassFreqsHz_[static_cast<std::size_t>(midi - kEcbBassLowMidi)];
    }

private:
    static int positiveMod(std::int64_t val, int mod) noexcept
    {
        const std::int64_t r = val % static_cast<std::int64_t>(mod);
        return static_cast<int>(r < 0 ? (r + mod) : r);
    }

    static std::int64_t computeInitialLastStepForPpq(double ppq, const EcbPatternSpec& pat) noexcept
    {
        if (ppq < -1e-9)
        {
            return -1;
        }
        const double stepsPerBeat = static_cast<double>(pat.stepsPerBar) / static_cast<double>(pat.beatsPerBar);
        const double stepFloat = ppq * stepsPerBeat + 1e-9;
        const double stepFloor = std::floor(stepFloat);
        const double frac = stepFloat - stepFloor;
        const std::int64_t floorIdx = static_cast<std::int64_t>(stepFloor);
        return (frac < 0.02) ? (floorIdx - 1) : floorIdx;
    }

    bool isMidiInActiveDetectRange(int midiNote) const noexcept
    {
        if (state_.keyingMode == EcbKeyingMode::SingleFinger)
        {
            return midiNote >= kEcbSingleFingerMinMidi && midiNote <= kEcbSingleFingerMinMaxMidi;
        }
        if (state_.keyingMode == EcbKeyingMode::Normal)
        {
            const int lo = std::clamp(state_.lowerDetectMinMidi, 0, 127);
            const int hi = std::clamp(state_.lowerDetectMaxMidi, lo, 127);
            return midiNote >= lo && midiNote <= hi;
        }
        return false;
    }

    void designChordFilters() noexcept
    {
        const auto& p = kElectroChordParams;
        const double fCorr = (state_.envelopeModel == EcbEnvelopeModel::Exponential) ? 0.0 : p.fourierRmsCorrectionDb;
        pianoFilter_.designMatched48k(p.piano.sections, p.piano.numSections, p.piano.gainDb + fCorr, fs_);
        banjoFilter_.designMatched48k(p.banjo.sections, p.banjo.numSections, p.banjo.gainDb + fCorr, fs_);
    }

    void designBassFilters() noexcept
    {
        const auto& bv = kElectroChordParams.bassVoice;
        const auto& bd = kElectroChordParams.bassDivider;
        bassToneFilter_.designMatched48k(bv.sections, bv.numSections, bv.gainDb + bd.peakDiffVsPedalDb, fs_);
        bassBourdonFilter_.designMatched48k(kPedalBourdon16V2.sections, kPedalBourdon16V2.numSections,
                                            kPedalBourdon16V2.gainDb + bd.peakDiffVsPedalDb, fs_);
        if (bv.bleed16Active && bv.bleed16LpfFcHz > 5.0 && bv.bleed16LpfFcHz < 0.47 * fs_)
        {
            const FilterSectionSpec lp1{FilterType::LP1, bv.bleed16LpfFcHz, 0.70710678, 0.0};
            bassBleedLp_.designMatched48k(&lp1, 1u, 0.0, fs_);
        }
    }

    void rebuildChordPitchTables() noexcept
    {
        constexpr double kTwoPi = 2.0 * std::numbers::pi;
        const double nyq = 0.48 * fs_;
        for (std::size_t i = 0; i < kEcbNumChordPitches; ++i)
        {
            const int midi = kEcbChordLowMidi + static_cast<int>(i);
            const double f0 = ecb2TosChordFreqHz(midi, state_.a4Hz, state_.vintageTos);
            chordFreqsHz_[i] = f0;
            chordPhaseIncRad_[i] = kTwoPi * f0 * invFs_;
            chordMaxH_[i] = std::clamp(static_cast<int>(std::floor(nyq / std::max(f0, 1.0))), 1, 127);
        }
    }

    void rebuildBassPitchTables() noexcept
    {
        constexpr double kTwoPi = 2.0 * std::numbers::pi;
        const auto& bv = kElectroChordParams.bassVoice;
        const double nyqChord = 0.48 * fs_;
        const double nyqBleed = 0.46 * fs_;
        for (std::size_t i = 0; i < kEcbNumBassPitches; ++i)
        {
            const int midi = kEcbBassLowMidi + static_cast<int>(i);
            const double f0 = ecb2BassFreqHz(midi, state_.a4Hz, state_.vintageBassDivider);
            bassFreqsHz_[i] = f0;
            bassPhaseIncRad_[i] = kTwoPi * f0 * invFs_;
            bassTables_[i].prepare(f0, bv.weights.data(), bv.numWeights, 0.0, bv.timeSkewUs, fs_, nyqChord);
            bassBourdonTables_[i].prepare(0.5 * f0, kPedalBourdon16V2.weights.data(), kPedalBourdon16V2.numWeights,
                                          0.0, kPedalBourdon16V2.timeSkewUs, fs_, nyqChord);
            const double f16 = 0.5 * f0;
            bassBleedMaxK_[i] = (f16 < nyqBleed && f16 > 0.0)
                ? std::min(63, static_cast<int>(std::floor(nyqBleed / f16)))
                : 0;
        }
    }

    void prepareEnvelopes() noexcept
    {
        const auto& p = kElectroChordParams;
        const EcbChordVoice v = state_.effectiveChordVoice();
        double tauD = p.piano.tauDecayMs;
        double fallbackBoostDb = -p.piano.constMinusSfPeakDb;
        const EcbSatRcGateSpec* satSpec = &p.satRcPiano;

        if (v == EcbChordVoice::Banjo)
        {
            tauD = p.banjo.tauDecayMs;
            fallbackBoostDb = -p.banjo.constMinusSfPeakDb;
            satSpec = &p.satRcBanjo;
        }
        else if (v == EcbChordVoice::PianoAndBanjo)
        {
            tauD = p.pianoBanjoTauDecayMs;
            fallbackBoostDb = -p.pianoBanjoConstMinusSfPeakDb;
            satSpec = &p.satRcPianoBanjo;
        }

        satRcEnv_.prepare(fs_, *satSpec, fallbackBoostDb);
        expEnv_.prepare(fs_, p.sharedAttack10_90Ms, tauD, std::pow(10.0, fallbackBoostDb / 20.0));
        bassEnv_.prepare(fs_, p.bassVoice.tauAttackMs, p.bassDivider.sustainTauMs);

        const int nFi = std::max(1, static_cast<int>(0.005 * fs_));
        constRampStep_ = (nFi > 1) ? (1.0 / static_cast<double>(nFi - 1)) : 1.0;

        lastEnvVoice_ = v;
    }

    static void applySeventhUpgrade(EcbChord& chord) noexcept
    {
        if (!chord.valid)
        {
            return;
        }
        if (chord.quality == EcbChordQuality::Maj)
        {
            chord.quality = EcbChordQuality::Dom7;
        }
        else if (chord.quality == EcbChordQuality::Min)
        {
            chord.quality = EcbChordQuality::Min7;
        }
    }

    static void removeSeventhFromChord(EcbChord& chord) noexcept
    {
        if (!chord.valid)
        {
            return;
        }
        if (chord.quality == EcbChordQuality::Dom7)
        {
            chord.quality = EcbChordQuality::Maj;
        }
        else if (chord.quality == EcbChordQuality::Min7)
        {
            chord.quality = EcbChordQuality::Min;
        }
    }

    void updateDetectedChord() noexcept
    {
        if (state_.keyingMode == EcbKeyingMode::Off)
        {
            latchedChord_ = EcbChord{};
            seventhLatched_ = false;
            return;
        }

        const int lo = (state_.keyingMode == EcbKeyingMode::SingleFinger)
            ? kEcbSingleFingerMinMidi
            : std::clamp(state_.lowerDetectMinMidi, 0, 127);
        const int hi = (state_.keyingMode == EcbKeyingMode::SingleFinger)
            ? kEcbSingleFingerMinMaxMidi
            : std::clamp(state_.lowerDetectMaxMidi, lo, 127);

        std::array<int, 128> held{};
        std::size_t nHeld = 0;
        for (int m = lo; m <= hi; ++m)
        {
            if (heldLower_[static_cast<std::size_t>(m)])
            {
                held[nHeld++] = m;
            }
        }

        if (nHeld == 0)
        {
            if (!state_.effectiveMemory())
            {
                latchedChord_ = EcbChord{};
                seventhLatched_ = false;
            }
            else if (state_.keyingMode == EcbKeyingMode::SingleFinger && latchedChord_.valid)
            {
                if (seventhLatched_)
                {
                    applySeventhUpgrade(latchedChord_);
                }
                else
                {
                    removeSeventhFromChord(latchedChord_);
                }
            }
            return;
        }

        if (state_.keyingMode == EcbKeyingMode::SingleFinger)
        {
            latchedChord_ = detectSingleFingerChord(held.data(), nHeld, seventhLatched_);
        }
        else
        {
            seventhLatched_ = false;
            latchedChord_ = detectFingeredChord(held.data(), nHeld);
        }
    }

    static double evalOddSquare(double phi, int maxH) noexcept
    {
        constexpr double c4p = 4.0 / std::numbers::pi;
        const double s1 = std::sin(phi);
        const double twoC2 = 2.0 * std::cos(2.0 * phi);
        double sPrev = -s1;
        double sCurr = s1;
        double acc = 0.0;
        for (int h = 1; h <= maxH; h += 2)
        {
            acc += (c4p / static_cast<double>(h)) * sCurr;
            const double sNext = twoC2 * sCurr - sPrev;
            sPrev = sCurr;
            sCurr = sNext;
        }
        return acc;
    }

    void renderChunk(int n, double* chordOut, double* bassOut, const EcbChord& activeChord) noexcept
    {
        const auto& p = kElectroChordParams;
        const auto& bv = p.bassVoice;
        const auto& bd = p.bassDivider;
        const EcbChordVoice effVoice = state_.effectiveChordVoice();
        const EcbBassMode effBass = state_.effectiveBassMode();

        const double chordUserGain = std::clamp(state_.chordVolume, 0.0, 1.0)
                                   * ((state_.chordGainDb == 0.0) ? 1.0 : std::pow(10.0, state_.chordGainDb / 20.0));
        const double bassUserGain = (state_.bassGainDb == 0.0) ? 1.0 : std::pow(10.0, state_.bassGainDb / 20.0);
        const double sbScale = std::pow(10.0, bd.peakDiffVsPedalDb / 20.0)
                             * (state_.rawCalibrationGain ? 1.0 : kVolumeBalanceParams.pedalStringBassRuntimeTrimLin);

        const double bleedAmp = (4.0 / std::numbers::pi) * std::pow(10.0, bv.bleed16GainRelH1Db / 20.0);
        const bool bleedActive = bv.bleed16Active && (bv.bleed16GainRelH1Db > -95.0);
        const bool hasBleedLp = bleedActive && (bv.bleed16LpfFcHz > 5.0 && bv.bleed16LpfFcHz < 0.47 * fs_);

        EcbVoicing voicing{};
        if (activeChord.valid && effVoice != EcbChordVoice::Off)
        {
            voicing = chordToMidiNotes(activeChord.rootPc, activeChord.quality);
        }

        const bool anyBassLever = state_.anyBassVoiceEnabled();
        const bool constBassWantOn = (state_.chordMode == EcbChordMode::Constant)
                                  && activeChord.valid
                                  && (effBass != EcbBassMode::Off)
                                  && anyBassLever
                                  && !bassSuppressedByPedal_;
        if (state_.chordMode == EcbChordMode::Constant)
        {
            if (constBassWantOn)
            {
                const int targetMidi = kEcbBassLowMidi + ((activeChord.rootPc % 12) + 12) % 12;
                if (!bassActive_ || bassMidi_ != targetMidi || !bassConstWasOn_)
                {
                    bassMidi_ = targetMidi;
                    bassActive_ = true;
                    if (state_.enableBassStringBass)
                    {
                        const std::size_t bi = static_cast<std::size_t>(targetMidi - kEcbBassLowMidi);
                        bassStringBass_.triggerOn(targetMidi, bassFreqsHz_[bi], bassPhaseRad_);
                    }
                }
                bassConstWasOn_ = true;
            }
            else
            {
                bassConstWasOn_ = false;
            }
        }
        else
        {
            bassConstWasOn_ = false;
            bassConstEnv_ = 0.0;
        }

        const bool runChord = (chordOut != nullptr) && (effVoice != EcbChordVoice::Off);
        const bool runBass = (bassOut != nullptr) && (effBass != EcbBassMode::Off) && anyBassLever && bassActive_;

        constexpr double kTwoPi = 2.0 * std::numbers::pi;
        constexpr double kFourPi = 4.0 * std::numbers::pi;

        for (int i = 0; i < n; ++i)
        {
            // Advance all 12 chord TOS phases continuously (free-running divider)
            double rawChord = 0.0;
            if (runChord && voicing.count > 0)
            {
                for (std::size_t k = 0; k < voicing.count; ++k)
                {
                    const int m = voicing.notes[k];
                    if (m >= kEcbChordLowMidi && m <= kEcbChordHighMidi)
                    {
                        const std::size_t pi = static_cast<std::size_t>(m - kEcbChordLowMidi);
                        rawChord += evalOddSquare(chordPhaseRad_[pi], chordMaxH_[pi]);
                    }
                }
            }
            for (std::size_t pi = 0; pi < kEcbNumChordPitches; ++pi)
            {
                double ph = chordPhaseRad_[pi] + chordPhaseIncRad_[pi];
                if (ph >= kTwoPi)
                {
                    ph -= kTwoPi;
                }
                chordPhaseRad_[pi] = ph;
            }

            if (chordOut != nullptr)
            {
                if (runChord)
                {
                    double env = 0.0;
                    if (state_.chordMode == EcbChordMode::Constant)
                    {
                        env = constEnv_;
                        if (activeChord.valid)
                        {
                            constEnv_ = std::min(1.0, constEnv_ + constRampStep_);
                        }
                        else
                        {
                            constEnv_ = std::max(0.0, constEnv_ - constRampStep_);
                        }
                    }
                    else
                    {
                        env = (state_.envelopeModel == EcbEnvelopeModel::SaturatedRc)
                            ? satRcEnv_.processSample()
                            : expEnv_.processSample();
                    }

                    const double gated = rawChord * env;
                    double yC = 0.0;
                    if (effVoice == EcbChordVoice::Piano)
                    {
                        yC = pianoFilter_.processSample(gated);
                    }
                    else if (effVoice == EcbChordVoice::Banjo)
                    {
                        yC = banjoFilter_.processSample(gated);
                    }
                    else if (effVoice == EcbChordVoice::PianoAndBanjo)
                    {
                        const double yp = pianoFilter_.processSample(gated);
                        const double yb = banjoFilter_.processSample(gated);
                        yC = p.parallelGPiano * yp + p.parallelGBanjo * yb;
                    }
                    chordOut[i] = yC * chordUserGain;
                }
                else
                {
                    chordOut[i] = 0.0;
                }
            }

            if (bassOut != nullptr)
            {
                if (runBass)
                {
                    const std::size_t bi = static_cast<std::size_t>(bassMidi_ - kEcbBassLowMidi);
                    double envB = 0.0;
                    if (state_.chordMode == EcbChordMode::Constant)
                    {
                        envB = bassConstEnv_;
                        bassConstEnv_ = constBassWantOn
                            ? std::min(1.0, bassConstEnv_ + constRampStep_)
                            : std::max(0.0, bassConstEnv_ - constRampStep_);
                    }
                    else
                    {
                        const double targetSup = bassSuppressedByPedal_ ? 0.0 : 1.0;
                        if (targetSup > bassSuppressGain_)
                        {
                            bassSuppressGain_ = std::min(1.0, bassSuppressGain_ + constRampStep_);
                        }
                        else if (targetSup < bassSuppressGain_)
                        {
                            bassSuppressGain_ = std::max(0.0, bassSuppressGain_ - constRampStep_);
                        }
                        envB = bassEnv_.processSample() * bassSuppressGain_;
                    }

                    double yB = 0.0;
                    if (state_.enableBassMajorFlute8)
                    {
                        double rawF = bassTables_[bi].evalChebyshev(bassPhaseRad_);
                        if (bleedActive && bassBleedMaxK_[bi] > 0)
                        {
                            const double ph16 = 0.5 * bassPhaseRad_ + bv.bleed16PhaseOffsetRad;
                            double b16 = 0.0;
                            const int maxK = bassBleedMaxK_[bi];
                            for (int k = 1; k <= maxK; k += 2)
                            {
                                b16 += (bleedAmp / static_cast<double>(k)) * std::sin(static_cast<double>(k) * ph16);
                            }
                            if (hasBleedLp)
                            {
                                b16 = bassBleedLp_.processSample(b16);
                            }
                            rawF += b16;
                        }
                        yB += bassToneFilter_.processSample(rawF * envB);
                    }

                    if (state_.enableBassBourdon16)
                    {
                        const double raw16 = bassBourdonTables_[bi].evalChebyshev(0.5 * bassPhaseRad_);
                        yB += bassBourdonFilter_.processSample(raw16 * envB);
                    }

                    if (state_.enableBassStringBass)
                    {
                        const double sbGate = (state_.chordMode == EcbChordMode::Constant) ? envB : bassSuppressGain_;
                        const double ySb = bassStringBass_.processSampleSharedPhase(bassPhaseRad_, true, false, false, 0.0);
                        yB += ySb * sbScale * sbGate;
                    }

                    double phB = bassPhaseRad_ + bassPhaseIncRad_[bi];
                    if (phB >= kFourPi)
                    {
                        phB -= kFourPi;
                    }
                    bassPhaseRad_ = phB;

                    bassOut[i] = yB * bassUserGain;
                }
                else
                {
                    bassOut[i] = 0.0;
                }
            }
        }
    }

    double fs_ = 48000.0;
    double invFs_ = 1.0 / 48000.0;
    ElectroChordState state_{};

    double lastA4Hz_ = kElectroChordParams.tosA4Hz;
    bool lastVintageTos_ = true;
    bool lastVintageBass_ = true;
    EcbEnvelopeModel lastEnvModel_ = EcbEnvelopeModel::SaturatedRc;
    EcbChordVoice lastEnvVoice_ = EcbChordVoice::Piano;

    std::array<bool, 128> heldLower_{};
    EcbChord latchedChord_{};
    bool seventhLatched_ = false;
    bool prevSeventhBarHeld_ = false;
    EcbChord overrideChord_{};
    bool hasOverrideChord_ = false;

    std::array<double, kEcbNumChordPitches> chordFreqsHz_{};
    std::array<double, kEcbNumChordPitches> chordPhaseIncRad_{};
    std::array<int, kEcbNumChordPitches> chordMaxH_{};
    std::array<double, kEcbNumChordPitches> chordPhaseRad_{};

    EcbSatRcGateEnv satRcEnv_{};
    EcbExpPercEnv expEnv_{};
    double constEnv_ = 0.0;
    double constRampStep_ = 1.0 / 239.0;

    BiquadCascade<kMaxFilterSections> pianoFilter_{};
    BiquadCascade<kMaxFilterSections> banjoFilter_{};

    bool bassActive_ = false;
    int bassMidi_ = kEcbBassLowMidi;
    double bassPhaseRad_ = 0.0;
    std::array<double, kEcbNumBassPitches> bassFreqsHz_{};
    std::array<double, kEcbNumBassPitches> bassPhaseIncRad_{};
    std::array<BandlimitedStaircaseTable, kEcbNumBassPitches> bassTables_{};
    std::array<BandlimitedStaircaseTable, kEcbNumBassPitches> bassBourdonTables_{};
    std::array<int, kEcbNumBassPitches> bassBleedMaxK_{};
    EcbBassSustainEnv bassEnv_{};
    double bassConstEnv_ = 0.0;
    bool bassConstWasOn_ = false;
    double bassSuppressGain_ = 1.0;
    bool manualPedalHeld_ = false;
    bool bassSuppressedByPedal_ = false;
    BiquadCascade<1> bassBleedLp_{};
    BiquadCascade<kMaxFilterSections> bassToneFilter_{};
    BiquadCascade<kMaxFilterSections> bassBourdonFilter_{};
    PedalStringBassVoiceV2 bassStringBass_{};

    double beatPos_ = 0.0;
    std::int64_t lastStepIndex_ = -1;
    bool wasRunning_ = false;
    bool hasExpectedPpq_ = false;
    double expectedNextPpq_ = 0.0;
    std::size_t lastPatternIndex_ = 4;
};

} // namespace ke310::dsp
