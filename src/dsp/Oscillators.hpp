// Bandlimited Chebyshev staircase oscillator (v2), PolyBLEP staircase (v1 presets),
// KE-310 TOS integer dividers (exp02/exp64), independent Pedal integer divider (exp70/exp71/exp75/exp80),
// and Vibrato LFO.
#pragma once

#include "KE310Params.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace ke310::dsp
{

inline double wrap01(double x) noexcept
{
    const double w = x - std::floor(x);
    return (w >= 1.0) ? 0.0 : w;
}

inline double polyblepResidual(double p, double dt) noexcept
{
    if (p < dt)
    {
        const double u = p / dt;
        return u + u - u * u - 1.0;
    }
    if (p > 1.0 - dt)
    {
        const double u = (p - 1.0) / dt;
        return u * u + u + u + 1.0;
    }
    return 0.0;
}

inline double polyblepSquare(double phase, double dt, double duty = 0.5) noexcept
{
    const double p = wrap01(phase);
    const double dtSafe = std::clamp(dt, 1e-7, 0.24);
    const double dutySafe = std::clamp(duty, 0.15, 0.85);
    double sq = (p < dutySafe) ? 1.0 : -1.0;
    sq += polyblepResidual(p, dtSafe);
    const double pFall = wrap01(p + (1.0 - dutySafe));
    sq -= polyblepResidual(pFall, dtSafe);
    const double nyqAtt = std::clamp((0.46 - dt) / 0.06, 0.0, 1.0);
    return sq * nyqAtt;
}

inline double staircaseWave(double phase, double dt, const SourceParams& src, double fs,
                            double bleedSubOct = 0.0, double phaseSub = 0.0) noexcept
{
    const double skewSec = src.dutySkewUs * 1e-6;
    const double duty1 = 0.5 + std::clamp(skewSec * (dt * fs), -0.15, 0.15);
    double out = src.w1 * polyblepSquare(phase, dt, duty1);

    if (std::abs(src.w2) > 1e-6)
    {
        const double dt2 = 2.0 * dt;
        double gain2 = src.w2;
        if (src.top2fCeilHz > 0.0)
        {
            const double f2 = dt2 * fs;
            if (f2 > src.top2fCeilHz)
            {
                const double scale = std::clamp(1.0 - (f2 - src.top2fCeilHz) / 800.0, 0.15, 1.0);
                gain2 = src.w2 * scale;
            }
        }
        const double duty2 = 0.5 + std::clamp(skewSec * (dt2 * fs), -0.15, 0.15);
        out += gain2 * polyblepSquare(2.0 * phase, dt2, duty2);
    }

    if (std::abs(src.w4) > 1e-6)
    {
        out += src.w4 * polyblepSquare(4.0 * phase, 4.0 * dt, 0.5);
    }

    if (std::abs(src.w8) > 1e-6)
    {
        out += src.w8 * polyblepSquare(8.0 * phase, 8.0 * dt, 0.5);
    }

    if (std::abs(bleedSubOct) > 1e-6)
    {
        out += bleedSubOct * polyblepSquare(phaseSub, 0.5 * dt, 0.5);
    }

    return out;
}

// Bandlimited zero-aliasing synchronous-divider staircase table mirroring
// research_v2/dsp_proto/oscillators.py::staircase_harmonic_complex & render_staircase_additive.
class BandlimitedStaircaseTable
{
public:
    static constexpr std::size_t kMaxHarmonics = 256;
    static constexpr std::size_t kWaveTableSize = 2048;
    static constexpr std::size_t kWaveTableStride = kWaveTableSize + 3; // [N-1, 0..N-1, 0, 1] guard points

    void prepare(double f0Hz,
                 const double* weights,
                 std::size_t numWeights,
                 double dutyBias,
                 double timeSkewUs,
                 double fs,
                 double maxFreqHz = 19000.0) noexcept
    {
        const double nyq = std::min(maxFreqHz, 0.48 * fs);
        const int maxH = std::clamp(static_cast<int>(std::floor(nyq / std::max(f0Hz, 1.0))), 1,
                                    static_cast<int>(kMaxHarmonics));
        maxH_ = static_cast<std::size_t>(maxH);
        std::fill_n(re_.data(), maxH_, 0.0);
        std::fill_n(im_.data(), maxH_, 0.0);

        const double skewS = timeSkewUs * 1e-6;
        hasAsym_ = (std::abs(dutyBias) > 1e-12) || (std::abs(skewS * f0Hz) > 1e-12);

        if (!hasAsym_)
        {
            for (int h = 1; h <= maxH; ++h)
            {
                const unsigned tz = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(h)));
                const int m = h >> tz;
                if (tz < numWeights)
                {
                    re_[static_cast<std::size_t>(h - 1)] = (4.0 / std::numbers::pi) * weights[tz] / static_cast<double>(m);
                }
            }
        }
        else
        {
            for (std::size_t k = 0; k < numWeights; ++k)
            {
                const double wk = weights[k];
                if (std::abs(wk) < 1e-12)
                {
                    continue;
                }
                const int stride = 1 << static_cast<int>(k);
                const double fk = static_cast<double>(stride) * f0Hz;
                const double sgnK = (wk >= 0.0) ? 1.0 : -1.0;
                const double dk = std::clamp(0.5 + sgnK * (dutyBias + skewS * fk), 0.05, 0.95);
                const int maxR = maxH / stride;
                for (int r = 1; r <= maxR; ++r)
                {
                    const int h = r * stride;
                    const double ang = static_cast<double>(r) * std::numbers::pi * dk;
                    const double amp = (4.0 / std::numbers::pi) * wk / static_cast<double>(r) * std::sin(ang);
                    const double ph = -ang;
                    const std::size_t hi = static_cast<std::size_t>(h - 1);
                    re_[hi] += amp * std::cos(ph);
                    im_[hi] += amp * std::sin(ph);
                }
            }
        }

        double sumSq = 0.0;
        for (std::size_t i = 0; i < maxH_; ++i)
        {
            const double p = re_[i] * re_[i] + im_[i] * im_[i];
            if (p < 1e-14)
            {
                re_[i] = 0.0;
                im_[i] = 0.0;
            }
            else
            {
                sumSq += p;
            }
        }
        rawSteadyRms_ = std::sqrt(0.5 * sumSq);
    }

    double evalChebyshev(double phaseRad, std::size_t maxHarmonicOverride = 0) const noexcept
    {
        const std::size_t lim = (maxHarmonicOverride > 0 && maxHarmonicOverride < maxH_) ? maxHarmonicOverride : maxH_;
        if (lim == 0)
        {
            return 0.0;
        }
        const double s1 = std::sin(phaseRad);
        const double twoC1 = 2.0 * std::cos(phaseRad);
        double y = 0.0;

        if (!hasAsym_)
        {
            double sPrev = 0.0; // sin(0)
            double sCurr = s1;  // sin(phi)
            for (std::size_t i = 0; i < lim; ++i)
            {
                y += re_[i] * sCurr;
                const double sNext = twoC1 * sCurr - sPrev;
                sPrev = sCurr;
                sCurr = sNext;
            }
        }
        else
        {
            double cPrev = 1.0;        // cos(0)
            double sPrev = 0.0;        // sin(0)
            double cCurr = 0.5 * twoC1; // cos(phi)
            double sCurr = s1;         // sin(phi)
            for (std::size_t i = 0; i < lim; ++i)
            {
                y += re_[i] * cCurr - im_[i] * sCurr;
                const double cNext = twoC1 * cCurr - cPrev;
                const double sNext = twoC1 * sCurr - sPrev;
                cPrev = cCurr;
                sPrev = sCurr;
                cCurr = cNext;
                sCurr = sNext;
            }
        }
        return y;
    }

    // Synthesizes a 2048-point bandlimited periodic wavetable (with 3 guard points) via zero-alloc
    // unnormalized radix-2 Cooley-Tukey inverse FFT. Exact match to evalChebyshev() at every grid point.
    void fillWavetable(float* dstWithGuard,
                       std::array<double, kWaveTableSize>& fftRe,
                       std::array<double, kWaveTableSize>& fftIm) const noexcept
    {
        constexpr std::size_t N = kWaveTableSize;
        fftRe.fill(0.0);
        fftIm.fill(0.0);

        const std::size_t lim = std::min(maxH_, (N / 2u) - 1u);
        if (!hasAsym_)
        {
            for (std::size_t h = 1; h <= lim; ++h)
            {
                fftIm[h] = -re_[h - 1];
            }
        }
        else
        {
            for (std::size_t h = 1; h <= lim; ++h)
            {
                fftRe[h] = re_[h - 1];
                fftIm[h] = im_[h - 1];
            }
        }

        // In-place bit-reversal permutation
        for (std::size_t i = 1, j = 0; i < N; ++i)
        {
            std::size_t bit = N >> 1u;
            for (; (j & bit) != 0u; bit >>= 1u)
            {
                j ^= bit;
            }
            j ^= bit;
            if (i < j)
            {
                std::swap(fftRe[i], fftRe[j]);
                std::swap(fftIm[i], fftIm[j]);
            }
        }

        // In-place unnormalized inverse radix-2 butterflies (exp(+i 2pi k n / N))
        for (std::size_t len = 2; len <= N; len <<= 1u)
        {
            const double ang = (2.0 * std::numbers::pi) / static_cast<double>(len);
            const double wLenRe = std::cos(ang);
            const double wLenIm = std::sin(ang);
            const std::size_t half = len >> 1u;
            for (std::size_t i = 0; i < N; i += len)
            {
                double wRe = 1.0;
                double wIm = 0.0;
                for (std::size_t k = 0; k < half; ++k)
                {
                    const std::size_t u = i + k;
                    const std::size_t v = u + half;
                    const double tRe = wRe * fftRe[v] - wIm * fftIm[v];
                    const double tIm = wRe * fftIm[v] + wIm * fftRe[v];
                    fftRe[v] = fftRe[u] - tRe;
                    fftIm[v] = fftIm[u] - tIm;
                    fftRe[u] += tRe;
                    fftIm[u] += tIm;
                    const double nwRe = wRe * wLenRe - wIm * wLenIm;
                    wIm = wRe * wLenIm + wIm * wLenRe;
                    wRe = nwRe;
                }
            }
        }

        dstWithGuard[0] = static_cast<float>(fftRe[N - 1]);
        for (std::size_t j = 0; j < N; ++j)
        {
            dstWithGuard[j + 1] = static_cast<float>(fftRe[j]);
        }
        dstWithGuard[N + 1] = static_cast<float>(fftRe[0]);
        dstWithGuard[N + 2] = static_cast<float>(fftRe[1]);
    }

    // Branchless O(1) 4-point Catmull-Rom cubic Hermite lookup for ph01 in [0, 1).
    static double evalWavetableCubic(const float* tbl, double ph01) noexcept
    {
        const double pos = ph01 * static_cast<double>(kWaveTableSize);
        const std::size_t iRaw = static_cast<std::size_t>(pos);
        const double t = pos - static_cast<double>(iRaw);
        const std::size_t i = iRaw & (kWaveTableSize - 1u);
        const double y0 = static_cast<double>(tbl[i]);
        const double y1 = static_cast<double>(tbl[i + 1]);
        const double y2 = static_cast<double>(tbl[i + 2]);
        const double y3 = static_cast<double>(tbl[i + 3]);
        const double c0 = y1;
        const double c1 = 0.5 * (y2 - y0);
        const double c2 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3;
        const double c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2);
        return ((c3 * t + c2) * t + c1) * t + c0;
    }

    std::size_t maxHarmonic() const noexcept { return maxH_; }
    double re(std::size_t h1Based) const noexcept { return (h1Based >= 1 && h1Based <= maxH_) ? re_[h1Based - 1] : 0.0; }
    double im(std::size_t h1Based) const noexcept { return (h1Based >= 1 && h1Based <= maxH_) ? im_[h1Based - 1] : 0.0; }
    double amp(std::size_t h1Based) const noexcept
    {
        if (h1Based < 1 || h1Based > maxH_)
        {
            return 0.0;
        }
        const std::size_t idx = h1Based - 1;
        return std::hypot(re_[idx], im_[idx]);
    }
    double rawSteadyRms() const noexcept { return rawSteadyRms_; }
    bool hasAsymmetry() const noexcept { return hasAsym_; }

private:
    std::array<double, kMaxHarmonics> re_{};
    std::array<double, kMaxHarmonics> im_{};
    std::size_t maxH_ = 0;
    bool hasAsym_ = false;
    double rawSteadyRms_ = 0.0;
};

class TOSTuningTable
{
public:
    void prepare(double a4Hz = kTuningParams.a4HzDefault, bool vintageTos = true) noexcept
    {
        a4Hz_ = a4Hz;
        vintageTos_ = vintageTos;
        const double divA = static_cast<double>(kTuningParams.tosDividers[9]);

        for (int pc = 0; pc < 12; ++pc)
        {
            const double ideal = a4Hz_ * std::pow(2.0, static_cast<double>(pc - 9) / 12.0);
            if (vintageTos_)
            {
                const int rawDiv = kTuningParams.tosDividers[static_cast<std::size_t>(pc)];
                const double normDiv = (pc == 0 && rawDiv < 300) ? static_cast<double>(rawDiv * 2) : static_cast<double>(rawDiv);
                pcFreqsOct4_[static_cast<std::size_t>(pc)] = a4Hz_ * (divA / normDiv);
            }
            else
            {
                pcFreqsOct4_[static_cast<std::size_t>(pc)] = ideal;
            }
        }
    }

    double noteFreq(int midiNote) const noexcept
    {
        const int pc = ((midiNote % 12) + 12) % 12;
        const int oct = ((midiNote - pc) / 12) - 1; // A4 (MIDI 69) -> oct 4
        return pcFreqsOct4_[static_cast<std::size_t>(pc)] * std::pow(2.0, static_cast<double>(oct - 4));
    }

    double a4Hz() const noexcept { return a4Hz_; }
    bool vintageTos() const noexcept { return vintageTos_; }

private:
    double a4Hz_ = kTuningParams.a4HzDefault;
    bool vintageTos_ = true;
    std::array<double, 12> pcFreqsOct4_{};
};

class PedalVCO
{
public:
    void reset() noexcept
    {
        heldNotes_.fill(false);
    }

    void setConfig(double a4Hz, bool vintageDivider) noexcept
    {
        a4Hz_ = a4Hz;
        vintageStretch_ = vintageDivider;
    }

    void setVintageStretch(bool vintageDivider) noexcept { vintageStretch_ = vintageDivider; }
    bool vintageStretch() const noexcept { return vintageStretch_; }
    double a4Hz() const noexcept { return a4Hz_; }

    int noteOn(int midiNote) noexcept
    {
        if (midiNote >= 0 && midiNote < 128)
        {
            heldNotes_[static_cast<std::size_t>(midiNote)] = true;
        }
        return activeNote();
    }

    int noteOff(int midiNote) noexcept
    {
        if (midiNote >= 0 && midiNote < 128)
        {
            heldNotes_[static_cast<std::size_t>(midiNote)] = false;
        }
        return activeNote();
    }

    int activeNote() const noexcept
    {
        for (int i = 0; i < 128; ++i)
        {
            if (heldNotes_[static_cast<std::size_t>(i)])
            {
                return i;
            }
        }
        return -1;
    }

    double noteFreq(int midiNote, int footageSemitones = 0) const noexcept
    {
        if (!vintageStretch_)
        {
            return a4Hz_ * std::pow(2.0, static_cast<double>(midiNote + footageSemitones - 69) / 12.0);
        }
        // Independent Pedal / ECB2 integer divider table M=[1017..506] for C2..C3 (MIDI 36..48)
        // with exact power-of-2 flip-flop octave scaling (C#3..B3 -> 2 * f_p / M, matching exp70/exp75).
        int octShift = 0;
        int idx = 0;
        if (midiNote > 48)
        {
            octShift = (midiNote - 37) / 12;
            idx = midiNote - 36 - 12 * octShift;
        }
        else if (midiNote < 36)
        {
            octShift = -((35 - midiNote) / 12 + 1);
            idx = midiNote - 36 - 12 * octShift;
        }
        else
        {
            idx = midiNote - 36;
        }
        const double fpEff = kTuningParams.pedalDividerClockFpHz * (a4Hz_ / kTuningParams.a4HzDefault);
        const double f8 = (fpEff / static_cast<double>(kTuningParams.pedalDividersC2ToC3[static_cast<std::size_t>(idx)]))
                        * std::pow(2.0, static_cast<double>(octShift));
        return f8 * std::pow(2.0, static_cast<double>(footageSemitones) / 12.0);
    }

private:
    double a4Hz_ = kTuningParams.a4HzDefault;
    bool vintageStretch_ = true;
    std::array<bool, 128> heldNotes_{};
};

class VibratoLFO
{
public:
    void prepare(double fs) noexcept
    {
        fs_ = fs;
        reset();
    }

    void reset() noexcept
    {
        phase_ = 0.0;
        delayEnv_ = 0.0;
    }

    void triggerDelayRestart() noexcept
    {
        delayEnv_ = 0.0;
    }

    void processBlock(int nSamples, bool vibratoOn, bool vibratoFast, bool delayVibrato,
                      bool anyKeyHeld, double* pitchMultOut, double* ampMultOut) noexcept
    {
        if (!(vibratoOn || delayVibrato))
        {
            delayEnv_ = 0.0;
            for (int i = 0; i < nSamples; ++i)
            {
                pitchMultOut[i] = 1.0;
                ampMultOut[i] = 1.0;
            }
            return;
        }

        double rateHz = 5.348;
        double depthCents = 11.01;
        double amDb = 0.24;
        double rampTauS = 0.005;

        if (vibratoFast)
        {
            rateHz = 6.294;
            depthCents = 8.30;
            amDb = 0.27;
            rampTauS = 0.005;
        }
        else if (delayVibrato)
        {
            rateHz = 5.295;
            depthCents = 16.18;
            amDb = 0.48;
            rampTauS = 0.72;
        }

        const double inc = rateHz / fs_;
        const bool useDelayRamp = (delayVibrato && !vibratoOn);
        const double target = anyKeyHeld ? 1.0 : 0.0;
        const double coeff = useDelayRamp ? std::exp(-1.0 / (rampTauS * fs_)) : 0.0;
        double e = useDelayRamp ? delayEnv_ : 1.0;

        for (int i = 0; i < nSamples; ++i)
        {
            const double ph = wrap01(phase_ + inc * static_cast<double>(i));
            const double tri = 1.0 - 4.0 * std::abs(wrap01(ph + 0.25) - 0.5);

            double effEnv = 1.0;
            if (useDelayRamp)
            {
                e = target + coeff * (e - target);
                effEnv = (rampTauS > 0.1) ? (e * (0.3 + 0.7 * e)) : e;
            }

            const double modCents = tri * depthCents * effEnv;
            pitchMultOut[i] = std::pow(2.0, modCents / 1200.0);
            ampMultOut[i] = std::pow(10.0, (tri * amDb * effEnv) / 20.0);
        }

        phase_ = wrap01(phase_ + inc * static_cast<double>(nSamples));
        delayEnv_ = e;
    }

private:
    double fs_ = 48000.0;
    double phase_ = 0.0;
    double delayEnv_ = 0.0;
};

} // namespace ke310::dsp
