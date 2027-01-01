// Real-time-safe C++20 KE-310 v2 DSP core.
// Upper/Lower 16 voices mirror research/research_v2/data/exp44_consolidated_models.json.
// Pedal 3 voices mirror research/research_v2/data/exp82_pedal_bus_step_dsp_integration.json
// (exp51 filters/keyers + exp70/71/75/80 independent digital divider + exp81 shared deterministic RC bus step).
// Upper Presets preserve v1 timbres with exp58-60 knob ranges.
// Zero heap allocations inside processBlock(), noteOn(), noteOff(), applyState(), or reset().
#pragma once

#include "Biquad.hpp"
#include "ElectroChordEngine.hpp"
#include "KE310Params.hpp"
#include "KE310V2Params.hpp"
#include "Oscillators.hpp"
#include "SpringReverb.hpp"
#include "V2Components.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

namespace ke310::dsp
{

struct KE310State
{
    // Upper Manual Tone Levers (10)
    bool upperTibia16 = false;
    bool upperTibia8 = true;
    bool upperTibia4 = false;
    bool upperTibia2_23 = false;
    bool upperDiapason8 = false;
    bool upperString16 = false;
    bool upperString8 = false;
    bool upperString4 = false;
    bool upperOboe8 = false;
    bool upperClarinet8 = false;

    // Lower Manual Tone Levers (6)
    bool lowerTibia8 = false;
    bool lowerTibia4 = false;
    bool lowerDiapason8 = false;
    bool lowerString8 = false;
    bool lowerHorn8 = false;
    bool lowerString4 = false;

    // Pedal Tone Levers (3)
    bool pedalBourdon16 = false;
    bool pedalMajorFlute8 = false;
    bool pedalStringBass = false;

    // Upper Presets (7 + Organ Silent) — preserved v1 timbres
    bool organSilent = false;
    bool presetPerc2_23 = false;
    bool presetWowTrumpet = false;
    bool presetBanjo = false;
    bool presetMandolin = false;
    bool presetMarimba = false;
    bool presetPiano = false;
    bool presetHarpsichord = false;

    // Effect Levers
    bool upperSustain = false;
    bool pedalSustain = false;
    bool kneeSustain = false; // Right-knee sustainer lever (OR with upperSustain)
    bool vibrato = false;
    bool vibratoFast = false;
    bool delayVibrato = false;
    bool ensemble = false;

    // Continuous Knobs (0.0 .. 1.0)
    double totalVolume = 0.85;
    double lowerVolume = 0.80;
    double pedalVolume = 0.85;
    double presetVolume = 0.85;
    double reverb = 0.0;
    double upperSustainTime = 0.45;
    double pedalSustainTime = 0.45;
    double percusDecay = 0.25;
    double repeatRate = 0.50;
    double expression = 1.0;

    // Authenticity / Research Options
    bool vintageTos = true;
    bool vintagePedalVco = true;
    double a4Hz = kTuningParams.a4HzDefault;
    bool enableSubOctBleed = true;
    bool enableCrosstalk = true;
    bool enableKeyingTransients = true;
    bool enableKeyClickNoise = false;    // Random HF click burst off by default (deterministic/clean)
    bool enableIdleTosLeakage = false;   // exp53 opt-in ONLY (default silent)
    bool rawCalibrationGain = false;     // true = exact 1.0x v2 calibration gain for parity checks
    bool freeRunPhase = true;            // false = phase0=0.0 for deterministic parity checks
    bool hasRepeatRateHzOverride = false;
    double repeatRateHzOverride = 0.0;
    bool tibiaBusLoadComp = true;
    bool expressionLoudnessComp = true;
    double analogNoiseLevel = 0.0;

    // Electro Chord Bass II (default disabled; zero effect on legacy organ/preset behavior)
    ElectroChordState ecb{};
};

class KE310EngineCore
{
public:
    static constexpr int kMaxSubBlock = 128;

    static int halfoctBlockId(int midiNote) noexcept
    {
        const int oct = (midiNote >= 0) ? (midiNote / 12) : ((midiNote - 11) / 12);
        const int pc = ((midiNote % 12) + 12) % 12;
        return oct * 2 + ((pc < 6) ? 0 : 1);
    }

    void prepare(double sampleRate)
    {
        fs_ = sampleRate;
        tos_.prepare(state_.a4Hz, state_.vintageTos);
        pedalVco_.setConfig(state_.a4Hz, state_.vintagePedalVco);
        vibratoLfo_.prepare(fs_);
        reverbRotor_.prepare(fs_);
        reverbStat_.prepare(fs_);

        // Design all 16 Upper/Lower v2 half-octave block filters + keying-step filters
        for (std::size_t v = 0; v < kNumUpperLowerVoices; ++v)
        {
            const auto& vs = kUpperLowerVoiceSpecs[v];
            const bool needPreStep = vs.keyingStep.active && (std::abs(vs.keyingStep.dcPreRelOsc) > 1e-9);
            for (std::size_t b = 0; b < vs.numBlocks; ++b)
            {
                const auto& bs = vs.blocks[b];
                ulBlockFilters_[v][b].designMatched48k(bs.sections, bs.numSections, bs.gainDb, fs_);
                if (needPreStep)
                {
                    ulPreStepFilters_[v][b].designDerivStepMatched48k(bs.sections, bs.numSections, bs.gainDb, fs_);
                }
            }
            ulBusStepFilters_[v].prepare(vs.keyingStep, fs_);
        }

        // Design Pedal v2 sustained voices (Bourdon 16', Major Flute 8') + String Bass diode ODE
        pedalBourdonFilter_.designMatched48k(kPedalBourdon16V2.sections, kPedalBourdon16V2.numSections,
                                             kPedalBourdon16V2.gainDb, fs_);
        pedalBourdonPreStep_.designDerivStepMatched48k(kPedalBourdon16V2.sections, kPedalBourdon16V2.numSections,
                                                       kPedalBourdon16V2.gainDb, fs_);
        pedalFluteFilter_.designMatched48k(kPedalMajorFlute8V2.sections, kPedalMajorFlute8V2.numSections,
                                           kPedalMajorFlute8V2.gainDb, fs_);
        pedalFlutePreStep_.designDerivStepMatched48k(kPedalMajorFlute8V2.sections, kPedalMajorFlute8V2.numSections,
                                                     kPedalMajorFlute8V2.gainDb, fs_);
        if (kPedalMajorFlute8V2.bleed16.active && kPedalMajorFlute8V2.bleed16.bleedLpfFcHz > 5.0)
        {
            const FilterSectionSpec lp1{FilterType::LP1, kPedalMajorFlute8V2.bleed16.bleedLpfFcHz, 0.70710678, 0.0};
            pedalFluteBleedLp_.designMatched48k(&lp1, 1, 0.0, fs_);
        }
        pedalStringBass_.prepare(fs_);
        pedalBusSwitchStep_.prepare(kPedalBusSwitchStepV2, fs_);

        // Prepare opt-in idle TOS clock leakage (exp53, default inactive)
        idleLeakRotor_.prepare(kIdleLeakUpperRotor, fs_);
        idleLeakStat_.prepare(kIdleLeakUpperStationary, fs_);

        // Prepare Electro Chord Bass II (zero-allocation header-only DSP)
        ecb_.prepare(fs_);

        // Prepare preserved v1 Upper Presets
        for (std::size_t i = 0; i < kNumFixedPresets; ++i)
        {
            const auto& p = kFixedPresetSpecs[i];
            fixedPresetFilters_[i].design(p.sections, p.numSections, p.filterGainDb, fs_);
        }
        wowBaseFilter_.design(kWowTrumpetParams.baseSections, kWowTrumpetParams.baseSections.size(),
                              kWowTrumpetParams.filterGainDb, fs_);
        wowWahSvf_.prepare(fs_);
        marimbaBusFilter_.design(kMarimbaKTParams.busSections, kMarimbaKTParams.busSections.size(), 0.0, fs_);

        // Pre-allocate & populate v2 note caches (Tier A+B: precomputed tables + phasor crosstalk/bleed + 2048-pt cubic WT)
        noteCache_.resize(kNumUpperLowerVoices * kCacheNumMidi);
        waveTablePool_.resize(kNumUpperLowerVoices * kCacheNumMidi * BandlimitedStaircaseTable::kWaveTableStride);
        xtLinePool_.reserve(16384);
        bleedLinePool_.reserve(8192);
        rebuildV2NoteCache();

        reset();
    }

    void reset() noexcept
    {
        for (auto& n : upperNotes_)
        {
            n.active = false;
            n.held = false;
            n.marimbaFiltersReady = false;
            n.noteAgeS = 0.0;
            for (auto& e : n.v2Env)
            {
                e.reset();
            }
        }
        for (auto& n : lowerNotes_)
        {
            n.active = false;
            n.held = false;
            n.noteAgeS = 0.0;
            for (auto& e : n.v2Env)
            {
                e.reset();
            }
        }
        pedalVco_.reset();
        pedalActiveMidi_ = -1;
        pedalPhase8_ = 0.0;
        pedalNoteAgeS_ = 0.0;
        pedalSustEnv_.reset();
        pedalBourdonEnv_.reset();
        pedalFluteEnv_.reset();
        pedalHeld_ = false;
        pedalBourdonFilter_.reset();
        pedalBourdonPreStep_.reset();
        pedalFluteFilter_.reset();
        pedalFlutePreStep_.reset();
        pedalFluteBleedLp_.reset();
        pedalStringBass_.reset();
        pedalBusSwitchStep_.reset();

        for (std::size_t v = 0; v < kNumUpperLowerVoices; ++v)
        {
            for (std::size_t b = 0; b < kMaxV2Blocks; ++b)
            {
                ulBlockFilters_[v][b].reset();
                ulPreStepFilters_[v][b].reset();
            }
            ulBusStepFilters_[v].reset();
        }

        idleLeakRotor_.reset();
        idleLeakStat_.reset();
        ecb_.reset();

        masterTimeS_ = 0.0;
        repeatPhase_ = 0.0;
        repRcBanjo_ = 0.0;
        repRcMandolin_ = 0.0;
        marimbaRc8_ = 0.0;
        marimbaRc4_ = 0.0;
        wahPhase_ = kWowTrumpetParams.wahInitPhase;
        wowOnsetAgeS_ = 0.0;
        expSmooth_ = std::clamp(state_.expression, 0.0, 1.0);
        expLpRotor_ = 0.0;
        expLpStat_ = 0.0;
        noiseRng_ = 0x13579BDFu;
        noiseLp_ = 0.0;

        vibratoLfo_.reset();
        reverbRotor_.reset();
        reverbStat_.reset();
        for (auto& f : fixedPresetFilters_)
        {
            f.reset();
        }
        wowBaseFilter_.reset();
        wowWahSvf_.reset();
        marimbaBusFilter_.reset();
        snapTabGainsToState();
    }

    void applyState(const KE310State& newState) noexcept
    {
        const bool wasLowerMuted = isLowerOrganMutedByEcb();
        if (newState.a4Hz != tos_.a4Hz() || newState.vintageTos != tos_.vintageTos())
        {
            tos_.prepare(newState.a4Hz, newState.vintageTos);
            rebuildV2NoteCache();
        }
        if (newState.a4Hz != pedalVco_.a4Hz() || newState.vintagePedalVco != pedalVco_.vintageStretch())
        {
            pedalVco_.setConfig(newState.a4Hz, newState.vintagePedalVco);
            pedalTablesReady_ = false;
        }
        if (!anyKeyHeld() && masterTimeS_ == 0.0 && std::abs(newState.expression - state_.expression) > 1e-9)
        {
            expSmooth_ = std::clamp(newState.expression, 0.0, 1.0);
        }
        state_ = newState;
        state_.ecb.enableBassBourdon16 = state_.pedalBourdon16;
        state_.ecb.enableBassMajorFlute8 = state_.pedalMajorFlute8;
        state_.ecb.enableBassStringBass = state_.pedalStringBass;
        state_.ecb.rawCalibrationGain = state_.rawCalibrationGain;
        ecb_.applyState(state_.ecb);
        if (!wasLowerMuted && isLowerOrganMutedByEcb())
        {
            for (auto& l : lowerNotes_)
            {
                if (l.held)
                {
                    l.held = false;
                    for (auto& e : l.v2Env)
                    {
                        e.triggerOff();
                    }
                }
            }
        }
        if (!anyKeyHeld() && masterTimeS_ == 0.0)
        {
            snapTabGainsToState();
        }
    }

    bool isLowerOrganMutedByEcb() const noexcept
    {
        return state_.ecb.enabled && (state_.ecb.keyingMode == EcbKeyingMode::SingleFinger);
    }

    const KE310State& state() const noexcept { return state_; }

    int activeUpperNoteCount() const noexcept
    {
        int count = 0;
        for (const auto& u : upperNotes_)
        {
            if (u.active && u.held)
            {
                ++count;
            }
        }
        return count;
    }

    int activeLowerNoteCount() const noexcept
    {
        int count = 0;
        for (const auto& l : lowerNotes_)
        {
            if (l.active && l.held)
            {
                ++count;
            }
        }
        return count;
    }

    int activePedalMidiNote() const noexcept { return pedalActiveMidi_; }
    bool isPedalHeld() const noexcept { return pedalHeld_; }

    bool hasHeldLowerNoteInRange(int minMidi, int maxMidi) const noexcept
    {
        if (ecb_.hasHeldLowerNoteInRange(minMidi, maxMidi))
        {
            return true;
        }
        const int lo = std::clamp(minMidi, 0, 127);
        const int hi = std::clamp(maxMidi, lo, 127);
        for (int m = lo; m <= hi; ++m)
        {
            const auto& slot = lowerNotes_[static_cast<std::size_t>(m)];
            if (slot.active && slot.held)
            {
                return true;
            }
        }
        return false;
    }

    void noteOn(Manual manual, int midiNote) noexcept
    {
        if (midiNote < 0 || midiNote >= 128)
        {
            return;
        }

        const bool wasAnyHeld = anyKeyHeld();
        const bool pianoHarpsiTakeover = (state_.presetPiano || state_.presetHarpsichord);
        if (!wasAnyHeld && state_.delayVibrato && !state_.vibrato && !pianoHarpsiTakeover)
        {
            vibratoLfo_.triggerDelayRestart();
        }

        const std::size_t idx = static_cast<std::size_t>(midiNote);
        if (manual == Manual::Upper)
        {
            int heldBefore = 0;
            bool anyActiveBefore = false;
            for (const auto& u : upperNotes_)
            {
                if (u.active)
                {
                    anyActiveBefore = true;
                    if (u.held)
                    {
                        ++heldBefore;
                    }
                }
            }
            if (heldBefore == 0)
            {
                repeatPhase_ = 0.0;
                if (!anyActiveBefore)
                {
                    marimbaRc8_ = 0.0;
                    marimbaRc4_ = 0.0;
                }
                wahPhase_ = kWowTrumpetParams.wahInitPhase;
                wowOnsetAgeS_ = 0.0;
            }

            const double fBase = tos_.noteFreq(midiNote);
            const double f223 = tos_.noteFreq(midiNote + 19);
            auto& slot = upperNotes_[idx];
            const bool existed = slot.active;
            const double initPhase16 = existed ? slot.phase16 : (state_.freeRunPhase ? wrap01(masterTimeS_ * 0.5 * fBase) : 0.0);
            const double initPhase223 = state_.freeRunPhase ? wrap01(masterTimeS_ * f223) : 0.0;
            const bool percTrig = state_.presetPerc2_23 && (heldBefore == 0);

            if (existed && slot.marimbaFiltersReady)
            {
                // Preserve running key-tracking MARIMBA filter states for clickless re-strike
            }
            else if (state_.presetMarimba)
            {
                initMarimbaNoteFilters(slot, fBase);
            }
            else
            {
                slot.marimbaFiltersReady = false;
            }

            slot.active = true;
            slot.held = true;
            slot.phase16 = initPhase16;
            slot.phase223 = initPhase223;
            slot.noteAgeS = existed ? slot.noteAgeS : 0.0;
            slot.env84 = existed ? slot.env84 : 0.0;
            slot.env84DecayPhase = false;
            slot.envPerc = 0.0;
            slot.percActive = percTrig;
            slot.percGateOpen = true;

            for (std::size_t v = 0; v < kNumUpperVoices; ++v)
            {
                const auto& vs = kUpperLowerVoiceSpecs[v];
                const bool restart = !existed || !slot.v2Env[v].active;
                slot.v2Env[v].triggerOn(vs.attackOrder, restart);
                if (restart)
                {
                    slot.v2Phase[v] = state_.freeRunPhase ? wrap01(masterTimeS_ * tos_.noteFreq(midiNote + vs.footageSemitones)) : 0.0;
                    slot.v2TableReady[v] = false;
                }
            }
        }
        else if (manual == Manual::Lower)
        {
            // KE-310 Manual P.11: SINGLE mode mutes Lower organ voices; NORMAL mode layers them with ECB2
            ecb_.noteOnLower(midiNote);
            if (!isLowerOrganMutedByEcb())
            {
                auto& slot = lowerNotes_[idx];
                const bool existed = slot.active;
                slot.active = true;
                slot.held = true;
                slot.noteAgeS = existed ? slot.noteAgeS : 0.0;
                for (std::size_t lv = 0; lv < kNumLowerVoices; ++lv)
                {
                    const std::size_t v = kNumUpperVoices + lv;
                    const auto& vs = kUpperLowerVoiceSpecs[v];
                    const bool restart = !existed || !slot.v2Env[lv].active;
                    slot.v2Env[lv].triggerOn(vs.attackOrder, restart);
                    if (restart)
                    {
                        slot.v2Phase[lv] = state_.freeRunPhase ? wrap01(masterTimeS_ * tos_.noteFreq(midiNote + vs.footageSemitones)) : 0.0;
                        slot.v2TableReady[lv] = false;
                    }
                }
            }
        }
        else
        {
            const bool wasHeld = pedalHeld_;
            const int prevActive = pedalActiveMidi_;
            const int newActive = pedalVco_.noteOn(midiNote);
            pedalHeld_ = (newActive >= 0);
            ecb_.setManualPedalHeld(pedalHeld_);
            if (newActive != prevActive || !wasHeld)
            {
                const bool samePitch = (newActive == prevActive && prevActive >= 0);
                const bool pedalSounding = wasHeld || pedalStringBass_.isActive()
                                        || (pedalBourdonEnv_.env > 1e-6) || (pedalFluteEnv_.env > 1e-6)
                                        || (pedalSustEnv_.vc > 1e-6);
                pedalActiveMidi_ = newActive;
                if (!pedalSounding)
                {
                    if (state_.freeRunPhase)
                    {
                        const double cyc = masterTimeS_ * pedalVco_.noteFreq(newActive, 0);
                        pedalPhase8_ = cyc - 2.0 * std::floor(cyc * 0.5);
                    }
                    else
                    {
                        pedalPhase8_ = 0.0;
                    }
                    pedalNoteAgeS_ = 0.0;
                    pedalTablesReady_ = false;
                }
                else if (!samePitch)
                {
                    pedalTablesReady_ = false;
                }
                pedalBourdonEnv_.triggerOn(kPedalBourdon16V2.attackOrder, !pedalSounding);
                pedalFluteEnv_.triggerOn(kPedalMajorFlute8V2.attackOrder, !pedalSounding);
                if (!wasHeld && newActive >= 0 && state_.enableKeyingTransients
                    && (state_.pedalBourdon16 || state_.pedalMajorFlute8 || state_.pedalStringBass))
                {
                    pedalBusSwitchStep_.triggerOn();
                }
                const double fSb = pedalVco_.noteFreq(newActive, 0);
                pedalStringBass_.triggerOn(newActive, fSb, pedalPhase8_ * 2.0 * std::numbers::pi);
            }
        }
    }

    void noteOff(Manual manual, int midiNote) noexcept
    {
        if (midiNote < 0 || midiNote >= 128)
        {
            return;
        }

        const std::size_t idx = static_cast<std::size_t>(midiNote);
        if (manual == Manual::Upper)
        {
            auto& slot = upperNotes_[idx];
            if (slot.active)
            {
                slot.held = false;
                for (auto& e : slot.v2Env)
                {
                    e.triggerOff();
                }
            }
        }
        else if (manual == Manual::Lower)
        {
            ecb_.noteOffLower(midiNote);
            auto& slot = lowerNotes_[idx];
            if (slot.active)
            {
                slot.held = false;
                for (auto& e : slot.v2Env)
                {
                    e.triggerOff();
                }
            }
        }
        else
        {
            const int newActive = pedalVco_.noteOff(midiNote);
            pedalHeld_ = (newActive >= 0);
            ecb_.setManualPedalHeld(pedalHeld_);
            if (newActive >= 0 && newActive != pedalActiveMidi_)
            {
                pedalActiveMidi_ = newActive;
                pedalTablesReady_ = false;
                const double fSb = pedalVco_.noteFreq(newActive, 0);
                pedalStringBass_.triggerOn(newActive, fSb, pedalPhase8_ * 2.0 * std::numbers::pi);
            }
            else if (newActive < 0)
            {
                pedalBourdonEnv_.triggerOff();
                pedalFluteEnv_.triggerOff();
                pedalStringBass_.triggerOff();
            }
        }
    }

    void manualNotesOff(Manual manual) noexcept
    {
        if (manual == Manual::Upper)
        {
            for (auto& u : upperNotes_)
            {
                if (u.held)
                {
                    u.held = false;
                    for (auto& e : u.v2Env)
                    {
                        e.triggerOff();
                    }
                }
            }
        }
        else if (manual == Manual::Lower)
        {
            ecb_.clearLowerNotes();
            for (auto& l : lowerNotes_)
            {
                if (l.held)
                {
                    l.held = false;
                    for (auto& e : l.v2Env)
                    {
                        e.triggerOff();
                    }
                }
            }
        }
        else
        {
            pedalVco_.reset();
            pedalHeld_ = false;
            ecb_.setManualPedalHeld(false);
            pedalBourdonEnv_.triggerOff();
            pedalFluteEnv_.triggerOff();
            pedalStringBass_.triggerOff();
        }
    }

    void allNotesOff() noexcept
    {
        manualNotesOff(Manual::Upper);
        manualNotesOff(Manual::Lower);
        manualNotesOff(Manual::Pedal);
    }

    void processBlock(int numSamples, double* mixOut, double* rotorOut, double* statOut) noexcept
    {
        processBlock(numSamples, mixOut, rotorOut, statOut, ke310::rhythmbox::HostTransportInfo{});
    }

    void processBlock(int numSamples,
                      double* mixOut,
                      double* rotorOut,
                      double* statOut,
                      const ke310::rhythmbox::HostTransportInfo& host) noexcept
    {
        ke310::rhythmbox::HostTransportInfo subHost = host;
        const double effBpm = (host.hasBpm && host.bpm >= 10.0) ? host.bpm : state_.ecb.bpm;
        const double beatsPerSample = std::max(10.0, effBpm) / (60.0 * fs_);
        int offset = 0;
        while (offset < numSamples)
        {
            const int chunk = std::min(kMaxSubBlock, numSamples - offset);
            processSubBlock(chunk, subHost);
            if (subHost.hasPpqPosition)
            {
                subHost.ppqPosition += static_cast<double>(chunk) * beatsPerSample;
            }
            for (int i = 0; i < chunk; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                if (mixOut != nullptr)
                {
                    mixOut[offset + i] = mixSub_[si];
                }
                if (rotorOut != nullptr)
                {
                    rotorOut[offset + i] = rotorSub_[si];
                }
                if (statOut != nullptr)
                {
                    statOut[offset + i] = statSub_[si];
                }
            }
            offset += chunk;
        }
    }

    void processBlock(int numSamples, float* mixOut, float* rotorOut, float* statOut) noexcept
    {
        processBlock(numSamples, mixOut, rotorOut, statOut, ke310::rhythmbox::HostTransportInfo{});
    }

    void processBlock(int numSamples,
                      float* mixOut,
                      float* rotorOut,
                      float* statOut,
                      const ke310::rhythmbox::HostTransportInfo& host) noexcept
    {
        ke310::rhythmbox::HostTransportInfo subHost = host;
        const double effBpm = (host.hasBpm && host.bpm >= 10.0) ? host.bpm : state_.ecb.bpm;
        const double beatsPerSample = std::max(10.0, effBpm) / (60.0 * fs_);
        int offset = 0;
        while (offset < numSamples)
        {
            const int chunk = std::min(kMaxSubBlock, numSamples - offset);
            processSubBlock(chunk, subHost);
            if (subHost.hasPpqPosition)
            {
                subHost.ppqPosition += static_cast<double>(chunk) * beatsPerSample;
            }
            for (int i = 0; i < chunk; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                if (mixOut != nullptr)
                {
                    mixOut[offset + i] = static_cast<float>(mixSub_[si]);
                }
                if (rotorOut != nullptr)
                {
                    rotorOut[offset + i] = static_cast<float>(rotorSub_[si]);
                }
                if (statOut != nullptr)
                {
                    statOut[offset + i] = static_cast<float>(statSub_[si]);
                }
            }
            offset += chunk;
        }
    }

    void restartElectroChordSequencer() noexcept { ecb_.restartSequencer(); }
    ElectroChordEngine& electroChordEngine() noexcept { return ecb_; }
    const ElectroChordEngine& electroChordEngine() const noexcept { return ecb_; }

    // Inspection & unit-probe helpers
    double maxAllFilterPoleRadius() const noexcept
    {
        double maxR = 0.0;
        for (std::size_t v = 0; v < kNumUpperLowerVoices; ++v)
        {
            const auto& vs = kUpperLowerVoiceSpecs[v];
            const bool needPre = vs.keyingStep.active && (std::abs(vs.keyingStep.dcPreRelOsc) > 1e-9);
            for (std::size_t b = 0; b < vs.numBlocks; ++b)
            {
                maxR = std::max(maxR, ulBlockFilters_[v][b].maxPoleRadius());
                if (needPre)
                {
                    maxR = std::max(maxR, ulPreStepFilters_[v][b].maxPoleRadius());
                }
            }
            maxR = std::max(maxR, ulBusStepFilters_[v].maxPoleRadius());
        }
        maxR = std::max(maxR, pedalBourdonFilter_.maxPoleRadius());
        maxR = std::max(maxR, pedalBourdonPreStep_.maxPoleRadius());
        maxR = std::max(maxR, pedalFluteFilter_.maxPoleRadius());
        maxR = std::max(maxR, pedalFlutePreStep_.maxPoleRadius());
        maxR = std::max(maxR, pedalFluteBleedLp_.maxPoleRadius());
        maxR = std::max(maxR, pedalStringBass_.maxPoleRadius());
        for (std::size_t p = 0; p < kNumFixedPresets; ++p)
        {
            maxR = std::max(maxR, fixedPresetFilters_[p].maxPoleRadius());
        }
        maxR = std::max(maxR, wowBaseFilter_.maxPoleRadius());
        maxR = std::max(maxR, marimbaBusFilter_.maxPoleRadius());
        maxR = std::max(maxR, ecb_.maxPoleRadius());
        return maxR;
    }

    std::size_t findBlockIndex(std::size_t voiceIdx, int midiNote) const noexcept
    {
        const auto& vs = kUpperLowerVoiceSpecs[voiceIdx];
        const int bid = halfoctBlockId(midiNote);
        std::size_t bestIdx = 0;
        int bestDist = 999999;
        for (std::size_t b = 0; b < vs.numBlocks; ++b)
        {
            const int d = std::abs(vs.blocks[b].blockId - bid);
            if (d < bestDist)
            {
                bestDist = d;
                bestIdx = b;
            }
        }
        return bestIdx;
    }

    const BiquadCascade<kMaxFilterSections>& upperLowerBlockFilter(std::size_t voiceIdx, int midiNote) const noexcept
    {
        return ulBlockFilters_[voiceIdx][findBlockIndex(voiceIdx, midiNote)];
    }

    const BiquadCascade<kMaxFilterSections>& pedalBourdonFilter() const noexcept { return pedalBourdonFilter_; }
    const BiquadCascade<kMaxFilterSections>& pedalFluteFilter() const noexcept { return pedalFluteFilter_; }
    const BiquadCascade<kMaxFilterSections>& voiceFilter(VoiceId id) const noexcept
    {
        const std::size_t vi = static_cast<std::size_t>(id);
        if (vi < kNumUpperLowerVoices)
        {
            const int refMidi = (vi < kNumUpperVoices) ? 60 : 48;
            return ulBlockFilters_[vi][findBlockIndex(vi, refMidi)];
        }
        if (id == VoiceId::PedalBourdon16)
        {
            return pedalBourdonFilter_;
        }
        return pedalFluteFilter_;
    }

    const BiquadCascade<kMaxFilterSections>& fixedPresetFilter(FixedPresetId id) const noexcept
    {
        return fixedPresetFilters_[static_cast<std::size_t>(id)];
    }

    std::pair<BiquadCascade<2>, BiquadCascade<2>> makeMarimbaNoteFilters(double fBase) const noexcept
    {
        std::pair<BiquadCascade<2>, BiquadCascade<2>> out{};
        configureMarimbaPair(fBase, out.first, out.second);
        return out;
    }

    const BiquadCascade<3>& wowBaseFilter() const noexcept { return wowBaseFilter_; }
    const BiquadCascade<2>& marimbaBusFilter() const noexcept { return marimbaBusFilter_; }
    const TOSTuningTable& tos() const noexcept { return tos_; }
    const PedalVCO& pedalVco() const noexcept { return pedalVco_; }

    static double repeatHzForParam(double repeatRate) noexcept
    {
        const double u = std::clamp(repeatRate, 0.0, 1.0);
        return kPresetKnobParams.repeatMinHz + u * (kPresetKnobParams.repeatMaxHz - kPresetKnobParams.repeatMinHz);
    }

    static double presetVolumeGainForParam(double presetVolume) noexcept
    {
        const double u = std::clamp(presetVolume, 0.0, 1.0);
        return kPresetKnobParams.presetVolGMin + (1.0 - kPresetKnobParams.presetVolGMin) * u;
    }

    static double lowerVolumeGainForParam(double lowerVolume) noexcept
    {
        const double u = std::clamp(lowerVolume, 0.0, 1.0);
        const double curve = (kVolumeBalanceParams.lowerVolGamma == 1.0)
                               ? u
                               : std::pow(u, kVolumeBalanceParams.lowerVolGamma);
        return kVolumeBalanceParams.lowerVolGMin + (1.0 - kVolumeBalanceParams.lowerVolGMin) * curve;
    }

    static double pedalVolumeGainForParam(double pedalVolume) noexcept
    {
        const double u = std::clamp(pedalVolume, 0.0, 1.0);
        const double curve = (kVolumeBalanceParams.pedalVolGamma == 1.0)
                               ? u
                               : std::pow(u, kVolumeBalanceParams.pedalVolGamma);
        return kVolumeBalanceParams.pedalVolGMin + (1.0 - kVolumeBalanceParams.pedalVolGMin) * curve;
    }

    static double percusDecayTauForParam(double percusDecay) noexcept
    {
        const double u = std::clamp(percusDecay, 0.0, 1.0);
        return kPresetKnobParams.percusDecayTauMinS
             + (kPresetKnobParams.percusDecayTauMaxS - kPresetKnobParams.percusDecayTauMinS)
                   * std::pow(u, kPresetKnobParams.percusDecayGamma);
    }

private:
    static constexpr std::size_t kNumUpperVoices = 10;
    static constexpr std::size_t kNumLowerVoices = 6;
    static constexpr int kCacheMinMidi = 24;
    static constexpr int kCacheMaxMidi = 108;
    static constexpr std::size_t kCacheNumMidi = static_cast<std::size_t>(kCacheMaxMidi - kCacheMinMidi + 1);
    static constexpr double kTabFadeS = 0.006;

    struct PrecomputedSineLine
    {
        double freqHz = 0.0;
        double amp = 0.0;
        double ph0 = 0.0;
        double dc = 1.0;
        double ds = 0.0;
    };

    struct CachedV2NoteData
    {
        std::size_t blockIdx = 0;
        double f0 = 0.0;
        double h1Lin = 0.0;
        double h0Mag = 1.0;
        double steadyRms = 0.0;
        double rawRms = 0.0;
        std::size_t effMaxH = 1;
        std::uint32_t xtOffset = 0;
        std::uint16_t xtCount = 0;
        std::uint32_t bleedOffset = 0;
        std::uint16_t bleedCount = 0;
    };

    struct UpperNoteState
    {
        bool active = false;
        bool held = false;
        double phase16 = 0.0;
        double phase223 = 0.0;
        double noteAgeS = 0.0;
        double env84 = 0.0;
        bool env84DecayPhase = false;
        double envPerc = 0.0;
        bool percActive = false;
        bool percGateOpen = false;
        bool marimbaFiltersReady = false;
        BiquadCascade<2> marimbaFlt8{};
        BiquadCascade<2> marimbaFlt4{};

        std::array<GateEnvelopeV2, kNumUpperVoices> v2Env{};
        std::array<double, kNumUpperVoices> v2Phase{};
        std::array<bool, kNumUpperVoices> v2TableReady{};
        std::array<double, kNumUpperVoices> v2H1Lin{};
        std::array<double, kNumUpperVoices> v2H0Mag{};
        std::array<double, kNumUpperVoices> v2SteadyRms{};
        std::array<double, kNumUpperVoices> v2RawRms{};
        std::array<std::size_t, kNumUpperVoices> v2EffMaxH{};
    };

    struct LowerNoteState
    {
        bool active = false;
        bool held = false;
        double noteAgeS = 0.0;
        std::array<GateEnvelopeV2, kNumLowerVoices> v2Env{};
        std::array<double, kNumLowerVoices> v2Phase{};
        std::array<bool, kNumLowerVoices> v2TableReady{};
        std::array<double, kNumLowerVoices> v2H1Lin{};
        std::array<double, kNumLowerVoices> v2H0Mag{};
        std::array<double, kNumLowerVoices> v2SteadyRms{};
        std::array<double, kNumLowerVoices> v2RawRms{};
        std::array<std::size_t, kNumLowerVoices> v2EffMaxH{};
    };

    bool anyKeyHeld() const noexcept
    {
        if (pedalHeld_)
        {
            return true;
        }
        for (const auto& u : upperNotes_)
        {
            if (u.active && u.held)
            {
                return true;
            }
        }
        for (const auto& l : lowerNotes_)
        {
            if (l.active && l.held)
            {
                return true;
            }
        }
        return false;
    }

    static double pianoHarpsiTau(int midiNote, bool isHarpsi) noexcept
    {
        const double nClamped = std::clamp(static_cast<double>(midiNote), 48.0, 96.0);
        const double tC3 = isHarpsi ? 0.530 : 0.560;
        const double tC6 = isHarpsi ? 0.258 : 0.260;
        const double frac = std::min(1.0, (nClamped - 48.0) / 36.0);
        return tC3 * std::pow(tC6 / tC3, frac);
    }

    double repeatHz() const noexcept
    {
        if (state_.hasRepeatRateHzOverride)
        {
            return state_.repeatRateHzOverride;
        }
        return repeatHzForParam(state_.repeatRate);
    }

    static double keySlopeGain(const SourceParams& src, double f0Hz) noexcept
    {
        if (std::abs(src.keySlopeDbPerOct) < 1e-6)
        {
            return 1.0;
        }
        const double oct = std::log2(std::max(20.0, f0Hz) / 261.625565);
        return std::pow(10.0, (src.keySlopeDbPerOct * oct) / 20.0);
    }

    double expStepEnv(double current, double target, double tauS, double* out, int n) const noexcept
    {
        const double coeff = std::exp(-1.0 / std::max(1e-4, tauS * fs_));
        double e = current;
        for (int i = 0; i < n; ++i)
        {
            e = target + coeff * (e - target);
            out[i] = e;
        }
        return e;
    }

    void prepareVoiceTable(std::size_t vIdx, int midiNote, BandlimitedStaircaseTable& tbl) const noexcept
    {
        const auto& vs = kUpperLowerVoiceSpecs[vIdx];
        const int soundMidi = midiNote + vs.footageSemitones;
        const double f0 = tos_.noteFreq(soundMidi);
        const bool force1Bit = (vs.upper2BitCeilingMidi >= 0 && soundMidi >= vs.upper2BitCeilingMidi);
        const double w1Only[1] = {1.0};
        tbl.prepare(f0,
                    force1Bit ? w1Only : vs.weights.data(),
                    force1Bit ? 1u : vs.numWeights,
                    vs.dutyBias,
                    vs.timeSkewUs,
                    fs_,
                    19000.0);
    }

    void prepareV2NoteCache(std::size_t vIdx,
                            int midiNote,
                            BandlimitedStaircaseTable& tbl,
                            double& h1LinOut,
                            double& h0MagOut,
                            double& steadyRmsOut,
                            double& rawRmsOut,
                            std::size_t& effMaxHOut,
                            bool& readyFlag) const noexcept
    {
        const auto& vs = kUpperLowerVoiceSpecs[vIdx];
        const int soundMidi = midiNote + vs.footageSemitones;
        const double f0 = tos_.noteFreq(soundMidi);
        prepareVoiceTable(vIdx, midiNote, tbl);
        rawRmsOut = tbl.rawSteadyRms();

        const std::size_t bi = findBlockIndex(vIdx, midiNote);
        const auto& flt = ulBlockFilters_[vIdx][bi];
        const double h0Mag = flt.magnitudeAtHz(f0, fs_);
        h0MagOut = std::max(h0Mag, 1e-4);
        h1LinOut = tbl.amp(1) * h0Mag;

        double yPow = 0.0;
        const std::size_t maxH = tbl.maxHarmonic();
        std::size_t lastSigH = 1;
        std::array<double, BandlimitedStaircaseTable::kMaxHarmonics> outAmp{};
        for (std::size_t h = 1; h <= maxH; ++h)
        {
            const double ampH = tbl.amp(h);
            if (ampH < 1e-7)
            {
                continue;
            }
            const double fh = static_cast<double>(h) * f0;
            if (fh >= 0.49 * fs_)
            {
                break;
            }
            const double oa = ampH * flt.magnitudeAtHz(fh, fs_);
            outAmp[h - 1] = oa;
            yPow += oa * oa;
        }
        steadyRmsOut = std::sqrt(0.5 * yPow);
        const double thr = std::max(1e-8, 1e-4 * steadyRmsOut);
        for (std::size_t h = 1; h <= maxH; ++h)
        {
            if (outAmp[h - 1] >= thr)
            {
                lastSigH = h;
            }
        }
        effMaxHOut = std::min(maxH, lastSigH);
        readyFlag = true;
    }

    void rebuildV2NoteCache() noexcept
    {
        if (noteCache_.size() != kNumUpperLowerVoices * kCacheNumMidi
            || waveTablePool_.size() != kNumUpperLowerVoices * kCacheNumMidi * BandlimitedStaircaseTable::kWaveTableStride)
        {
            return;
        }
        xtLinePool_.clear();
        bleedLinePool_.clear();

        const double dt = 1.0 / fs_;
        const double twoPi = 2.0 * std::numbers::pi;
        const double nyqBleed = 0.46 * fs_;
        const double nyqXt = 0.47 * fs_;

        auto pushLine = [&](std::vector<PrecomputedSineLine>& pool, double freqHz, double amp, double ph0) noexcept
        {
            if (pool.size() >= pool.capacity())
            {
                return;
            }
            const double dAng = twoPi * freqHz * dt;
            pool.push_back(PrecomputedSineLine{freqHz, amp, ph0, std::cos(dAng), std::sin(dAng)});
        };

        for (std::size_t v = 0; v < kNumUpperLowerVoices; ++v)
        {
            const auto& vs = kUpperLowerVoiceSpecs[v];
            const auto& xt = vs.tosCrosstalk;
            for (int midi = kCacheMinMidi; midi <= kCacheMaxMidi; ++midi)
            {
                const std::size_t cIdx = v * kCacheNumMidi + static_cast<std::size_t>(midi - kCacheMinMidi);
                auto& nc = noteCache_[cIdx];
                bool dummyReady = false;
                prepareV2NoteCache(v, midi, scratchTable_, nc.h1Lin, nc.h0Mag, nc.steadyRms, nc.rawRms, nc.effMaxH, dummyReady);
                float* wtDst = waveTablePool_.data() + cIdx * BandlimitedStaircaseTable::kWaveTableStride;
                scratchTable_.fillWavetable(wtDst, fftRe_, fftIm_);
                nc.blockIdx = findBlockIndex(v, midi);
                const int soundMidi = midi + vs.footageSemitones;
                nc.f0 = tos_.noteFreq(soundMidi);

                // Precompute post-filter sub-octave & sub-footage bleed lines
                nc.bleedOffset = static_cast<std::uint32_t>(bleedLinePool_.size());
                const int bid = halfoctBlockId(midi);
                if (vs.subOctBleed.active)
                {
                    for (std::size_t b = 0; b < vs.subOctBleed.numBlocks; ++b)
                    {
                        if (vs.subOctBleed.blocks[b].blockId == bid)
                        {
                            const auto& bb = vs.subOctBleed.blocks[b];
                            for (std::size_t li = 0; li < bb.numLines; ++li)
                            {
                                const double fr = bb.lines[li].ratio * nc.f0;
                                if (fr >= 20.0 && fr < nyqBleed)
                                {
                                    const double amp = nc.h1Lin * std::pow(10.0, bb.lines[li].levelRelH1Db / 20.0);
                                    pushLine(bleedLinePool_, fr, amp, 0.41 * static_cast<double>(li));
                                }
                            }
                            break;
                        }
                    }
                }
                if (vs.subFootageBleed.active)
                {
                    for (std::size_t b = 0; b < vs.subFootageBleed.numBlocks; ++b)
                    {
                        if (vs.subFootageBleed.blocks[b].blockId == bid)
                        {
                            const auto& sb = vs.subFootageBleed.blocks[b];
                            for (std::size_t ri = 0; ri < vs.subFootageBleed.numRatios; ++ri)
                            {
                                const double lvlDb = sb.levelsRelH1Db[ri];
                                if (lvlDb <= -110.0)
                                {
                                    continue;
                                }
                                const double fr = vs.subFootageBleed.ratios[ri] * nc.f0;
                                if (fr >= 40.0 && fr < 0.45 * fs_)
                                {
                                    const double amp = nc.h1Lin * std::pow(10.0, lvlDb / 20.0);
                                    pushLine(bleedLinePool_, fr, amp, 0.7 * static_cast<double>(ri));
                                }
                            }
                            break;
                        }
                    }
                }
                nc.bleedCount = static_cast<std::uint16_t>(bleedLinePool_.size() - nc.bleedOffset);

                // Precompute pre-filter TOS crosstalk lines (including 1/h0Mag normalization)
                nc.xtOffset = static_cast<std::uint32_t>(xtLinePool_.size());
                if (xt.active && xt.numTosChannels > 0 && nc.steadyRms > 1e-12)
                {
                    bool keyActive = true;
                    double keyOffDb = xt.globalTrimDb;
                    if (xt.numActiveKeys > 0)
                    {
                        keyActive = false;
                        for (std::size_t k = 0; k < xt.numActiveKeys; ++k)
                        {
                            if (xt.activeKeys[k].playedMidi == midi)
                            {
                                keyOffDb = xt.activeKeys[k].valueDb + xt.globalTrimDb;
                                keyActive = true;
                                break;
                            }
                        }
                    }
                    else
                    {
                        if (soundMidi < xt.minSoundMidi
                            && !(xt.activateOnCOctaves && ((midi % 12) == 0) && midi >= 84))
                        {
                            keyActive = false;
                        }
                        else
                        {
                            const double octOff = static_cast<double>(soundMidi - xt.refSoundMidi) / 12.0;
                            keyOffDb += xt.slopeDbPerOct * octOff;
                        }
                    }

                    if (keyActive)
                    {
                        const double invH0 = 1.0 / std::max(nc.h0Mag, 1e-4);
                        for (std::size_t ti = 0; ti < xt.numTosChannels; ++ti)
                        {
                            const double tf = xt.tosFreqsHz[ti];
                            if (std::abs(tf - nc.f0) < 15.0)
                            {
                                continue;
                            }
                            const double chWDb = xt.tosChannelWeightsDb[ti];
                            if (chWDb <= -90.0)
                            {
                                continue;
                            }
                            const double baseDb = chWDb + keyOffDb;
                            const double dIdx = static_cast<double>(ti);
                            if (xt.directGainDb > -90.0 && tf >= 20.0 && tf < nyqXt)
                            {
                                const double amp = nc.steadyRms * std::pow(10.0, (xt.directGainDb + baseDb) / 20.0) * invH0;
                                pushLine(xtLinePool_, tf, amp, 0.37 * dIdx);
                            }
                            const double fD = std::abs(tf - nc.f0);
                            if (xt.im2DiffGainDb > -90.0 && fD >= 20.0 && fD < nyqXt)
                            {
                                const double amp = nc.steadyRms * std::pow(10.0, (xt.im2DiffGainDb + baseDb) / 20.0) * invH0;
                                pushLine(xtLinePool_, fD, amp, 1.13 * dIdx);
                            }
                            const double fH2d = std::abs(tf - 2.0 * nc.f0);
                            if (xt.im2H2DiffGainDb > -90.0 && fH2d >= 20.0 && fH2d < nyqXt)
                            {
                                const double amp = nc.steadyRms * std::pow(10.0, (xt.im2H2DiffGainDb + baseDb) / 20.0) * invH0;
                                pushLine(xtLinePool_, fH2d, amp, 1.61 * dIdx);
                            }
                            const double fM = std::abs(2.0 * nc.f0 - tf);
                            if (xt.im3MirrorGainDb > -90.0 && fM >= 20.0 && fM < nyqXt)
                            {
                                const double amp = nc.steadyRms * std::pow(10.0, (xt.im3MirrorGainDb + baseDb) / 20.0) * invH0;
                                pushLine(xtLinePool_, fM, amp, 2.09 * dIdx);
                            }
                        }
                    }
                }
                nc.xtCount = static_cast<std::uint16_t>(xtLinePool_.size() - nc.xtOffset);
            }
        }
    }

    static void accumulateSineLinesBlock(const PrecomputedSineLine* lines,
                                         std::size_t count,
                                         double noteTimeStartS,
                                         const double* envBlock,
                                         double* dstBlock,
                                         int n) noexcept
    {
        constexpr double twoPi = 2.0 * std::numbers::pi;
        for (std::size_t li = 0; li < count; ++li)
        {
            const auto& ln = lines[li];
            const double ang0 = twoPi * ln.freqHz * noteTimeStartS + ln.ph0;
            double c = std::cos(ang0);
            double s = std::sin(ang0);
            const double dc = ln.dc;
            const double ds = ln.ds;
            const double amp = ln.amp;
            for (int i = 0; i < n; ++i)
            {
                dstBlock[i] += amp * s * envBlock[i];
                const double nc = c * dc - s * ds;
                const double ns = s * dc + c * ds;
                c = nc;
                s = ns;
            }
        }
    }

    void preparePedalTables(int midiNote) noexcept
    {
        const double fB = pedalVco_.noteFreq(midiNote, kPedalBourdon16V2.footageSemitones);
        pedalBourdonTable_.prepare(fB, kPedalBourdon16V2.weights.data(), kPedalBourdon16V2.numWeights,
                                   0.0, kPedalBourdon16V2.timeSkewUs, fs_, 19000.0);

        const double fF = pedalVco_.noteFreq(midiNote, kPedalMajorFlute8V2.footageSemitones);
        pedalFluteTable_.prepare(fF, kPedalMajorFlute8V2.weights.data(), kPedalMajorFlute8V2.numWeights,
                                 0.0, kPedalMajorFlute8V2.timeSkewUs, fs_, 19000.0);
        pedalTablesReady_ = true;
    }

    // Adds post-filter sub-octave & sub-footage bleed block using fast exact phasor rotation (zero per-sample sin/pow).
    void accumulatePostFilterBleedBlock(std::size_t vIdx,
                                        int midiNote,
                                        double f0,
                                        double h1Lin,
                                        double noteTimeStartS,
                                        const double* envBlock,
                                        double* dstBlock,
                                        int n) const noexcept
    {
        const auto& vs = kUpperLowerVoiceSpecs[vIdx];
        const double nyq = 0.46 * fs_;
        const int bid = halfoctBlockId(midiNote);
        const double dt = 1.0 / fs_;
        const double twoPi = 2.0 * std::numbers::pi;

        auto addLine = [&](double fr, double amp, double ph0) noexcept
        {
            const double ang0 = twoPi * fr * noteTimeStartS + ph0;
            const double dAng = twoPi * fr * dt;
            double c = std::cos(ang0);
            double s = std::sin(ang0);
            const double dc = std::cos(dAng);
            const double ds = std::sin(dAng);
            for (int i = 0; i < n; ++i)
            {
                dstBlock[i] += amp * s * envBlock[i];
                const double nc = c * dc - s * ds;
                const double ns = s * dc + c * ds;
                c = nc;
                s = ns;
            }
        };

        if (vs.subOctBleed.active)
        {
            for (std::size_t b = 0; b < vs.subOctBleed.numBlocks; ++b)
            {
                if (vs.subOctBleed.blocks[b].blockId == bid)
                {
                    const auto& bb = vs.subOctBleed.blocks[b];
                    for (std::size_t li = 0; li < bb.numLines; ++li)
                    {
                        const double fr = bb.lines[li].ratio * f0;
                        if (fr >= 20.0 && fr < nyq)
                        {
                            const double amp = h1Lin * std::pow(10.0, bb.lines[li].levelRelH1Db / 20.0);
                            addLine(fr, amp, 0.41 * static_cast<double>(li));
                        }
                    }
                    break;
                }
            }
        }

        if (vs.subFootageBleed.active)
        {
            for (std::size_t b = 0; b < vs.subFootageBleed.numBlocks; ++b)
            {
                if (vs.subFootageBleed.blocks[b].blockId == bid)
                {
                    const auto& sb = vs.subFootageBleed.blocks[b];
                    for (std::size_t ri = 0; ri < vs.subFootageBleed.numRatios; ++ri)
                    {
                        const double lvlDb = sb.levelsRelH1Db[ri];
                        if (lvlDb <= -110.0)
                        {
                            continue;
                        }
                        const double fr = vs.subFootageBleed.ratios[ri] * f0;
                        if (fr >= 40.0 && fr < 0.45 * fs_)
                        {
                            const double amp = h1Lin * std::pow(10.0, lvlDb / 20.0);
                            addLine(fr, amp, 0.7 * static_cast<double>(ri));
                        }
                    }
                    break;
                }
            }
        }
    }

    double evalTosCrosstalkPreFilter(std::size_t vIdx, int midiNote, int soundMidi, double f0,
                                     double ySteadyRms, double h0Mag, double noteTimeS) const noexcept
    {
        const auto& xt = kUpperLowerVoiceSpecs[vIdx].tosCrosstalk;
        if (!xt.active || xt.numTosChannels == 0 || ySteadyRms <= 1e-12)
        {
            return 0.0;
        }
        double keyOffDb = xt.globalTrimDb;
        if (xt.numActiveKeys > 0)
        {
            bool found = false;
            for (std::size_t k = 0; k < xt.numActiveKeys; ++k)
            {
                if (xt.activeKeys[k].playedMidi == midiNote)
                {
                    keyOffDb = xt.activeKeys[k].valueDb + xt.globalTrimDb;
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                return 0.0;
            }
        }
        else
        {
            if (soundMidi < xt.minSoundMidi
                && !(xt.activateOnCOctaves && ((midiNote % 12) == 0) && midiNote >= 84))
            {
                return 0.0;
            }
            const double octOff = static_cast<double>(soundMidi - xt.refSoundMidi) / 12.0;
            keyOffDb += xt.slopeDbPerOct * octOff;
        }

        const double nyq = 0.47 * fs_;
        double y = 0.0;
        for (std::size_t ti = 0; ti < xt.numTosChannels; ++ti)
        {
            const double tf = xt.tosFreqsHz[ti];
            if (std::abs(tf - f0) < 15.0)
            {
                continue;
            }
            const double chWDb = xt.tosChannelWeightsDb[ti];
            if (chWDb <= -90.0)
            {
                continue;
            }
            const double baseDb = chWDb + keyOffDb;
            const double dIdx = static_cast<double>(ti);
            if (xt.directGainDb > -90.0 && tf >= 20.0 && tf < nyq)
            {
                y += ySteadyRms * std::pow(10.0, (xt.directGainDb + baseDb) / 20.0)
                   * std::sin(2.0 * std::numbers::pi * tf * noteTimeS + 0.37 * dIdx);
            }
            const double fD = std::abs(tf - f0);
            if (xt.im2DiffGainDb > -90.0 && fD >= 20.0 && fD < nyq)
            {
                y += ySteadyRms * std::pow(10.0, (xt.im2DiffGainDb + baseDb) / 20.0)
                   * std::sin(2.0 * std::numbers::pi * fD * noteTimeS + 1.13 * dIdx);
            }
            const double fH2d = std::abs(tf - 2.0 * f0);
            if (xt.im2H2DiffGainDb > -90.0 && fH2d >= 20.0 && fH2d < nyq)
            {
                y += ySteadyRms * std::pow(10.0, (xt.im2H2DiffGainDb + baseDb) / 20.0)
                   * std::sin(2.0 * std::numbers::pi * fH2d * noteTimeS + 1.61 * dIdx);
            }
            const double fM = std::abs(2.0 * f0 - tf);
            if (xt.im3MirrorGainDb > -90.0 && fM >= 20.0 && fM < nyq)
            {
                y += ySteadyRms * std::pow(10.0, (xt.im3MirrorGainDb + baseDb) / 20.0)
                   * std::sin(2.0 * std::numbers::pi * fM * noteTimeS + 2.09 * dIdx);
            }
        }
        return y / std::max(h0Mag, 1e-4);
    }

    void configureMarimbaPair(double fBase, BiquadCascade<2>& flt8, BiquadCascade<2>& flt4) const noexcept
    {
        const double fRef = kMarimbaKTParams.fRefHz;
        const double fLim = std::max(20.0, fBase);
        const double octKey = std::log2(fLim / fRef);
        const double fc8 = std::min(0.45 * fs_,
            kMarimbaKTParams.fc0C4_8ftHz * std::pow(fLim / fRef, kMarimbaKTParams.keytrackAlpha));
        const double fc4 = std::min(0.45 * fs_, fc8 * kMarimbaKTParams.oct4CutoffRatio);
        const double qKt = kMarimbaKTParams.qKt;
        const double g8 = kMarimbaKTParams.filterGainDb + kMarimbaKTParams.source.keySlopeDbPerOct * octKey;
        const double g4 = g8 + kMarimbaKTParams.oct4GainDb;

        const std::array<FilterSectionSpec, 2> sec8 = {{
            FilterSectionSpec{FilterType::LP1, fc8, 0.70710678, 0.0},
            FilterSectionSpec{FilterType::LP2, fc8, qKt, 0.0},
        }};
        const std::array<FilterSectionSpec, 2> sec4 = {{
            FilterSectionSpec{FilterType::LP1, fc4, 0.70710678, 0.0},
            FilterSectionSpec{FilterType::LP2, fc4, qKt, 0.0},
        }};

        flt8.design(sec8, 2, g8, fs_);
        flt4.design(sec4, 2, g4, fs_);
    }

    void initMarimbaNoteFilters(UpperNoteState& slot, double fBase) noexcept
    {
        configureMarimbaPair(fBase, slot.marimbaFlt8, slot.marimbaFlt4);
        slot.marimbaFlt8.reset();
        slot.marimbaFlt4.reset();
        slot.marimbaFiltersReady = true;
    }

    static double smoothTabCurve(double g) noexcept
    {
        return g * g * (3.0 - 2.0 * g);
    }

    static double stepLinearGain(double g, double targetG, double step) noexcept
    {
        if (g < targetG)
        {
            return std::min(1.0, g + step);
        }
        if (g > targetG)
        {
            return std::max(0.0, g - step);
        }
        return g;
    }

    static void addSmoothedPreset(double* dst, const double* src, int n,
                                  double presetGain, bool targetOn,
                                  double& tabGain, double tabStep) noexcept
    {
        const double targetG = targetOn ? 1.0 : 0.0;
        double g = tabGain;
        for (int i = 0; i < n; ++i)
        {
            g = stepLinearGain(g, targetG, tabStep);
            dst[i] += src[i] * presetGain * smoothTabCurve(g);
        }
        tabGain = g;
    }

    double computeTargetTibiaLoadGain() const noexcept
    {
        if (!state_.tibiaBusLoadComp)
        {
            return 1.0;
        }
        int nUpperTibias = 0;
        for (std::size_t v = static_cast<std::size_t>(VoiceId::UpperTibia16);
             v <= static_cast<std::size_t>(VoiceId::UpperTibia2_23); ++v)
        {
            if (isVoiceTabActive(static_cast<VoiceId>(v)))
            {
                ++nUpperTibias;
            }
        }
        return 1.0 / (1.0 + 0.55 * static_cast<double>(std::max(0, nUpperTibias - 1)));
    }

    void snapTabGainsToState() noexcept
    {
        for (std::size_t v = 0; v < kNumVoices; ++v)
        {
            voiceTabGain_[v] = isVoiceTabActive(static_cast<VoiceId>(v)) ? 1.0 : 0.0;
        }
        presetTabGain_[0] = state_.presetPerc2_23 ? 1.0 : 0.0;
        presetTabGain_[1] = state_.presetPiano ? 1.0 : 0.0;
        presetTabGain_[2] = state_.presetHarpsichord ? 1.0 : 0.0;
        presetTabGain_[3] = state_.presetBanjo ? 1.0 : 0.0;
        presetTabGain_[4] = state_.presetMandolin ? 1.0 : 0.0;
        presetTabGain_[5] = state_.presetMarimba ? 1.0 : 0.0;
        presetTabGain_[6] = state_.presetWowTrumpet ? 1.0 : 0.0;
        tibiaLoadGainSmooth_ = computeTargetTibiaLoadGain();
    }

    bool isVoiceTabActive(VoiceId id) const noexcept
    {
        const std::size_t vi = static_cast<std::size_t>(id);
        if (vi < kNumUpperVoices && state_.organSilent)
        {
            return false;
        }
        switch (id)
        {
            case VoiceId::UpperTibia16:     return state_.upperTibia16;
            case VoiceId::UpperTibia8:      return state_.upperTibia8;
            case VoiceId::UpperTibia4:      return state_.upperTibia4;
            case VoiceId::UpperTibia2_23:   return state_.upperTibia2_23;
            case VoiceId::UpperDiapason8:   return state_.upperDiapason8;
            case VoiceId::UpperString16:    return state_.upperString16;
            case VoiceId::UpperString8:     return state_.upperString8;
            case VoiceId::UpperString4:     return state_.upperString4;
            case VoiceId::UpperOboe8:       return state_.upperOboe8;
            case VoiceId::UpperClarinet8:   return state_.upperClarinet8;
            case VoiceId::LowerTibia8:      return state_.lowerTibia8;
            case VoiceId::LowerTibia4:      return state_.lowerTibia4;
            case VoiceId::LowerDiapason8:   return state_.lowerDiapason8;
            case VoiceId::LowerString8:     return state_.lowerString8;
            case VoiceId::LowerHorn8:       return state_.lowerHorn8;
            case VoiceId::LowerString4:     return state_.lowerString4;
            case VoiceId::PedalBourdon16:   return state_.pedalBourdon16;
            case VoiceId::PedalMajorFlute8: return state_.pedalMajorFlute8;
            case VoiceId::PedalStringBass:  return state_.pedalStringBass;
            case VoiceId::Count:            return false;
        }
        return false;
    }

    void processSubBlock(int n, const ke310::rhythmbox::HostTransportInfo& host) noexcept
    {
        const KE310State& st = state_;
        const bool pPerc = st.presetPerc2_23;
        const bool pPiano = st.presetPiano;
        const bool pHarpsi = st.presetHarpsichord;
        const bool pBanjo = st.presetBanjo;
        const bool pMandolin = st.presetMandolin;
        const bool pMarimba = st.presetMarimba;
        const bool pWow = st.presetWowTrumpet;
        const bool pianoHarpsiTakeover = (pPiano || pHarpsi);

        const bool effVibrato = st.vibrato && !pianoHarpsiTakeover;
        const bool effDelayVibrato = st.delayVibrato && !pianoHarpsiTakeover;
        vibratoLfo_.processBlock(n, effVibrato, st.vibratoFast, effDelayVibrato, anyKeyHeld(),
                                 pitchMult_.data(), vibAm_.data());

        const double tabStep = 1.0 / std::max(1.0, kTabFadeS * fs_);
        std::array<bool, kNumVoices> voiceActive{};
        std::array<bool, kNumVoices> voiceRunning{};
        for (std::size_t v = 0; v < kNumVoices; ++v)
        {
            voiceActive[v] = isVoiceTabActive(static_cast<VoiceId>(v));
            voiceRunning[v] = voiceActive[v] || (voiceTabGain_[v] > 0.0);
        }

        // Clear only active Upper/Lower block buses + step/post-bleed accumulators
        for (std::size_t v = 0; v < kNumUpperLowerVoices; ++v)
        {
            if (!voiceRunning[v])
            {
                continue;
            }
            const auto& vs = kUpperLowerVoiceSpecs[v];
            for (std::size_t b = 0; b < vs.numBlocks; ++b)
            {
                ulBlockBufs_[v][b].fill(0.0);
                if (vs.keyingStep.active && std::abs(vs.keyingStep.dcPreRelOsc) > 1e-9)
                {
                    ulPreStepBufs_[v][b].fill(0.0);
                }
            }
            ulPostBleedBufs_[v].fill(0.0);
            ulBusStepBufs_[v].fill(0.0);
            ulMidStepBufs_[v].fill(0.0);
        }

        std::array<bool, 7> pOn = {{pPerc, pPiano, pHarpsi, pBanjo, pMandolin, pMarimba, pWow}};
        std::array<bool, 7> presetRunning{};
        for (std::size_t p = 0; p < 7; ++p)
        {
            presetRunning[p] = pOn[p] || (presetTabGain_[p] > 0.0);
            if (presetRunning[p])
            {
                presetBufs_[p].fill(0.0);
            }
        }

        // Repeat & Marimba Dual-VCA clocks (exp58)
        const double repHz = repeatHz();
        bool anyUpperHeld = false;
        bool anyUpperActive = false;
        const bool upperSustActive = (st.upperSustain || st.kneeSustain);
        for (const auto& u : upperNotes_)
        {
            if (u.active)
            {
                if (u.held)
                {
                    anyUpperHeld = true;
                    anyUpperActive = true;
                    break;
                }
                if (u.env84 > 1e-5)
                {
                    anyUpperActive = true;
                }
            }
        }
        const bool keepRepeatPulsing = anyUpperHeld || (upperSustActive && anyUpperActive);

        repPulseBanjo_.fill(0.0);
        repPulseMandolin_.fill(0.0);
        marimbaEnv8_.fill(0.0);
        marimbaEnv4_.fill(0.0);

        if ((presetRunning[3] || presetRunning[4]) && (keepRepeatPulsing || repRcBanjo_ > 1e-6 || repRcMandolin_ > 1e-6))
        {
            const double incRep = repHz / fs_;
            const double periodS = 1.0 / std::max(1.0, repHz);
            const double gateDur = std::min(0.0028, 0.22 * periodS);
            const double cAtk = std::exp(-1.0 / (0.0014 * fs_));
            const double cDecB = std::exp(-1.0 / (0.0393 * fs_));
            const double cDecM = std::exp(-1.0 / (0.0376 * fs_));
            double ph = repeatPhase_;
            double rcB = repRcBanjo_;
            double rcM = repRcMandolin_;
            for (int i = 0; i < n; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                if (keepRepeatPulsing)
                {
                    const double tInP = ph * periodS;
                    const bool gateOn = (tInP < gateDur);
                    rcB = gateOn ? (1.0 + cAtk * (rcB - 1.0)) : (rcB * cDecB);
                    rcM = gateOn ? (1.0 + cAtk * (rcM - 1.0)) : (rcM * cDecM);
                    ph += incRep;
                    if (ph >= 1.0)
                    {
                        ph -= 1.0;
                    }
                }
                else
                {
                    rcB *= cDecB;
                    rcM *= cDecM;
                }
                repPulseBanjo_[si] = rcB;
                repPulseMandolin_[si] = rcM;
            }
            if (keepRepeatPulsing && !presetRunning[5])
            {
                repeatPhase_ = ph;
            }
            repRcBanjo_ = rcB;
            repRcMandolin_ = rcM;
        }

        if (presetRunning[5] && (keepRepeatPulsing || marimbaRc8_ > 1e-6 || marimbaRc4_ > 1e-6))
        {
            const double periodCyc = 1.0 / std::max(1.0, repHz);
            const double incM = repHz / fs_;
            const double durOn = std::min(kMarimbaKTParams.gateOnMs * 1e-3, 0.22 * periodCyc);
            const double off4 = kMarimbaKTParams.oct4PhaseOffset * periodCyc;
            const double cA = std::exp(-1.0 / (kMarimbaKTParams.tauAtkMs * 1e-3 * fs_));
            const double cR = std::exp(-1.0 / (kMarimbaKTParams.tauRelMs * 1e-3 * fs_));
            const double drive = kMarimbaKTParams.vcaTanhDrive;
            const double td = std::tanh(drive);
            const double flk = kMarimbaKTParams.vcaHoldFloor;
            double phM = repeatPhase_;
            double rc8 = marimbaRc8_;
            double rc4 = marimbaRc4_;

            for (int i = 0; i < n; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                if (keepRepeatPulsing)
                {
                    const double tCyc = phM * periodCyc;
                    const bool g8 = (tCyc >= 0.0 && tCyc < durOn);
                    const bool g4 = (tCyc >= off4 && tCyc < off4 + durOn);
                    rc8 = g8 ? (1.0 + cA * (rc8 - 1.0)) : (cR * rc8);
                    rc4 = g4 ? (1.0 + cA * (rc4 - 1.0)) : (cR * rc4);
                    marimbaEnv8_[si] = flk + (1.0 - flk) * (std::tanh(drive * rc8) / td);
                    marimbaEnv4_[si] = flk + (1.0 - flk) * (std::tanh(drive * rc4) / td);
                    phM += incM;
                    if (phM >= 1.0)
                    {
                        phM -= 1.0;
                    }
                }
                else
                {
                    rc8 *= cR;
                    rc4 *= cR;
                    marimbaEnv8_[si] = std::tanh(drive * rc8) / td;
                    marimbaEnv4_[si] = std::tanh(drive * rc4) / td;
                }
            }
            if (keepRepeatPulsing)
            {
                repeatPhase_ = phM;
            }
            marimbaRc8_ = rc8;
            marimbaRc4_ = rc4;
        }

        const double tau84Atk = 0.0042;
        const double tau84Rel = upperSustActive
                                  ? (0.018 + std::pow(st.upperSustainTime, 1.6) * 1.78)
                                  : 0.018;
        const double coeffPianoAtk = std::exp(-1.0 / (0.0045 * fs_));
        const double tauPerc = percusDecayTauForParam(st.percusDecay); // exp60
        const double cPercAtk = std::exp(-1.0 / (0.0035 * fs_));
        const double cPercDec = std::exp(-1.0 / (tauPerc * fs_));
        const double invFs = 1.0 / fs_;
        const double twoPi = 2.0 * std::numbers::pi;

        const bool anyUpperPresetRunning = presetRunning[0] || presetRunning[1] || presetRunning[2]
                                        || presetRunning[3] || presetRunning[4] || presetRunning[5] || presetRunning[6];
        bool anyUpperOrganRunning = false;
        for (std::size_t v = 0; v < kNumUpperVoices; ++v)
        {
            if (voiceRunning[v])
            {
                anyUpperOrganRunning = true;
                break;
            }
        }

        // --- Process Upper Manual Notes ---
        for (int midi = 0; midi < 128; ++midi)
        {
            auto& nst = upperNotes_[static_cast<std::size_t>(midi)];
            if (!nst.active)
            {
                continue;
            }

            const double fBase = tos_.noteFreq(midi);

            // 1) Upper 8'/4' Sustain Envelope (for preserved v1 Presets & Piano/Harpsichord takeover)
            if (pianoHarpsiTakeover)
            {
                const double tauDec = pianoHarpsiTau(midi, pHarpsi);
                if (nst.held && !nst.env84DecayPhase)
                {
                    const double cDec = std::exp(-1.0 / (tauDec * fs_));
                    double e = nst.env84;
                    bool dec = nst.env84DecayPhase;
                    for (int i = 0; i < n; ++i)
                    {
                        if (!dec)
                        {
                            e = 1.0 + coeffPianoAtk * (e - 1.0);
                            if (e >= 0.96)
                            {
                                dec = true;
                            }
                        }
                        else
                        {
                            e *= cDec;
                        }
                        env84_[static_cast<std::size_t>(i)] = e;
                    }
                    nst.env84 = e;
                    nst.env84DecayPhase = dec;
                }
                else
                {
                    const double tauEff = nst.held
                                            ? tauDec
                                            : (upperSustActive ? std::max(0.035, tau84Rel)
                                                               : std::min(tauDec, 0.035));
                    nst.env84 = expStepEnv(nst.env84, 0.0, tauEff, env84_.data(), n);
                }
            }
            else
            {
                nst.env84 = expStepEnv(nst.env84, nst.held ? 1.0 : 0.0, nst.held ? tau84Atk : tau84Rel, env84_.data(), n);
            }

            // 2) v2 Upper Organ Voices (exp44)
            bool anyV2Active = false;
            if (anyUpperOrganRunning)
            {
                for (std::size_t v = 0; v < kNumUpperVoices; ++v)
                {
                    if (!voiceRunning[v])
                    {
                        continue;
                    }
                    const auto& vs = kUpperLowerVoiceSpecs[v];
                    const bool isCached = (midi >= kCacheMinMidi && midi <= kCacheMaxMidi);
                    const CachedV2NoteData* ncPtr = nullptr;
                    const float* wtPtr = nullptr;
                    std::size_t bi = 0;
                    const int soundMidi = midi + vs.footageSemitones;
                    double f0 = 0.0;
                    double h1Lin = 0.0;
                    double h0Mag = 1.0;
                    double ySteadyRms = 0.0;
                    double rawSteadyRms = 0.0;
                    std::size_t effMaxH = 1;
                    if (isCached)
                    {
                        const std::size_t cIdx = v * kCacheNumMidi + static_cast<std::size_t>(midi - kCacheMinMidi);
                        ncPtr = &noteCache_[cIdx];
                        wtPtr = waveTablePool_.data() + cIdx * BandlimitedStaircaseTable::kWaveTableStride;
                        bi = ncPtr->blockIdx;
                        f0 = ncPtr->f0;
                        h1Lin = ncPtr->h1Lin;
                        h0Mag = ncPtr->h0Mag;
                        ySteadyRms = ncPtr->steadyRms;
                        rawSteadyRms = ncPtr->rawRms;
                        effMaxH = ncPtr->effMaxH;
                    }
                    else
                    {
                        if (!nst.v2TableReady[v])
                        {
                            prepareV2NoteCache(v, midi, scratchTable_, nst.v2H1Lin[v], nst.v2H0Mag[v],
                                               nst.v2SteadyRms[v], nst.v2RawRms[v], nst.v2EffMaxH[v], nst.v2TableReady[v]);
                        }
                        else
                        {
                            prepareVoiceTable(v, midi, scratchTable_);
                        }
                        bi = findBlockIndex(v, midi);
                        f0 = tos_.noteFreq(soundMidi);
                        h1Lin = nst.v2H1Lin[v];
                        h0Mag = nst.v2H0Mag[v];
                        ySteadyRms = nst.v2SteadyRms[v];
                        rawSteadyRms = nst.v2RawRms[v];
                        effMaxH = st.rawCalibrationGain ? scratchTable_.maxHarmonic() : nst.v2EffMaxH[v];
                    }
                    const bool hasPreStep = st.enableKeyingTransients && vs.keyingStep.active
                                         && (std::abs(vs.keyingStep.dcPreRelOsc) > 1e-9);
                    const bool hasBusStep = st.enableKeyingTransients && vs.keyingStep.active
                                         && (std::abs(vs.keyingStep.dcBusRelSteady) > 1e-9);
                    const bool hasMidStep = st.enableKeyingTransients && vs.keyingStep.active
                                         && (std::abs(vs.keyingStep.dcMidRelSteady) > 1e-9);
                    const bool doPostBleed = st.enableSubOctBleed && (vs.subOctBleed.active || vs.subFootageBleed.active);
                    const bool doXt = st.enableCrosstalk && vs.tosCrosstalk.active;

                    const double relMs = (vs.sustainBus && upperSustActive)
                                           ? (tau84Rel * 1000.0)
                                           : vs.tauReleaseMs;
                    const bool useTakeoverEnv = (vs.sustainBus && pianoHarpsiTakeover);

                    double ph = nst.v2Phase[v];
                    double noteT = nst.noteAgeS;
                    auto& envObj = nst.v2Env[v];
                    double* blkDst = ulBlockBufs_[v][bi].data();
                    double* preDst = ulPreStepBufs_[v][bi].data();
                    double* postDst = ulPostBleedBufs_[v].data();
                    double* busDst = ulBusStepBufs_[v].data();
                    double* midDst = ulMidStepBufs_[v].data();

                    const double tauA = std::max(0.00015, vs.tauAttackMs * 1e-3);
                    const double tauR = std::max(0.00015, relMs * 1e-3);
                    const double tauM = std::max(0.00015, vs.keyingStep.midTauMs * 1e-3);
                    const double xA = invFs / tauA;
                    const double cA = std::exp(-xA);
                    const double cR = std::exp(-invFs / tauR);
                    const double cM = std::exp(-invFs / tauM);

                    for (int i = 0; i < n; ++i)
                    {
                        const std::size_t si = static_cast<std::size_t>(i);
                        double duOn = 0.0, duOff = 0.0, duMidOn = 0.0, duMidOff = 0.0;
                        const double gRaw = envObj.stepCoeff(xA, cA, cR, cM, duOn, duOff, duMidOn, duMidOff);
                        const double g = useTakeoverEnv ? env84_[si] : gRaw;
                        noteEnvScratch_[si] = g;
                        const double osc = isCached
                                             ? BandlimitedStaircaseTable::evalWavetableCubic(wtPtr, ph)
                                             : scratchTable_.evalChebyshev(twoPi * ph, effMaxH);
                        double preSig = osc * g;
                        if (doXt && !isCached)
                        {
                            preSig += evalTosCrosstalkPreFilter(v, midi, soundMidi, f0, ySteadyRms, h0Mag, noteT) * g;
                        }
                        blkDst[si] += preSig;

                        if (hasPreStep)
                        {
                            preDst[si] += vs.keyingStep.dcPreRelOsc * rawSteadyRms
                                        * (duOn - vs.keyingStep.dcPreOffScale * duOff);
                        }
                        if (hasBusStep)
                        {
                            busDst[si] += vs.keyingStep.dcBusRelSteady * ySteadyRms
                                        * (duOn - vs.keyingStep.busOffScale * duOff);
                        }
                        if (hasMidStep)
                        {
                            midDst[si] += vs.keyingStep.dcMidRelSteady * ySteadyRms
                                        * (duMidOn - vs.keyingStep.midOffScale * duMidOff);
                        }

                        ph = wrap01(ph + (f0 * pitchMult_[si]) * invFs);
                        noteT += invFs;
                    }
                    if (doXt && isCached && ncPtr->xtCount > 0)
                    {
                        accumulateSineLinesBlock(xtLinePool_.data() + ncPtr->xtOffset, ncPtr->xtCount,
                                                 nst.noteAgeS, noteEnvScratch_.data(), blkDst, n);
                    }
                    if (doPostBleed)
                    {
                        if (isCached && ncPtr->bleedCount > 0)
                        {
                            accumulateSineLinesBlock(bleedLinePool_.data() + ncPtr->bleedOffset, ncPtr->bleedCount,
                                                     nst.noteAgeS, noteEnvScratch_.data(), postDst, n);
                        }
                        else if (!isCached)
                        {
                            accumulatePostFilterBleedBlock(v, midi, f0, h1Lin, nst.noteAgeS, noteEnvScratch_.data(), postDst, n);
                        }
                    }
                    nst.v2Phase[v] = ph;
                    if (envObj.env > 1e-6 || (useTakeoverEnv && nst.env84 > 1e-5))
                    {
                        anyV2Active = true;
                    }
                }
            }

            // 3) Preserved v1 Upper Presets
            if (anyUpperPresetRunning)
            {
                bool runPerc = (presetRunning[0] && nst.percActive);
                if (runPerc)
                {
                    double e = nst.envPerc;
                    bool gate = nst.percGateOpen;
                    for (int i = 0; i < n; ++i)
                    {
                        if (gate)
                        {
                            e = 1.0 + cPercAtk * (e - 1.0);
                            if (e >= 0.96)
                            {
                                gate = false;
                            }
                        }
                        else
                        {
                            e *= cPercDec;
                        }
                        envPerc_[static_cast<std::size_t>(i)] = e;
                    }
                    nst.envPerc = e;
                    nst.percGateOpen = gate;
                    if (!nst.held)
                    {
                        for (int i = 0; i < n; ++i)
                        {
                            envPerc_[static_cast<std::size_t>(i)] *= std::exp(-static_cast<double>(i) / (0.020 * fs_));
                        }
                        nst.envPerc = envPerc_[static_cast<std::size_t>(n - 1)];
                    }
                    if (nst.envPerc < 1e-5 && !nst.percGateOpen)
                    {
                        nst.percActive = false;
                    }
                }

                const double f223 = tos_.noteFreq(midi + 19);
                if (presetRunning[5] && (!nst.marimbaFiltersReady))
                {
                    initMarimbaNoteFilters(nst, fBase);
                }

                double ph16 = nst.phase16;
                double ph223 = nst.phase223;
                for (int i = 0; i < n; ++i)
                {
                    const std::size_t si = static_cast<std::size_t>(i);
                    const double pm = pitchMult_[si];
                    const double dt8 = (fBase * pm) * invFs;
                    const double dt16 = 0.5 * dt8;
                    ph16 = wrap01(ph16 + dt16);
                    const double ph8 = wrap01(2.0 * ph16);
                    const double ph4 = wrap01(4.0 * ph16);

                    if (runPerc)
                    {
                        const auto& ps = kFixedPresetSpecs[static_cast<std::size_t>(FixedPresetId::Perc2_23)];
                        const double dtP = (f223 * pm) * invFs;
                        const double w = staircaseWave(ph223, dtP, ps.source, fs_);
                        presetBufs_[0][si] += w * envPerc_[si] * keySlopeGain(ps.source, f223);
                    }
                    if (presetRunning[1])
                    {
                        const auto& ps = kFixedPresetSpecs[static_cast<std::size_t>(FixedPresetId::Piano)];
                        const double w = staircaseWave(ph8, dt8, ps.source, fs_);
                        presetBufs_[1][si] += w * env84_[si] * keySlopeGain(ps.source, fBase);
                    }
                    if (presetRunning[2])
                    {
                        const auto& ps = kFixedPresetSpecs[static_cast<std::size_t>(FixedPresetId::Harpsichord)];
                        const double w = staircaseWave(ph8, dt8, ps.source, fs_);
                        presetBufs_[2][si] += w * env84_[si] * keySlopeGain(ps.source, fBase);
                    }
                    if (presetRunning[3])
                    {
                        const auto& ps = kFixedPresetSpecs[static_cast<std::size_t>(FixedPresetId::Banjo)];
                        const double w = staircaseWave(ph8, dt8, ps.source, fs_);
                        presetBufs_[3][si] += w * repPulseBanjo_[si] * env84_[si] * keySlopeGain(ps.source, fBase);
                    }
                    if (presetRunning[4])
                    {
                        const auto& ps = kFixedPresetSpecs[static_cast<std::size_t>(FixedPresetId::Mandolin)];
                        const double w = staircaseWave(ph8, dt8, ps.source, fs_);
                        presetBufs_[4][si] += w * repPulseMandolin_[si] * env84_[si] * keySlopeGain(ps.source, fBase);
                    }
                    if (presetRunning[5])
                    {
                        const double w8 = staircaseWave(ph8, dt8, kMarimbaKTParams.source, fs_);
                        const double w4 = staircaseWave(ph4, 2.0 * dt8, kMarimbaKTParams.source, fs_);
                        const double yM = nst.marimbaFlt8.processSample(w8 * marimbaEnv8_[si])
                                        + nst.marimbaFlt4.processSample(w4 * marimbaEnv4_[si]);
                        presetBufs_[5][si] += yM * env84_[si];
                    }
                    if (presetRunning[6])
                    {
                        const double w = staircaseWave(ph8, dt8, kWowTrumpetParams.source, fs_);
                        presetBufs_[6][si] += w * env84_[si] * keySlopeGain(kWowTrumpetParams.source, fBase);
                    }
                    if (runPerc)
                    {
                        ph223 = wrap01(ph223 + (f223 * pm) * invFs);
                    }
                }
                nst.phase16 = ph16;
                nst.phase223 = ph223;
            }

            nst.noteAgeS += static_cast<double>(n) * invFs;
            if (!nst.held && !anyV2Active && nst.env84 < 1e-5 && nst.envPerc < 1e-5)
            {
                nst.active = false;
                nst.marimbaFiltersReady = false;
            }
        }

        // --- Process Lower Manual Notes (v2 exp44) ---
        bool anyLowerOrganRunning = false;
        for (std::size_t v = kNumUpperVoices; v < kNumUpperLowerVoices; ++v)
        {
            if (voiceRunning[v])
            {
                anyLowerOrganRunning = true;
                break;
            }
        }

        for (int midi = 0; midi < 128; ++midi)
        {
            auto& nst = lowerNotes_[static_cast<std::size_t>(midi)];
            if (!nst.active)
            {
                continue;
            }
            bool anyV2Active = false;
            if (anyLowerOrganRunning)
            {
                for (std::size_t lv = 0; lv < kNumLowerVoices; ++lv)
                {
                    const std::size_t v = kNumUpperVoices + lv;
                    if (!voiceRunning[v])
                    {
                        continue;
                    }
                    const auto& vs = kUpperLowerVoiceSpecs[v];
                    const bool isCached = (midi >= kCacheMinMidi && midi <= kCacheMaxMidi);
                    const CachedV2NoteData* ncPtr = nullptr;
                    const float* wtPtr = nullptr;
                    std::size_t bi = 0;
                    const int soundMidi = midi + vs.footageSemitones;
                    double f0 = 0.0;
                    double h1Lin = 0.0;
                    double h0Mag = 1.0;
                    double ySteadyRms = 0.0;
                    double rawSteadyRms = 0.0;
                    std::size_t effMaxH = 1;
                    if (isCached)
                    {
                        const std::size_t cIdx = v * kCacheNumMidi + static_cast<std::size_t>(midi - kCacheMinMidi);
                        ncPtr = &noteCache_[cIdx];
                        wtPtr = waveTablePool_.data() + cIdx * BandlimitedStaircaseTable::kWaveTableStride;
                        bi = ncPtr->blockIdx;
                        f0 = ncPtr->f0;
                        h1Lin = ncPtr->h1Lin;
                        h0Mag = ncPtr->h0Mag;
                        ySteadyRms = ncPtr->steadyRms;
                        rawSteadyRms = ncPtr->rawRms;
                        effMaxH = ncPtr->effMaxH;
                    }
                    else
                    {
                        if (!nst.v2TableReady[lv])
                        {
                            prepareV2NoteCache(v, midi, scratchTable_, nst.v2H1Lin[lv], nst.v2H0Mag[lv],
                                               nst.v2SteadyRms[lv], nst.v2RawRms[lv], nst.v2EffMaxH[lv], nst.v2TableReady[lv]);
                        }
                        else
                        {
                            prepareVoiceTable(v, midi, scratchTable_);
                        }
                        bi = findBlockIndex(v, midi);
                        f0 = tos_.noteFreq(soundMidi);
                        h1Lin = nst.v2H1Lin[lv];
                        h0Mag = nst.v2H0Mag[lv];
                        ySteadyRms = nst.v2SteadyRms[lv];
                        rawSteadyRms = nst.v2RawRms[lv];
                        effMaxH = st.rawCalibrationGain ? scratchTable_.maxHarmonic() : nst.v2EffMaxH[lv];
                    }
                    const bool hasPreStep = st.enableKeyingTransients && vs.keyingStep.active
                                         && (std::abs(vs.keyingStep.dcPreRelOsc) > 1e-9);
                    const bool hasBusStep = st.enableKeyingTransients && vs.keyingStep.active
                                         && (std::abs(vs.keyingStep.dcBusRelSteady) > 1e-9);
                    const bool hasMidStep = st.enableKeyingTransients && vs.keyingStep.active
                                         && (std::abs(vs.keyingStep.dcMidRelSteady) > 1e-9);
                    const bool doPostBleed = st.enableSubOctBleed && (vs.subOctBleed.active || vs.subFootageBleed.active);
                    const bool doXt = st.enableCrosstalk && vs.tosCrosstalk.active;

                    double ph = nst.v2Phase[lv];
                    double noteT = nst.noteAgeS;
                    auto& envObj = nst.v2Env[lv];
                    double* blkDst = ulBlockBufs_[v][bi].data();
                    double* preDst = ulPreStepBufs_[v][bi].data();
                    double* postDst = ulPostBleedBufs_[v].data();
                    double* busDst = ulBusStepBufs_[v].data();
                    double* midDst = ulMidStepBufs_[v].data();
                    const double lvVol = lowerVolumeGainForParam(st.lowerVolume);

                    const double tauA = std::max(0.00015, vs.tauAttackMs * 1e-3);
                    const double tauR = std::max(0.00015, vs.tauReleaseMs * 1e-3);
                    const double tauM = std::max(0.00015, vs.keyingStep.midTauMs * 1e-3);
                    const double xA = invFs / tauA;
                    const double cA = std::exp(-xA);
                    const double cR = std::exp(-invFs / tauR);
                    const double cM = std::exp(-invFs / tauM);

                    for (int i = 0; i < n; ++i)
                    {
                        const std::size_t si = static_cast<std::size_t>(i);
                        double duOn = 0.0, duOff = 0.0, duMidOn = 0.0, duMidOff = 0.0;
                        const double g = envObj.stepCoeff(xA, cA, cR, cM, duOn, duOff, duMidOn, duMidOff) * lvVol;
                        noteEnvScratch_[si] = g;
                        const double osc = isCached
                                             ? BandlimitedStaircaseTable::evalWavetableCubic(wtPtr, ph)
                                             : scratchTable_.evalChebyshev(twoPi * ph, effMaxH);
                        double preSig = osc * g;
                        if (doXt && !isCached)
                        {
                            preSig += evalTosCrosstalkPreFilter(v, midi, soundMidi, f0, ySteadyRms, h0Mag, noteT) * g;
                        }
                        blkDst[si] += preSig;

                        if (hasPreStep)
                        {
                            preDst[si] += vs.keyingStep.dcPreRelOsc * rawSteadyRms * lvVol
                                        * (duOn - vs.keyingStep.dcPreOffScale * duOff);
                        }
                        if (hasBusStep)
                        {
                            busDst[si] += vs.keyingStep.dcBusRelSteady * ySteadyRms * lvVol
                                        * (duOn - vs.keyingStep.busOffScale * duOff);
                        }
                        if (hasMidStep)
                        {
                            midDst[si] += vs.keyingStep.dcMidRelSteady * ySteadyRms * lvVol
                                        * (duMidOn - vs.keyingStep.midOffScale * duMidOff);
                        }

                        ph = wrap01(ph + (f0 * pitchMult_[si]) * invFs);
                        noteT += invFs;
                    }
                    if (doXt && isCached && ncPtr->xtCount > 0)
                    {
                        accumulateSineLinesBlock(xtLinePool_.data() + ncPtr->xtOffset, ncPtr->xtCount,
                                                 nst.noteAgeS, noteEnvScratch_.data(), blkDst, n);
                    }
                    if (doPostBleed)
                    {
                        if (isCached && ncPtr->bleedCount > 0)
                        {
                            accumulateSineLinesBlock(bleedLinePool_.data() + ncPtr->bleedOffset, ncPtr->bleedCount,
                                                     nst.noteAgeS, noteEnvScratch_.data(), postDst, n);
                        }
                        else if (!isCached)
                        {
                            accumulatePostFilterBleedBlock(v, midi, f0, h1Lin, nst.noteAgeS, noteEnvScratch_.data(), postDst, n);
                        }
                    }
                    nst.v2Phase[lv] = ph;
                    if (envObj.env > 1e-6)
                    {
                        anyV2Active = true;
                    }
                }
            }
            nst.noteAgeS += static_cast<double>(n) * invFs;
            if (!nst.held && !anyV2Active)
            {
                nst.active = false;
            }
        }

        // --- Process Pedal (v2 exp51: Monophonic Low-Note Priority + Shared Sustain RC + String Bass ODE) ---
        const bool runPedalBourdon = voiceRunning[static_cast<std::size_t>(VoiceId::PedalBourdon16)];
        const bool runPedalFlute = voiceRunning[static_cast<std::size_t>(VoiceId::PedalMajorFlute8)];
        const bool runPedalSb = voiceRunning[static_cast<std::size_t>(VoiceId::PedalStringBass)];

        pedalBourdonBuf_.fill(0.0);
        pedalFluteBuf_.fill(0.0);
        pedalSbBuf_.fill(0.0);

        const bool pedalHasSignal = (pedalActiveMidi_ >= 0) && (runPedalBourdon || runPedalFlute || runPedalSb);
        if (pedalHasSignal)
        {
            if (!pedalTablesReady_)
            {
                preparePedalTables(pedalActiveMidi_);
            }
            const double fF = pedalVco_.noteFreq(pedalActiveMidi_, kPedalMajorFlute8V2.footageSemitones);
            const double f16Bleed = 0.5 * fF;
            const double bleedAmp = (4.0 / std::numbers::pi) * std::pow(10.0, kPedalMajorFlute8V2.bleed16.bleedGainRelH1Db / 20.0);
            const int maxBleedK = std::min(63, static_cast<int>(std::floor(0.46 * fs_ / std::max(f16Bleed, 1.0))));
            const double bRawRms = pedalBourdonTable_.rawSteadyRms();
            const double fRawRms = pedalFluteTable_.rawSteadyRms();
            const bool doPreB = st.enableKeyingTransients && kPedalBourdon16V2.keyingStep.active
                             && (std::abs(kPedalBourdon16V2.keyingStep.dcPreRelOsc) > 1e-9);
            const bool doPreF = st.enableKeyingTransients && kPedalMajorFlute8V2.keyingStep.active
                             && (std::abs(kPedalMajorFlute8V2.keyingStep.dcPreRelOsc) > 1e-9);
            const bool doFluteBleed = st.enableSubOctBleed && kPedalMajorFlute8V2.bleed16.active && (f16Bleed < 0.46 * fs_);

            const double pedVolGain = pedalVolumeGainForParam(st.pedalVolume);
            const double sbRuntimeTrim = st.rawCalibrationGain ? 1.0 : kVolumeBalanceParams.pedalStringBassRuntimeTrimLin;
            // Single shared digital divider phase in [0, 2) cycles = [0, 4*pi) rad.
            // Pedal uses its own ~66.15 kHz clock independent of OSC-07 main TOS, so vibrato pitchMult_ does NOT apply.
            double ph8 = pedalPhase8_;

            for (int i = 0; i < n; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                const double ph8Rad = twoPi * ph8;
                const double ph16Rad = 0.5 * ph8Rad;

                double duOnB = 0.0, duOffB = 0.0, dmOnB = 0.0, dmOffB = 0.0;
                double duOnF = 0.0, duOffF = 0.0, dmOnF = 0.0, dmOffF = 0.0;
                const double gGateB = pedalBourdonEnv_.step(fs_, kPedalBourdon16V2.tauAttackMs, kPedalBourdon16V2.tauReleaseMs,
                                                            duOnB, duOffB, 0.6, dmOnB, dmOffB);
                const double gGateF = pedalFluteEnv_.step(fs_, kPedalMajorFlute8V2.tauAttackMs, kPedalMajorFlute8V2.tauReleaseMs,
                                                          duOnF, duOffF, 0.6, dmOnF, dmOffF);
                const double gSust = pedalSustEnv_.step(pedalHeld_, st.pedalSustain, st.pedalSustainTime,
                                                        fs_, kPedalSustainV2.tauAttackMs);

                if (runPedalBourdon)
                {
                    const double gB = st.pedalSustain ? gSust : gGateB;
                    double yB = pedalBourdonFilter_.processSample(pedalBourdonTable_.evalChebyshev(ph16Rad) * gB);
                    if (doPreB)
                    {
                        const double ds = kPedalBourdon16V2.keyingStep.dcPreRelOsc * bRawRms
                                        * (duOnB - kPedalBourdon16V2.keyingStep.dcPreOffScale * duOffB);
                        yB += pedalBourdonPreStep_.processSample(ds);
                    }
                    pedalBourdonBuf_[si] = yB * pedVolGain;
                }

                if (runPedalFlute)
                {
                    const double gF = st.pedalSustain ? gSust : gGateF;
                    double rawF = pedalFluteTable_.evalChebyshev(ph8Rad);
                    if (doFluteBleed)
                    {
                        const double phBleed = ph16Rad + kPedalMajorFlute8V2.bleed16.phaseOffsetRad;
                        double b16 = 0.0;
                        for (int k = 1; k <= maxBleedK; k += 2)
                        {
                            b16 += (bleedAmp / static_cast<double>(k)) * std::sin(static_cast<double>(k) * phBleed);
                        }
                        if (kPedalMajorFlute8V2.bleed16.bleedLpfFcHz > 5.0)
                        {
                            b16 = pedalFluteBleedLp_.processSample(b16);
                        }
                        rawF += b16;
                    }
                    double yF = pedalFluteFilter_.processSample(rawF * gF);
                    if (doPreF)
                    {
                        const double ds = kPedalMajorFlute8V2.keyingStep.dcPreRelOsc * fRawRms
                                        * (duOnF - kPedalMajorFlute8V2.keyingStep.dcPreOffScale * duOffF);
                        yF += pedalFlutePreStep_.processSample(ds);
                    }
                    pedalFluteBuf_[si] = yF * pedVolGain;
                }

                if (runPedalSb)
                {
                    pedalSbBuf_[si] = pedalStringBass_.processSampleSharedPhase(
                        ph8Rad, st.enableSubOctBleed, st.enableKeyingTransients, st.pedalSustain, st.pedalSustainTime)
                        * (pedVolGain * sbRuntimeTrim);
                }

                ph8 += fF * invFs;
                if (ph8 >= 2.0)
                {
                    ph8 -= 2.0 * std::floor(ph8 * 0.5);
                }
            }
            pedalPhase8_ = ph8;
            pedalNoteAgeS_ += static_cast<double>(n) * invFs;

            if (!pedalHeld_ && pedalSustEnv_.vc < 1e-6 && pedalBourdonEnv_.env < 1e-6
                && pedalFluteEnv_.env < 1e-6 && !pedalStringBass_.isActive())
            {
                pedalActiveMidi_ = -1;
                pedalTablesReady_ = false;
            }
        }

        // --- Shared-Bus Formant Filtering & Rotor / Stationary Routing ---
        rotorSub_.fill(0.0);
        statSub_.fill(0.0);

        const double v2Headroom = st.rawCalibrationGain ? 1.0 : 0.5;
        const double targetTibiaLoad = computeTargetTibiaLoadGain();
        const double cTibia = std::exp(-1.0 / (0.005 * fs_));
        double tlG = tibiaLoadGainSmooth_;
        for (int i = 0; i < n; ++i)
        {
            tlG = (std::abs(targetTibiaLoad - tlG) < 1e-12)
                ? targetTibiaLoad
                : (targetTibiaLoad + cTibia * (tlG - targetTibiaLoad));
            tibiaLoadBuf_[static_cast<std::size_t>(i)] = tlG;
        }
        tibiaLoadGainSmooth_ = tlG;

        // Upper/Lower 16 v2 voices
        for (std::size_t v = 0; v < kNumUpperLowerVoices; ++v)
        {
            if (!voiceRunning[v])
            {
                continue;
            }
            const auto& vs = kUpperLowerVoiceSpecs[v];
            const bool isUpperTibia = (v <= static_cast<std::size_t>(VoiceId::UpperTibia2_23));
            const bool hasPre = st.enableKeyingTransients && vs.keyingStep.active
                             && (std::abs(vs.keyingStep.dcPreRelOsc) > 1e-9);
            const double targetG = voiceActive[v] ? 1.0 : 0.0;
            double g = voiceTabGain_[v];
            double* dst = (vs.bus == BusRoute::Rotor) ? rotorSub_.data() : statSub_.data();

            voiceMixBuf_.fill(0.0);
            for (std::size_t b = 0; b < vs.numBlocks; ++b)
            {
                ulBlockFilters_[v][b].processInPlace(ulBlockBufs_[v][b].data(), n);
                for (int i = 0; i < n; ++i)
                {
                    voiceMixBuf_[static_cast<std::size_t>(i)] += ulBlockBufs_[v][b][static_cast<std::size_t>(i)];
                }
                if (hasPre)
                {
                    ulPreStepFilters_[v][b].processInPlace(ulPreStepBufs_[v][b].data(), n);
                    for (int i = 0; i < n; ++i)
                    {
                        voiceMixBuf_[static_cast<std::size_t>(i)] += ulPreStepBufs_[v][b][static_cast<std::size_t>(i)];
                    }
                }
            }

            const bool hasBusOrMid = st.enableKeyingTransients && (ulBusStepFilters_[v].hasBusStep() || ulBusStepFilters_[v].hasMidStep());
            for (int i = 0; i < n; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                double y = voiceMixBuf_[si] + ulPostBleedBufs_[v][si];
                if (hasBusOrMid)
                {
                    y += ulBusStepFilters_[v].processSample(ulBusStepBufs_[v][si], ulMidStepBufs_[v][si]);
                }
                g = stepLinearGain(g, targetG, tabStep);
                const double busG = isUpperTibia ? tibiaLoadBuf_[si] : 1.0;
                dst[i] += y * busG * smoothTabCurve(g) * v2Headroom;
            }
            voiceTabGain_[v] = g;
            if (!voiceActive[v] && g == 0.0)
            {
                for (std::size_t b = 0; b < vs.numBlocks; ++b)
                {
                    ulBlockFilters_[v][b].reset();
                    ulPreStepFilters_[v][b].reset();
                }
                ulBusStepFilters_[v].reset();
            }
        }

        // Pedal 3 v2 voices (all Stationary bus)
        pedalBusTabScale_.fill(0.0);
        auto routePedalVoice = [&](std::size_t vIdx, const double* buf) noexcept
        {
            if (!voiceRunning[vIdx])
            {
                return;
            }
            const double targetG = voiceActive[vIdx] ? 1.0 : 0.0;
            double g = voiceTabGain_[vIdx];
            for (int i = 0; i < n; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                g = stepLinearGain(g, targetG, tabStep);
                const double cg = smoothTabCurve(g);
                pedalBusTabScale_[si] = std::max(pedalBusTabScale_[si], cg);
                statSub_[si] += buf[i] * cg * v2Headroom;
            }
            voiceTabGain_[vIdx] = g;
            if (!voiceActive[vIdx] && g == 0.0)
            {
                if (vIdx == static_cast<std::size_t>(VoiceId::PedalBourdon16))
                {
                    pedalBourdonFilter_.reset();
                    pedalBourdonPreStep_.reset();
                }
                else if (vIdx == static_cast<std::size_t>(VoiceId::PedalMajorFlute8))
                {
                    pedalFluteFilter_.reset();
                    pedalFlutePreStep_.reset();
                    pedalFluteBleedLp_.reset();
                }
                else
                {
                    pedalStringBass_.reset();
                }
            }
        };
        routePedalVoice(static_cast<std::size_t>(VoiceId::PedalBourdon16), pedalBourdonBuf_.data());
        routePedalVoice(static_cast<std::size_t>(VoiceId::PedalMajorFlute8), pedalFluteBuf_.data());
        routePedalVoice(static_cast<std::size_t>(VoiceId::PedalStringBass), pedalSbBuf_.data());
        // Single shared deterministic ON-only Pedal-bus RC switch step (exp81/exp82)
        if (st.enableKeyingTransients && pedalBusSwitchStep_.isActive())
        {
            const double pedVolGain = pedalVolumeGainForParam(st.pedalVolume);
            for (int i = 0; i < n; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                statSub_[si] += pedalBusSwitchStep_.processSample() * pedVolGain * pedalBusTabScale_[si] * v2Headroom;
            }
        }

        // Preserved v1 Upper Presets with exp59 Preset Volume range & preserved 0.18 poly headroom
        const double presetGain = presetVolumeGainForParam(st.presetVolume) * (st.rawCalibrationGain ? 1.0 : 0.18);
        for (std::size_t p = 0; p < kNumFixedPresets; ++p)
        {
            if (!presetRunning[p])
            {
                continue;
            }
            fixedPresetFilters_[p].processInPlace(presetBufs_[p].data(), n);
            double* dst = (kFixedPresetSpecs[p].bus == BusRoute::Rotor) ? rotorSub_.data() : statSub_.data();
            addSmoothedPreset(dst, presetBufs_[p].data(), n, presetGain, pOn[p], presetTabGain_[p], tabStep);
            if (!pOn[p] && presetTabGain_[p] == 0.0)
            {
                fixedPresetFilters_[p].reset();
            }
        }

        if (presetRunning[5])
        {
            marimbaBusFilter_.processInPlace(presetBufs_[5].data(), n);
            addSmoothedPreset(statSub_.data(), presetBufs_[5].data(), n, presetGain, pMarimba, presetTabGain_[5], tabStep);
            if (!pMarimba && presetTabGain_[5] == 0.0)
            {
                marimbaBusFilter_.reset();
            }
        }

        if (presetRunning[6])
        {
            wowBaseFilter_.processBlock(presetBufs_[6].data(), wowBase_.data(), n);
            const double midRep = 0.5 * (kPresetKnobParams.repeatMinHz + kPresetKnobParams.repeatMaxHz);
            const double wahHz = st.hasRepeatRateHzOverride
                                   ? st.repeatRateHzOverride
                                   : (repeatHz() * (kPresetKnobParams.wowRefWahHz / midRep));
            const double restFrac = kWowTrumpetParams.lfoClosedRestFrac;
            const double cTh = -std::cos(std::numbers::pi * restFrac);
            const double initPh = kWowTrumpetParams.wahInitPhase;
            const double tCl = kWowTrumpetParams.wahOnsetClosedMs * 1e-3;
            const double tRise = kWowTrumpetParams.wahOnsetRiseMs * 1e-3;
            const double tHold = kWowTrumpetParams.wahOnsetHoldOpenMs * 1e-3;
            const double tTotal = tCl + tRise + tHold;
            const double dt = 1.0 / fs_;
            const double phInc = wahHz * dt;
            const double denom = std::max(1e-6, 1.0 - cTh);
            const double invRise = 1.0 / std::max(1e-6, tRise);

            const double fCl = kWowTrumpetParams.wahFClosedHz;
            const double fOp = kWowTrumpetParams.wahFOpenHz;
            const double qCl = kWowTrumpetParams.wahQClosed;
            const double qOp = kWowTrumpetParams.wahQOpen;
            const double fcExp = kWowTrumpetParams.lfoFcExp;
            const double qDrive = kWowTrumpetParams.lfoQTanhDrive;
            const double tanhQDrive = std::tanh(qDrive);

            double ph = wahPhase_;
            double age = wowOnsetAgeS_;
            for (int i = 0; i < n; ++i)
            {
                double vi = 0.0;
                if (anyUpperHeld && age < tTotal)
                {
                    ph = initPh;
                    if (age < tCl)
                    {
                        vi = 0.0;
                    }
                    else if (age < tCl + tRise)
                    {
                        vi = 0.5 - 0.5 * std::cos(std::numbers::pi * (age - tCl) * invRise);
                    }
                    else
                    {
                        vi = 1.0;
                    }
                    age += dt;
                }
                else
                {
                    vi = std::clamp((-std::cos(2.0 * std::numbers::pi * ph) - cTh) / denom, 0.0, 1.0);
                    ph += phInc;
                    if (ph >= 1.0)
                    {
                        ph -= 1.0;
                    }
                }
                const std::size_t si = static_cast<std::size_t>(i);
                wowFc_[si] = fCl + (fOp - fCl) * std::pow(vi, fcExp);
                wowQ_[si] = qCl + (qOp - qCl) * (std::tanh(qDrive * vi) / tanhQDrive);
            }
            wahPhase_ = ph;
            wowOnsetAgeS_ = age;

            wowWahSvf_.processModulated(wowBase_.data(), wowFc_.data(), wowQ_.data(), wowBase_.data(), n, 16);
            addSmoothedPreset(statSub_.data(), wowBase_.data(), n, presetGain, pWow, presetTabGain_[6], tabStep);
            if (!pWow && presetTabGain_[6] == 0.0)
            {
                wowBaseFilter_.reset();
                wowWahSvf_.reset();
            }
        }

        // Subtle AM from Vibrato LFO
        for (int i = 0; i < n; ++i)
        {
            const std::size_t si = static_cast<std::size_t>(i);
            rotorSub_[si] *= vibAm_[si];
            statSub_[si] *= vibAm_[si];
        }

        // Electro Chord Bass II -> Stationary bus (before Ensemble / Reverb / Expression / Total Volume)
        if (st.ecb.enabled)
        {
            ecb_.processBlock(n, ecbChordSub_.data(), ecbBassSub_.data(), host);
            const double pedVolGain = pedalVolumeGainForParam(st.pedalVolume);
            for (int i = 0; i < n; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                statSub_[si] += ecbChordSub_[si] + ecbBassSub_[si] * pedVolGain;
            }
        }

        // Optional opt-in Idle TOS clock leakage (exp53, default false -> zero CPU & silent)
        if (st.enableIdleTosLeakage)
        {
            for (int i = 0; i < n; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                rotorSub_[si] += idleLeakRotor_.processSample(true);
                statSub_[si] += idleLeakStat_.processSample(true);
            }
        }

        // Ensemble Routing
        if (st.ensemble)
        {
            for (int i = 0; i < n; ++i)
            {
                const std::size_t si = static_cast<std::size_t>(i);
                rotorSub_[si] += statSub_[si];
                statSub_[si] = 0.0;
            }
        }

        // Spring Reverb
        if (st.reverb > 1e-6)
        {
            reverbRotor_.processBlock(rotorSub_.data(), n, st.reverb);
            if (!st.ensemble)
            {
                reverbStat_.processBlock(statSub_.data(), n, st.reverb);
            }
        }

        // Expression Pedal (smoothed + bass-preserving loudness contour) + Total Volume
        const double targetExp = std::clamp(st.expression, 0.0, 1.0);
        const double cExp = std::exp(-1.0 / (0.005 * fs_));
        const double cExpLp = std::exp(-2.0 * std::numbers::pi * 450.0 / fs_);
        const double cNoiseLp = std::exp(-2.0 * std::numbers::pi * 1800.0 / fs_);
        const double noiseGain = st.analogNoiseLevel * 1.5e-4;
        const bool addNoise = (st.analogNoiseLevel > 1e-6);

        for (int i = 0; i < n; ++i)
        {
            expSmooth_ = (std::abs(targetExp - expSmooth_) < 1e-12)
                       ? targetExp
                       : (targetExp + cExp * (expSmooth_ - targetExp));

            const std::size_t si = static_cast<std::size_t>(i);
            const double expGain = std::pow(expSmooth_, 1.8) * st.totalVolume;
            double rIn = rotorSub_[si];
            double sIn = statSub_[si];

            if (st.expressionLoudnessComp && expSmooth_ < 0.9999)
            {
                expLpRotor_ = (1.0 - cExpLp) * rIn + cExpLp * expLpRotor_;
                expLpStat_ = (1.0 - cExpLp) * sIn + cExpLp * expLpStat_;
                const double bassBoost = 0.65 * (1.0 - expSmooth_);
                rIn += bassBoost * expLpRotor_;
                sIn += bassBoost * expLpStat_;
            }
            else
            {
                expLpRotor_ = rIn;
                expLpStat_ = sIn;
            }

            if (addNoise)
            {
                noiseRng_ = noiseRng_ * 1664525u + 1013904223u;
                const double white = (static_cast<double>(noiseRng_ >> 8) * (1.0 / 8388608.0)) - 1.0;
                noiseLp_ = (1.0 - cNoiseLp) * white + cNoiseLp * noiseLp_;
                const double nSig = noiseLp_ * noiseGain;
                rIn += nSig;
                sIn += nSig;
            }

            const double r = rIn * expGain;
            const double s = sIn * expGain;
            rotorSub_[si] = r;
            statSub_[si] = s;
            mixSub_[si] = r + s;
        }

        masterTimeS_ += static_cast<double>(n) * invFs;
    }

    double fs_ = 48000.0;
    KE310State state_{};
    TOSTuningTable tos_{};
    PedalVCO pedalVco_{};
    VibratoLFO vibratoLfo_{};
    SpringReverb reverbRotor_{};
    SpringReverb reverbStat_{};

    // v2 Upper/Lower half-octave filter banks + keying-step filters
    std::array<std::array<BiquadCascade<kMaxFilterSections>, kMaxV2Blocks>, kNumUpperLowerVoices> ulBlockFilters_{};
    std::array<std::array<BiquadCascade<kMaxFilterSections>, kMaxV2Blocks>, kNumUpperLowerVoices> ulPreStepFilters_{};
    std::array<KeyingStepBusFilterV2, kNumUpperLowerVoices> ulBusStepFilters_{};

    // v2 Pedal filters & ODE voice
    BiquadCascade<kMaxFilterSections> pedalBourdonFilter_{};
    BiquadCascade<kMaxFilterSections> pedalBourdonPreStep_{};
    BiquadCascade<kMaxFilterSections> pedalFluteFilter_{};
    BiquadCascade<kMaxFilterSections> pedalFlutePreStep_{};
    BiquadCascade<1> pedalFluteBleedLp_{};
    PedalStringBassVoiceV2 pedalStringBass_{};
    PedalBusSwitchStepV2 pedalBusSwitchStep_{};
    BandlimitedStaircaseTable pedalBourdonTable_{};
    BandlimitedStaircaseTable pedalFluteTable_{};
    BandlimitedStaircaseTable scratchTable_{};
    bool pedalTablesReady_ = false;

    // Opt-in idle TOS clock leakage (exp53)
    IdleTosLeakageV2 idleLeakRotor_{};
    IdleTosLeakageV2 idleLeakStat_{};

    // Preserved v1 Upper Presets
    std::array<BiquadCascade<kMaxFilterSections>, kNumFixedPresets> fixedPresetFilters_{};
    BiquadCascade<3> wowBaseFilter_{};
    ZdfSvfLP2 wowWahSvf_{};
    BiquadCascade<2> marimbaBusFilter_{};

    // Note pools
    std::array<UpperNoteState, 128> upperNotes_{};
    std::array<LowerNoteState, 128> lowerNotes_{};

    int pedalActiveMidi_ = -1;
    double pedalPhase8_ = 0.0;
    double pedalNoteAgeS_ = 0.0;
    PedalSustainEnvV2 pedalSustEnv_{};
    GateEnvelopeV2 pedalBourdonEnv_{};
    GateEnvelopeV2 pedalFluteEnv_{};
    bool pedalHeld_ = false;

    double masterTimeS_ = 0.0;
    double repeatPhase_ = 0.0;
    double repRcBanjo_ = 0.0;
    double repRcMandolin_ = 0.0;
    double marimbaRc8_ = 0.0;
    double marimbaRc4_ = 0.0;
    double wahPhase_ = kWowTrumpetParams.wahInitPhase;
    double wowOnsetAgeS_ = 0.0;
    double expSmooth_ = 1.0;
    double expLpRotor_ = 0.0;
    double expLpStat_ = 0.0;
    std::uint32_t noiseRng_ = 0x13579BDFu;
    double noiseLp_ = 0.0;
    std::array<double, kNumVoices> voiceTabGain_{};
    std::array<double, 7> presetTabGain_{};
    double tibiaLoadGainSmooth_ = 1.0;

    // Pre-allocated real-time scratch buffers
    std::array<double, kMaxSubBlock> pitchMult_{};
    std::array<double, kMaxSubBlock> vibAm_{};
    std::array<double, kMaxSubBlock> repPulseBanjo_{};
    std::array<double, kMaxSubBlock> repPulseMandolin_{};
    std::array<double, kMaxSubBlock> marimbaEnv8_{};
    std::array<double, kMaxSubBlock> marimbaEnv4_{};
    std::array<double, kMaxSubBlock> env84_{};
    std::array<double, kMaxSubBlock> envPerc_{};
    std::array<double, kMaxSubBlock> wowFc_{};
    std::array<double, kMaxSubBlock> wowQ_{};
    std::array<double, kMaxSubBlock> wowBase_{};
    std::array<double, kMaxSubBlock> tibiaLoadBuf_{};
    std::array<double, kMaxSubBlock> voiceMixBuf_{};
    std::array<double, kMaxSubBlock> noteEnvScratch_{};
    std::array<std::array<std::array<double, kMaxSubBlock>, kMaxV2Blocks>, kNumUpperLowerVoices> ulBlockBufs_{};
    std::array<std::array<std::array<double, kMaxSubBlock>, kMaxV2Blocks>, kNumUpperLowerVoices> ulPreStepBufs_{};
    std::array<std::array<double, kMaxSubBlock>, kNumUpperLowerVoices> ulPostBleedBufs_{};
    std::array<std::array<double, kMaxSubBlock>, kNumUpperLowerVoices> ulBusStepBufs_{};
    std::array<std::array<double, kMaxSubBlock>, kNumUpperLowerVoices> ulMidStepBufs_{};
    std::array<double, kMaxSubBlock> pedalBourdonBuf_{};
    std::array<double, kMaxSubBlock> pedalFluteBuf_{};
    std::array<double, kMaxSubBlock> pedalSbBuf_{};
    std::array<double, kMaxSubBlock> pedalBusTabScale_{};
    std::array<std::array<double, kMaxSubBlock>, 7> presetBufs_{};
    std::array<double, kMaxSubBlock> rotorSub_{};
    std::array<double, kMaxSubBlock> statSub_{};
    std::array<double, kMaxSubBlock> mixSub_{};
    ElectroChordEngine ecb_{};
    std::array<double, kMaxSubBlock> ecbChordSub_{};
    std::array<double, kMaxSubBlock> ecbBassSub_{};

    // Tier A+B precomputed caches (heap-allocated once in prepare(), never in processBlock/noteOn/applyState)
    std::vector<CachedV2NoteData> noteCache_{};
    std::vector<float> waveTablePool_{};
    std::vector<PrecomputedSineLine> xtLinePool_{};
    std::vector<PrecomputedSineLine> bleedLinePool_{};
    std::array<double, BandlimitedStaircaseTable::kWaveTableSize> fftRe_{};
    std::array<double, BandlimitedStaircaseTable::kWaveTableSize> fftIm_{};
};

// Thin heap-backed handle keeping sizeof(KE310Engine) == sizeof(void*) so stack
// allocations in tests and hosts never overflow Windows' 1 MB default stack.
// The core is allocated once in the constructor; processBlock/noteOn/noteOff/
// applyState/reset remain strictly allocation-free and real-time safe.
class KE310Engine
{
public:
    static constexpr int kMaxSubBlock = KE310EngineCore::kMaxSubBlock;

    KE310Engine() : core_(std::make_unique<KE310EngineCore>()) {}
    ~KE310Engine() = default;
    KE310Engine(KE310Engine&&) noexcept = default;
    KE310Engine& operator=(KE310Engine&&) noexcept = default;
    KE310Engine(const KE310Engine&) = delete;
    KE310Engine& operator=(const KE310Engine&) = delete;

    static int halfoctBlockId(int midiNote) noexcept
    {
        return KE310EngineCore::halfoctBlockId(midiNote);
    }

    void prepare(double sampleRate) { core_->prepare(sampleRate); }
    void reset() noexcept { core_->reset(); }
    void applyState(const KE310State& newState) noexcept { core_->applyState(newState); }
    const KE310State& state() const noexcept { return core_->state(); }

    int activeUpperNoteCount() const noexcept { return core_->activeUpperNoteCount(); }
    int activeLowerNoteCount() const noexcept { return core_->activeLowerNoteCount(); }
    int activePedalMidiNote() const noexcept { return core_->activePedalMidiNote(); }
    bool isPedalHeld() const noexcept { return core_->isPedalHeld(); }
    bool hasHeldLowerNoteInRange(int minMidi, int maxMidi) const noexcept
    {
        return core_->hasHeldLowerNoteInRange(minMidi, maxMidi);
    }

    void noteOn(Manual manual, int midiNote) noexcept { core_->noteOn(manual, midiNote); }
    void noteOff(Manual manual, int midiNote) noexcept { core_->noteOff(manual, midiNote); }
    void manualNotesOff(Manual manual) noexcept { core_->manualNotesOff(manual); }
    void allNotesOff() noexcept { core_->allNotesOff(); }

    void processBlock(int numSamples, double* mixOut, double* rotorOut, double* statOut) noexcept
    {
        core_->processBlock(numSamples, mixOut, rotorOut, statOut);
    }
    void processBlock(int numSamples,
                      double* mixOut,
                      double* rotorOut,
                      double* statOut,
                      const ke310::rhythmbox::HostTransportInfo& host) noexcept
    {
        core_->processBlock(numSamples, mixOut, rotorOut, statOut, host);
    }
    void processBlock(int numSamples, float* mixOut, float* rotorOut, float* statOut) noexcept
    {
        core_->processBlock(numSamples, mixOut, rotorOut, statOut);
    }
    void processBlock(int numSamples,
                      float* mixOut,
                      float* rotorOut,
                      float* statOut,
                      const ke310::rhythmbox::HostTransportInfo& host) noexcept
    {
        core_->processBlock(numSamples, mixOut, rotorOut, statOut, host);
    }
    void restartElectroChordSequencer() noexcept { core_->restartElectroChordSequencer(); }
    ElectroChordEngine& electroChordEngine() noexcept { return core_->electroChordEngine(); }
    const ElectroChordEngine& electroChordEngine() const noexcept { return core_->electroChordEngine(); }

    double maxAllFilterPoleRadius() const noexcept { return core_->maxAllFilterPoleRadius(); }
    std::size_t findBlockIndex(std::size_t voiceIdx, int midiNote) const noexcept
    {
        return core_->findBlockIndex(voiceIdx, midiNote);
    }
    const BiquadCascade<kMaxFilterSections>& upperLowerBlockFilter(std::size_t voiceIdx, int midiNote) const noexcept
    {
        return core_->upperLowerBlockFilter(voiceIdx, midiNote);
    }
    const BiquadCascade<kMaxFilterSections>& pedalBourdonFilter() const noexcept
    {
        return core_->pedalBourdonFilter();
    }
    const BiquadCascade<kMaxFilterSections>& pedalFluteFilter() const noexcept
    {
        return core_->pedalFluteFilter();
    }
    const BiquadCascade<kMaxFilterSections>& voiceFilter(VoiceId id) const noexcept
    {
        return core_->voiceFilter(id);
    }
    const BiquadCascade<kMaxFilterSections>& fixedPresetFilter(FixedPresetId id) const noexcept
    {
        return core_->fixedPresetFilter(id);
    }
    std::pair<BiquadCascade<2>, BiquadCascade<2>> makeMarimbaNoteFilters(double fBase) const noexcept
    {
        return core_->makeMarimbaNoteFilters(fBase);
    }
    const BiquadCascade<3>& wowBaseFilter() const noexcept { return core_->wowBaseFilter(); }
    const BiquadCascade<2>& marimbaBusFilter() const noexcept { return core_->marimbaBusFilter(); }
    const TOSTuningTable& tos() const noexcept { return core_->tos(); }
    const PedalVCO& pedalVco() const noexcept { return core_->pedalVco(); }

    static double repeatHzForParam(double repeatRate) noexcept
    {
        return KE310EngineCore::repeatHzForParam(repeatRate);
    }
    static double presetVolumeGainForParam(double presetVolume) noexcept
    {
        return KE310EngineCore::presetVolumeGainForParam(presetVolume);
    }
    static double lowerVolumeGainForParam(double lowerVolume) noexcept
    {
        return KE310EngineCore::lowerVolumeGainForParam(lowerVolume);
    }
    static double pedalVolumeGainForParam(double pedalVolume) noexcept
    {
        return KE310EngineCore::pedalVolumeGainForParam(pedalVolume);
    }
    static double percusDecayTauForParam(double percusDecay) noexcept
    {
        return KE310EngineCore::percusDecayTauForParam(percusDecay);
    }

private:
    std::unique_ptr<KE310EngineCore> core_;
};

} // namespace ke310::dsp
