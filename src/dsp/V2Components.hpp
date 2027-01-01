// Header-only, JUCE-free, zero-allocation KE-310 v2 DSP sub-components:
//   - GateEnvelopeV2: 1- or 2-pole exponential attack + release + causal keying-step differences
//   - PedalSustainEnvV2: shared RC capacitor + Vbe cutoff threshold (exp51)
//   - KeyingStepBusFilterV2: exact (1 - z^-1)-cancelled AC-coupling bus/mid step filters
//   - PedalStringBassVoiceV2: exact diode-RC keyer ODE (exp51)
//   - IdleTosLeakageV2: opt-in continuous clock leakage lines (exp53, default active=false)
#pragma once

#include "Biquad.hpp"
#include "KE310V2Params.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace ke310::dsp
{

// Exact sample-0-aligned gate envelope generator with causal split-step differentials.
// Mirrors research_v2/dsp_proto/envelope.py::render_gate_envelope and
// research_v2/dsp_proto/submodels.py::_split_gate_steps.
struct GateEnvelopeV2
{
    bool held = false;
    bool active = false;
    int attackOrder = 1;
    double env = 0.0;
    double e1 = 0.0;
    double e2 = 0.0;
    double valOff = 0.0;
    double uOn = 0.0;
    double uOff = 0.0;
    double prevUOn = 0.0;
    double prevUOff = 0.0;
    double uMidOn = 0.0;
    double uMidOff = 0.0;
    double prevUMidOn = 0.0;
    double prevUMidOff = 0.0;
    bool hasKeyingBeenTriggered = false;
    double uOnStage1 = 0.0;
    double uOnStage2 = 0.0;
    double uOffStage = 0.0;

    void reset() noexcept
    {
        held = false;
        active = false;
        env = 0.0;
        e1 = 0.0;
        e2 = 0.0;
        valOff = 0.0;
        uOn = 0.0;
        uOff = 0.0;
        prevUOn = 0.0;
        prevUOff = 0.0;
        uMidOn = 0.0;
        uMidOff = 0.0;
        prevUMidOn = 0.0;
        prevUMidOff = 0.0;
        hasKeyingBeenTriggered = false;
        uOnStage1 = 0.0;
        uOnStage2 = 0.0;
        uOffStage = 0.0;
    }

    void triggerOn(int order = 1, bool restartZero = true) noexcept
    {
        attackOrder = (order == 2) ? 2 : 1;
        held = true;
        active = true;
        hasKeyingBeenTriggered = true;
        if (restartZero)
        {
            env = 0.0;
            e1 = 0.0;
            e2 = 0.0;
            valOff = 0.0;
            uOn = 0.0;
            uOff = 0.0;
            prevUOn = 0.0;
            prevUOff = 0.0;
            uOnStage1 = 0.0;
            uOnStage2 = 0.0;
            uOffStage = 0.0;
            uMidOn = 0.0;
            uMidOff = 0.0;
            prevUMidOn = 0.0;
            prevUMidOff = 0.0;
        }
        else
        {
            // Re-strike while sounding: continue smoothly from current level without
            // injecting a 1-sample Dirac step discontinuity into duOn/duOff/duMidOn/duMidOff.
            e1 = env;
            e2 = env;
            uOnStage1 = env;
            uOnStage2 = env;
            uOn = env;
            prevUOn = env;
            uOffStage = 0.0;
            uOff = 0.0;
            prevUOff = 0.0;
            uMidOn = env;
            prevUMidOn = env;
            uMidOff = 0.0;
            prevUMidOff = 0.0;
        }
    }

    void triggerOff() noexcept
    {
        if (held)
        {
            held = false;
            valOff = (attackOrder == 2) ? e2 : e1;
            uOffStage = 0.0;
            uOff = 0.0;
            prevUOff = 0.0;
            uMidOff = 0.0;
            prevUMidOff = 0.0;
        }
    }

    // Evaluates current sample FIRST (zero 1-sample lag vs Python), then advances state.
    double step(double fs, double tauAttackMs, double tauReleaseMs,
                double& duOnOut, double& duOffOut,
                double midTauMs, double& duMidOnOut, double& duMidOffOut) noexcept
    {
        const double dt = 1.0 / fs;
        const double tauA = std::max(0.00015, tauAttackMs * 1e-3);
        const double tauR = std::max(0.00015, tauReleaseMs * 1e-3);
        const double tauM = std::max(0.00015, midTauMs * 1e-3);

        const double xA = dt / tauA;
        const double cA = std::exp(-xA);
        const double cR = std::exp(-dt / tauR);
        const double cM = std::exp(-dt / tauM);
        return stepCoeff(xA, cA, cR, cM, duOnOut, duOffOut, duMidOnOut, duMidOffOut);
    }

    // Block-hoisted variant (bit-for-bit identical to step() with precomputed per-block decay coefficients).
    double stepCoeff(double xA, double cA, double cR, double cM,
                     double& duOnOut, double& duOffOut,
                     double& duMidOnOut, double& duMidOffOut) noexcept
    {

        // Current sample outputs (before stepping)
        const double outEnv = env;
        const double curUOn = uOn;
        const double curUOff = uOff;
        const double curUMidOn = uMidOn;
        const double curUMidOff = uMidOff;

        duOnOut = curUOn - prevUOn;
        duOffOut = curUOff - prevUOff;
        duMidOnOut = curUMidOn - prevUMidOn;
        duMidOffOut = curUMidOff - prevUMidOff;

        prevUOn = curUOn;
        prevUOff = curUOff;
        prevUMidOn = curUMidOn;
        prevUMidOff = curUMidOff;

        // Advance gate envelope state
        if (held)
        {
            if (attackOrder == 2)
            {
                const double om1 = 1.0 - e1;
                const double om2 = 1.0 - e2;
                e1 = 1.0 - cA * om1;
                e2 = 1.0 - cA * (om2 + xA * om1);
                env = e2;
            }
            else
            {
                e1 = 1.0 - cA * (1.0 - e1);
                e2 = e1;
                env = e1;
            }
        }
        else
        {
            env *= cR;
            e1 = env;
            e2 = env;
            if (std::abs(env) < 1e-30)
            {
                env = 0.0;
                e1 = 0.0;
                e2 = 0.0;
            }
        }

        // Advance causal split-step trackers (uOn keeps climbing after noteOff matching Python _split_gate_steps)
        if (hasKeyingBeenTriggered)
        {
            if (attackOrder == 2)
            {
                const double om1 = 1.0 - uOnStage1;
                const double om2 = 1.0 - uOnStage2;
                uOnStage1 = 1.0 - cA * om1;
                uOnStage2 = 1.0 - cA * (om2 + xA * om1);
                uOn = uOnStage2;
            }
            else
            {
                uOnStage1 = 1.0 - cA * (1.0 - uOnStage1);
                uOn = uOnStage1;
            }
            uMidOn = 1.0 - cM * (1.0 - uMidOn);

            if (!held)
            {
                uOffStage = valOff - cR * (valOff - uOffStage);
                uOff = uOffStage;
                uMidOff = 1.0 - cM * (1.0 - uMidOff);
            }
        }

        return outEnv;
    }
};

// Shared monophonic Pedal Sustain RC capacitor + Vbe cutoff threshold (exp51).
struct PedalSustainEnvV2
{
    double vc = 0.0;

    void reset() noexcept
    {
        vc = 0.0;
    }

    static double computeTauMs(bool sustainOn, double knobNorm) noexcept
    {
        if (!sustainOn)
        {
            return kPedalSustainV2.tauOffMs;
        }
        const double u = std::clamp(knobNorm, 0.0, 1.0);
        const double uT = std::pow(u, std::max(kPedalSustainV2.taperGamma, 0.1));
        const double lo = std::max(1.0, kPedalSustainV2.tauMinMs);
        const double hi = std::max(lo, kPedalSustainV2.tauMaxMs);
        return lo * std::pow(hi / lo, uT);
    }

    static double mapVc(double v) noexcept
    {
        const double vth = std::clamp(kPedalSustainV2.vTh, 0.0, 0.45);
        return std::clamp((v - vth) / std::max(1.0 - vth, 1e-6), 0.0, 1.0);
    }

    // Evaluates current sample FIRST (zero 1-sample lag vs Python), then advances RC state.
    double step(bool keyHeld, bool sustainOn, double knobNorm, double fs, double tauAttackMs) noexcept
    {
        const double outG = sustainOn ? mapVc(vc) : vc;
        const double dt = 1.0 / fs;
        if (keyHeld)
        {
            const double tauA = std::max(0.0002, tauAttackMs * 1e-3);
            const double aAtt = 1.0 - std::exp(-dt / tauA);
            vc += aAtt * (1.0 - vc);
        }
        else
        {
            const double tauR = std::max(0.001, computeTauMs(sustainOn, knobNorm) * 1e-3);
            vc *= std::exp(-dt / tauR);
            if (std::abs(vc) < 1e-30)
            {
                vc = 0.0;
            }
        }
        return outG;
    }

    double currentGain(bool sustainOn) const noexcept
    {
        return sustainOn ? mapVc(vc) : vc;
    }
};

// Pre-allocated AC-coupled bus & mid-pulse keying-step filters with exact (1 - z^-1) cancellation.
class KeyingStepBusFilterV2
{
public:
    void prepare(const KeyingStepSpec& spec, double fs) noexcept
    {
        spec_ = spec;
        hasBusStep_ = spec.active && (std::abs(spec.dcBusRelSteady) > 1e-9);
        hasMidStep_ = spec.active && (std::abs(spec.dcMidRelSteady) > 1e-9);

        if (hasBusStep_)
        {
            const double hpfFc = std::clamp(spec.busHpfFcHz, 6.0, 55.0);
            const double lpfFc = std::clamp(spec.busLpfFcHz, 45.0, std::min(800.0, 0.44 * fs));
            const FilterType hType = (spec.busHpfOrder == 2) ? FilterType::HP2 : FilterType::HP1;
            const double hQ = (spec.busHpfOrder == 2) ? std::clamp(spec.busHpfQ, 0.5, 3.5) : 0.70710678;
            const std::array<FilterSectionSpec, 2> secs = {{
                FilterSectionSpec{hType, hpfFc, hQ, 0.0},
                FilterSectionSpec{FilterType::LP1, lpfFc, 0.70710678, 0.0},
            }};
            busFilter_.designDerivStepMatched48k(secs, 2, 0.0, fs);
        }

        if (hasMidStep_)
        {
            const double mhFc = std::clamp(spec.midHpfFcHz, 90.0, 260.0);
            const double mlFc = std::clamp(spec.midLpfFcHz, 200.0, std::min(650.0, 0.44 * fs));
            const std::array<FilterSectionSpec, 3> secs = {{
                FilterSectionSpec{FilterType::HP2, mhFc, 0.70710678, 0.0},
                FilterSectionSpec{FilterType::HP1, mhFc, 0.70710678, 0.0},
                FilterSectionSpec{FilterType::LP2, mlFc, 0.70710678, 0.0},
            }};
            midFilter_.designDerivStepMatched48k(secs, 3, 0.0, fs);
        }

        reset();
    }

    void reset() noexcept
    {
        busFilter_.reset();
        midFilter_.reset();
    }

    double processSample(double dsBus, double dsMid) noexcept
    {
        double y = 0.0;
        if (hasBusStep_)
        {
            y += busFilter_.processSample(dsBus);
        }
        if (hasMidStep_)
        {
            y += midFilter_.processSample(dsMid);
        }
        return y;
    }

    bool hasBusStep() const noexcept { return hasBusStep_; }
    bool hasMidStep() const noexcept { return hasMidStep_; }

    double maxPoleRadius() const noexcept
    {
        double r = 0.0;
        if (hasBusStep_)
        {
            r = std::max(r, busFilter_.maxPoleRadius());
        }
        if (hasMidStep_)
        {
            r = std::max(r, midFilter_.maxPoleRadius());
        }
        return r;
    }

private:
    KeyingStepSpec spec_{};
    bool hasBusStep_ = false;
    bool hasMidStep_ = false;
    BiquadCascade<3> busFilter_{};
    BiquadCascade<3> midFilter_{};
};

// Physical asymmetric diode-RC keyer ODE for KE-310 Pedal STRING BASS (exp51).
// Mirrors research_v2/dsp_proto/pedal.py::render_pedal_stringbass_note (variant = diode_rc_input,
// source_mode = flipflop_2bit, use_pre_env = true).
class PedalStringBassVoiceV2
{
public:
    void prepare(double fs) noexcept
    {
        fs_ = fs;
        dt_ = 1.0 / fs_;
        const auto& sp = kPedalStringBassV2;
        if (sp.bleed16.active && sp.bleed16.bleedLpfFcHz > 5.0 && sp.bleed16.bleedLpfFcHz < 0.47 * fs_)
        {
            const FilterSectionSpec lp1{FilterType::LP1, sp.bleed16.bleedLpfFcHz, 0.70710678, 0.0};
            bleedLp_.designMatched48k(&lp1, 1, 0.0, fs_);
            hasBleedLp_ = true;
        }
        else
        {
            hasBleedLp_ = false;
        }
        toneFilter_.designMatched48k(sp.toneSections, sp.numToneSections, sp.gainDb, fs_);
        busStepFilter_.prepare(sp.keyingStep, fs_);
        reset();
    }

    void reset() noexcept
    {
        active_ = false;
        held_ = false;
        f0Hz_ = 65.406;
        phaseRad_ = 0.0;
        tSinceOnS_ = 0.0;
        relGate_ = 1.0;
        keyerY_ = 0.0;
        midiNote_ = 36;
        prevUOn_ = 0.0;
        uOn_ = 0.0;
        bleedLp_.reset();
        toneFilter_.reset();
        busStepFilter_.reset();
    }

    void triggerOn(int midiNote, double f0Hz, double phase0Rad = 0.0) noexcept
    {
        midiNote_ = midiNote;
        f0Hz_ = f0Hz;
        tSinceOnS_ = 0.0;
        held_ = true;
        prevUOn_ = 0.0;
        uOn_ = 0.0;
        if (!active_)
        {
            // Fresh note from silence: exact deterministic initial state (preserves Layer 1/2 parity)
            phaseRad_ = phase0Rad;
            keyerY_ = 0.0;
            relGate_ = 1.0;
            active_ = true;
            bleedLp_.reset();
            toneFilter_.reset();
            busStepFilter_.reset();
        }
        else
        {
            // Legato or tail re-strike: keep analog phase, filter, and coupling-cap states continuous
            // and absorb the active release factor smoothly into keyerY_ to prevent step discontinuities.
            keyerY_ *= relGate_;
            relGate_ = 1.0;
        }
    }

    void triggerOff() noexcept
    {
        if (held_)
        {
            held_ = false;
        }
    }

    double processSample(double pitchMult, bool enableBleed16, bool enableKeyingTransients, bool pedalSustainOn, double pedalSustainKnob) noexcept
    {
        if (!active_)
        {
            return 0.0;
        }

        const double y = processSampleSharedPhase(phaseRad_, enableBleed16, enableKeyingTransients,
                                                  pedalSustainOn, pedalSustainKnob);

        // Advance standalone phase accumulator for callers not sharing the Pedal divider bus.
        const auto& sp = kPedalStringBassV2;
        double fInst = f0Hz_ * pitchMult;
        if (std::abs(sp.pitchDroopCents) > 1e-4 && sp.tauPitchS > 1e-4)
        {
            const double centsNext = sp.pitchDroopCents * std::exp(-tSinceOnS_ / sp.tauPitchS);
            fInst *= std::pow(2.0, centsNext / 1200.0);
        }
        phaseRad_ += 2.0 * std::numbers::pi * fInst * dt_;
        // Keep phase bounded modulo 4*pi (exact period of both 8' and 16' square waves)
        constexpr double kFourPi = 4.0 * std::numbers::pi;
        if (phaseRad_ >= kFourPi)
        {
            phaseRad_ = std::fmod(phaseRad_, kFourPi);
        }
        return y;
    }

    // Evaluates using an external shared 8' divider phase (in radians, period 4*pi for 8' + 16' bleed)
    // so BOURDON 16', MAJOR FLUTE 8', and STRING BASS stay strictly phase-locked with zero drift.
    double processSampleSharedPhase(double sharedPhase8Rad, bool enableBleed16, bool enableKeyingTransients,
                                    bool pedalSustainOn, double pedalSustainKnob) noexcept
    {
        if (!active_)
        {
            return 0.0;
        }

        const auto& sp = kPedalStringBassV2;
        const double invTwoPi = 1.0 / (2.0 * std::numbers::pi);

        // Current instantaneous phase (evaluated BEFORE advancing, matching Python t[0] = 0)
        const double phMod = sharedPhase8Rad * invTwoPi - std::floor(sharedPhase8Rad * invTwoPi);
        const double ph2Mod = 2.0 * phMod - std::floor(2.0 * phMod);
        const double s0 = (phMod < 0.5) ? 1.0 : -1.0;
        const double s1 = (ph2Mod < 0.5) ? 1.0 : -1.0;
        const double normW = std::max(1.0 + std::abs(sp.w1), 1e-9);
        double uRaw = (s0 + sp.w1 * s1) / normW;

        if (enableBleed16 && sp.bleed16.active)
        {
            const double ph16Raw = (0.5 * sharedPhase8Rad + sp.bleed16.phaseOffsetRad) * invTwoPi;
            const double ph16Mod = ph16Raw - std::floor(ph16Raw);
            double b16 = ((ph16Mod < 0.5) ? 1.0 : -1.0)
                       * std::pow(10.0, sp.bleed16.bleedGainRelH1Db / 20.0) / normW;
            if (hasBleedLp_)
            {
                b16 = bleedLp_.processSample(b16);
            }
            uRaw += b16;
        }

        const double u = uRaw * sp.dirSign;

        // Envelopes at current tSinceOnS_
        const double tauE = std::max(0.01, sp.tauES);
        const double tauG = std::max(0.01, sp.tauGS);
        const double tauA = std::max(0.0002, sp.tauAttackMs * 1e-3);
        const double envDec = std::exp(-tSinceOnS_ / tauE);
        const double envG = std::exp(-tSinceOnS_ / tauG);
        const double envAtt = 1.0 - std::exp(-tSinceOnS_ / tauA);
        const double envTot = envAtt * envDec;

        // Diode-RC keyer ODE (exact exponential integrator)
        const double src = u * envTot;
        const double gD = (sp.gLoHz * envG + sp.gFloorHz) * std::exp(std::clamp(sp.alphaU * u, -12.0, 12.0));
        const double gHi = std::max(sp.gHiHz, 1.0);
        const double rateHz = (gD * gHi) / (gD + gHi + 1e-12);
        const double a = 1.0 - std::exp(-2.0 * std::numbers::pi * dt_ * rateHz);
        keyerY_ += a * (src - keyerY_);
        if (std::abs(keyerY_) < 1e-30)
        {
            keyerY_ = 0.0;
        }

        const double v = keyerY_ * relGate_;

        double y = toneFilter_.processSample(v);

        if (enableKeyingTransients && busStepFilter_.hasBusStep())
        {
            const double duOn = uOn_ - prevUOn_;
            prevUOn_ = uOn_;
            const int keyIdx = std::clamp(midiNote_ - 36, 0, 12);
            const double yRefRms = sp.busStepRefRmsByKey[static_cast<std::size_t>(keyIdx)];
            y += busStepFilter_.processSample(sp.keyingStep.dcBusRelSteady * yRefRms * duOn, 0.0);
        }

        tSinceOnS_ += dt_;
        uOn_ = 1.0 - std::exp(-tSinceOnS_ / tauA);
        if (!held_)
        {
            const double relTauMs = pedalSustainOn
                                  ? std::max(sp.tauReleaseMs, PedalSustainEnvV2::computeTauMs(true, pedalSustainKnob))
                                  : sp.tauReleaseMs;
            const double tauR = std::max(0.0003, relTauMs * 1e-3);
            relGate_ *= std::exp(-dt_ / tauR);
            if (relGate_ < 1e-30)
            {
                relGate_ = 0.0;
            }
        }

        // Deactivate cleanly once fully decayed
        if (tSinceOnS_ > 0.05 && (envDec * relGate_) < 1e-6 && std::abs(keyerY_) < 1e-7 && std::abs(y) < 1e-7)
        {
            active_ = false;
        }
        return y;
    }

    bool isActive() const noexcept { return active_; }
    bool isHeld() const noexcept { return held_; }
    int midiNote() const noexcept { return midiNote_; }
    double maxPoleRadius() const noexcept
    {
        double r = toneFilter_.maxPoleRadius();
        if (hasBleedLp_)
        {
            r = std::max(r, bleedLp_.maxPoleRadius());
        }
        r = std::max(r, busStepFilter_.maxPoleRadius());
        return r;
    }

private:
    double fs_ = 48000.0;
    double dt_ = 1.0 / 48000.0;
    bool active_ = false;
    bool held_ = false;
    int midiNote_ = 36;
    double f0Hz_ = 65.406;
    double phaseRad_ = 0.0;
    double tSinceOnS_ = 0.0;
    double relGate_ = 1.0;
    double keyerY_ = 0.0;
    double prevUOn_ = 0.0;
    double uOn_ = 0.0;
    bool hasBleedLp_ = false;
    BiquadCascade<1> bleedLp_{};
    BiquadCascade<kMaxFilterSections> toneFilter_{};
    KeyingStepBusFilterV2 busStepFilter_{};
};

// Opt-in continuous TOS idle clock leakage renderer (exp53).
// Default active = false (zero output, zero CPU overhead).
class IdleTosLeakageV2
{
public:
    void prepare(const IdleTosLeakageBusSpec& spec, double fs) noexcept
    {
        spec_ = &spec;
        fs_ = fs;
        nyq_ = 0.48 * fs_;
        reset();
    }

    void reset() noexcept
    {
        // Deterministic initial phases matching seeded offline behavior
        for (std::size_t i = 0; i < kMaxIdleLeakLines; ++i)
        {
            phases_[i] = std::fmod(0.61803398875 * static_cast<double>(i + 1), 1.0);
        }
    }

    double processSample(bool active) noexcept
    {
        if (!active || spec_ == nullptr || spec_->numLines == 0)
        {
            return 0.0;
        }
        double y = 0.0;
        const double invFs = 1.0 / fs_;
        for (std::size_t i = 0; i < spec_->numLines; ++i)
        {
            const auto& ln = spec_->lines[i];
            if (ln.freqHz >= 10.0 && ln.freqHz < nyq_)
            {
                const double amp = std::pow(10.0, ln.ampDbfs / 20.0);
                y += amp * std::sin(2.0 * std::numbers::pi * phases_[i]);
                double p = phases_[i] + ln.freqHz * invFs;
                if (p >= 1.0)
                {
                    p -= std::floor(p);
                }
                phases_[i] = p;
            }
        }
        return y;
    }

private:
    const IdleTosLeakageBusSpec* spec_ = nullptr;
    double fs_ = 48000.0;
    double nyq_ = 0.48 * 48000.0;
    std::array<double, kMaxIdleLeakLines> phases_{};
};

// Deterministic ON-only shared Pedal-bus RC switch step (bypasses passive 3-pole voicing LPF).
// Mirrors exp81/exp82 render_det_bus_step: exact (1 - z^-1)-cancelled direct-bilinear HP1
// followed by direct-bilinear LP1, producing HP1(LP1(ampAbs * u[n])) with zero DC buildup.
class PedalBusSwitchStepV2
{
public:
    void prepare(const PedalBusSwitchStepSpec& spec, double sampleRate) noexcept
    {
        fs_ = std::max(sampleRate, 8000.0);
        active_ = spec.active && (spec.ampAbs > 0.0);
        ampAbs_ = spec.ampAbs;

        const double fcLp = std::clamp(spec.lp1FcHz, 100.0, 0.46 * fs_);
        const double kLp = std::tan(std::numbers::pi * fcLp / fs_);
        const double nLp = 1.0 / (1.0 + kLp);
        lpB0_ = kLp * nLp;
        lpB1_ = lpB0_;
        lpA1_ = (kLp - 1.0) * nLp;

        const double fcHp = std::clamp(spec.hp1FcHz, 5.0, 0.44 * fs_);
        const double kHp = std::tan(std::numbers::pi * fcHp / fs_);
        hpNorm_ = 1.0 / (1.0 + kHp);
        hpA1_ = (kHp - 1.0) * hpNorm_;

        reset();
    }

    void reset() noexcept
    {
        hpState_ = 0.0;
        lpX1_ = 0.0;
        lpY1_ = 0.0;
        pendingImpulse_ = 0.0;
    }

    void triggerOn() noexcept
    {
        if (active_)
        {
            pendingImpulse_ += ampAbs_;
        }
    }

    bool isActive() const noexcept
    {
        return (pendingImpulse_ != 0.0) || (std::abs(hpState_) > 1e-12) || (std::abs(lpY1_) > 1e-12);
    }

    double processSample() noexcept
    {
        if (!active_)
        {
            return 0.0;
        }
        const double x0 = pendingImpulse_;
        pendingImpulse_ = 0.0;
        if (x0 == 0.0 && std::abs(hpState_) < 1e-18 && std::abs(lpY1_) < 1e-18)
        {
            hpState_ = 0.0;
            lpX1_ = 0.0;
            lpY1_ = 0.0;
            return 0.0;
        }
        // Exact (1 - z^-1)-cancelled HP1 step response: y_hp[n] = hpNorm_ * x0 - hpA1_ * y_hp[n-1]
        double yHp = hpNorm_ * x0 - hpA1_ * hpState_;
        if (std::abs(yHp) < 1e-30)
        {
            yHp = 0.0;
        }
        hpState_ = yHp;
        // Exact direct-bilinear LP1: y_lp[n] = lpB0_ * yHp + lpB1_ * lpX1_ - lpA1_ * lpY1_
        double yLp = lpB0_ * yHp + lpB1_ * lpX1_ - lpA1_ * lpY1_;
        if (std::abs(yLp) < 1e-30)
        {
            yLp = 0.0;
        }
        lpX1_ = yHp;
        lpY1_ = yLp;
        return yLp;
    }

private:
    double fs_ = 48000.0;
    bool active_ = false;
    double ampAbs_ = 0.0;
    double lpB0_ = 0.0;
    double lpB1_ = 0.0;
    double lpA1_ = 0.0;
    double hpNorm_ = 0.0;
    double hpA1_ = 0.0;
    double hpState_ = 0.0;
    double lpX1_ = 0.0;
    double lpY1_ = 0.0;
    double pendingImpulse_ = 0.0;
};

} // namespace ke310::dsp
