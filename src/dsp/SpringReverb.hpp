// Physically modeled coupled 2-spring dispersive waveguide reverb for the KE-310.
// 1-to-1 C++20 port of research/dsp_proto/spring_reverb.py using deterministically
// derived parameters in SpringReverbParams.hpp.
// All ring buffers are allocated strictly inside prepare(); processBlock() executes lock-free with zero allocations.
#pragma once

#include "Biquad.hpp"
#include "SpringReverbParams.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

namespace ke310::dsp
{

template <std::size_t MaxStages>
class Allpass2Group
{
public:
    void prepare(std::size_t nStages, double rRef48k, double fpHz, double fs, double refFs) noexcept
    {
        nStages_ = std::min(nStages, MaxStages);
        const double r = std::pow(rRef48k, refFs / fs);
        const double fpSafe = std::min(fpHz, 0.475 * fs);
        const double theta = 2.0 * std::numbers::pi * fpSafe / fs;
        a1_ = -2.0 * r * std::cos(theta);
        a2_ = r * r;
        reset();
    }

    void reset() noexcept
    {
        z1_.fill(0.0);
        z2_.fill(0.0);
    }

    void processInPlace(double* buf, int n) noexcept
    {
        if (nStages_ == 0 || n <= 0)
        {
            return;
        }
        const double a1 = a1_;
        const double a2 = a2_;
        const std::size_t stages = nStages_;
        for (int i = 0; i < n; ++i)
        {
            double v = buf[i];
            for (std::size_t sec = 0; sec < stages; ++sec)
            {
                const double y = a2 * v + z1_[sec];
                z1_[sec] = a1 * v - a1 * y + z2_[sec];
                z2_[sec] = v - a2 * y;
                v = y;
            }
            buf[i] = v;
        }
    }

private:
    std::size_t nStages_ = 0;
    double a1_ = 0.0;
    double a2_ = 0.0;
    std::array<double, MaxStages> z1_{};
    std::array<double, MaxStages> z2_{};
};

template <std::size_t MaxStages>
class Allpass1Group
{
public:
    void prepare(std::size_t nStages, double fcLfHz, double fs) noexcept
    {
        nStages_ = std::min(nStages, MaxStages);
        const double k = std::tan(std::numbers::pi * std::min(fcLfHz, 0.475 * fs) / fs);
        r_ = (1.0 - k) / (1.0 + k);
        reset();
    }

    void reset() noexcept
    {
        z_.fill(0.0);
    }

    void processInPlace(double* buf, int n) noexcept
    {
        if (nStages_ == 0 || n <= 0)
        {
            return;
        }
        const double r = r_;
        const std::size_t stages = nStages_;
        for (int i = 0; i < n; ++i)
        {
            double v = buf[i];
            for (std::size_t sec = 0; sec < stages; ++sec)
            {
                const double y = -r * v + z_[sec];
                z_[sec] = v + r * y;
                v = y;
            }
            buf[i] = v;
        }
    }

private:
    std::size_t nStages_ = 0;
    double r_ = 0.0;
    std::array<double, MaxStages> z_{};
};

class ThiranFracDelay
{
public:
    void prepare(double dFrac) noexcept
    {
        a_ = (1.0 - dFrac) / (1.0 + dFrac);
        reset();
    }

    void reset() noexcept
    {
        z_ = 0.0;
    }

    void processInPlace(double* buf, int n) noexcept
    {
        const double a = a_;
        double z = z_;
        for (int i = 0; i < n; ++i)
        {
            const double x = buf[i];
            const double y = a * x + z;
            z = x - a * y;
            buf[i] = y;
        }
        z_ = z;
    }

private:
    double a_ = 0.0;
    double z_ = 0.0;
};

class RingDelay
{
public:
    void prepare(int delaySamples)
    {
        buf_.assign(static_cast<std::size_t>(std::max(128, delaySamples)), 0.0);
        idx_ = 0;
    }

    void reset() noexcept
    {
        std::fill(buf_.begin(), buf_.end(), 0.0);
        idx_ = 0;
    }

    void peek(double* out, int n) const noexcept
    {
        const std::size_t len = buf_.size();
        const std::size_t count = static_cast<std::size_t>(n);
        const std::size_t first = std::min(count, len - idx_);
        std::copy_n(buf_.data() + idx_, first, out);
        if (first < count)
        {
            std::copy_n(buf_.data(), count - first, out + first);
        }
    }

    void pushPopInPlace(double* buf, int n) noexcept
    {
        const std::size_t len = buf_.size();
        std::size_t idx = idx_;
        for (int i = 0; i < n; ++i)
        {
            const double d = buf_[idx];
            buf_[idx] = buf[i];
            buf[i] = d;
            if (++idx >= len)
            {
                idx = 0;
            }
        }
        idx_ = idx;
    }

private:
    std::vector<double> buf_{};
    std::size_t idx_ = 0;
};

class OneWaySpring
{
public:
    void prepare(const spring_reverb::SpringSpec& spec, double fcLfHz, double fs, double refFs)
    {
        const double totalSamp = spec.pureDelayMs * fs / 1000.0;
        const int intDelay = std::max(128, static_cast<int>(std::floor(totalSamp - 0.5)));
        const double dFrac = totalSamp - static_cast<double>(intDelay);

        apA_.prepare(spec.dispersionGroups[0].nStages, spec.dispersionGroups[0].rRef48k,
                     spec.dispersionGroups[0].fpHz, fs, refFs);
        apB_.prepare(spec.dispersionGroups[1].nStages, spec.dispersionGroups[1].rRef48k,
                     spec.dispersionGroups[1].fpHz, fs, refFs);
        apLf_.prepare(spec.lfDispersionStages, fcLfHz, fs);
        damp_.design(spec.damping.sections, spec.damping.numSections, spec.damping.gainDb1Way, fs);
        fracDelay_.prepare(dFrac);
        ringDelay_.prepare(intDelay);
        reset();
    }

    void reset() noexcept
    {
        apA_.reset();
        apB_.reset();
        apLf_.reset();
        damp_.reset();
        fracDelay_.reset();
        ringDelay_.reset();
    }

    void peek(double* out, int n) const noexcept
    {
        ringDelay_.peek(out, n);
    }

    void stepInPlace(double* buf, int n) noexcept
    {
        apA_.processInPlace(buf, n);
        apB_.processInPlace(buf, n);
        apLf_.processInPlace(buf, n);
        damp_.processInPlace(buf, n);
        fracDelay_.processInPlace(buf, n);
        ringDelay_.pushPopInPlace(buf, n);
    }

    const BiquadCascade<spring_reverb::kNumDampingSections>& dampingFilter() const noexcept { return damp_; }

private:
    Allpass2Group<spring_reverb::kMaxAllpass2Stages> apA_{};
    Allpass2Group<spring_reverb::kMaxAllpass2Stages> apB_{};
    Allpass1Group<spring_reverb::kMaxAllpass1Stages> apLf_{};
    BiquadCascade<spring_reverb::kNumDampingSections> damp_{};
    ThiranFracDelay fracDelay_{};
    RingDelay ringDelay_{};
};

struct SpringReverbDebugBuffers
{
    double* dryLoaded = nullptr;
    double* ioFiltered = nullptr;
    double* spring1Out = nullptr;
    double* spring2Out = nullptr;
    double* wetOut = nullptr;
    double* mixOut = nullptr;
};

class SpringReverb
{
public:
    static constexpr int kMaxScratch = 128;

    void prepare(double fs)
    {
        fs_ = fs;
        constexpr std::array<FilterSectionSpec, 1> kDryHpSpec = {{
            FilterSectionSpec{FilterType::HP1, spring_reverb::kDryLoading.fcLoadHz, 0.70710678, 0.0},
        }};
        dryLoadHp_.design(kDryHpSpec, 1, 0.0, fs_);
        ioFilter_.design(spring_reverb::kIoFilter.sections, spring_reverb::kIoFilter.numSections,
                         spring_reverb::kIoFilter.gainDb, fs_);

        const double fcLf = spring_reverb::kCoupling.lfDispersionFcHz;
        const double refFs = spring_reverb::kReferenceSampleRateHz;
        s1Fwd_.prepare(spring_reverb::kSprings[0], fcLf, fs_, refFs);
        s1Bwd_.prepare(spring_reverb::kSprings[0], fcLf, fs_, refFs);
        s2Fwd_.prepare(spring_reverb::kSprings[1], fcLf, fs_, refFs);
        s2Bwd_.prepare(spring_reverb::kSprings[1], fcLf, fs_, refFs);
        reset();
    }

    void reset() noexcept
    {
        dryLoadHp_.reset();
        ioFilter_.reset();
        s1Fwd_.reset();
        s1Bwd_.reset();
        s2Fwd_.reset();
        s2Bwd_.reset();
    }

    void processBlock(double* inOut, int n, double amount) noexcept
    {
        processImpl(inOut, inOut, n, amount, nullptr);
    }

    void processBlockDebug(const double* in, int n, double amount, const SpringReverbDebugBuffers& dbg) noexcept
    {
        processImpl(in, dbg.mixOut, n, amount, &dbg);
    }

    const BiquadCascade<1>& dryLoadFilter() const noexcept { return dryLoadHp_; }
    const BiquadCascade<spring_reverb::kNumIoFilterSections>& ioFilter() const noexcept { return ioFilter_; }
    const BiquadCascade<spring_reverb::kNumDampingSections>& spring1DampingFilter() const noexcept
    {
        return s1Fwd_.dampingFilter();
    }
    const BiquadCascade<spring_reverb::kNumDampingSections>& spring2DampingFilter() const noexcept
    {
        return s2Fwd_.dampingFilter();
    }

private:
    void processImpl(const double* in, double* mixOut, int n, double amount,
                     const SpringReverbDebugBuffers* dbg) noexcept
    {
        if (n <= 0 || in == nullptr)
        {
            return;
        }
        const double amt = std::clamp(amount, 0.0, 1.0);
        const double loadDepth = (amt > 0.0)
            ? (spring_reverb::kDryLoading.depthMax * std::pow(amt, spring_reverb::kDryLoading.qLoad))
            : 0.0;
        const double wetGain = (amt > 0.0)
            ? (spring_reverb::kMix.wetOutputGain * std::pow(amt, spring_reverb::kMix.knobTaperExponent))
            : 0.0;

        constexpr double cosTh = spring_reverb::kCoupling.cosTheta;
        constexpr double sinTh = spring_reverb::kCoupling.sinTheta;
        constexpr double inv1 = static_cast<double>(spring_reverb::kSprings[0].roundtripInversionSign);
        constexpr double inv2 = static_cast<double>(spring_reverb::kSprings[1].roundtripInversionSign);
        constexpr double even1 = spring_reverb::kSprings[0].evenTapGain;
        constexpr double even2 = spring_reverb::kSprings[1].evenTapGain;

        const bool inPlace = (in == mixOut);
        int offset = 0;
        while (offset < n)
        {
            const int chunk = std::min(kMaxScratch, n - offset);
            const std::size_t uChunk = static_cast<std::size_t>(chunk);
            std::copy_n(in + offset, uChunk, xBuf_.data());
            dryLoadHp_.processBlock(xBuf_.data(), dryHpBuf_.data(), chunk);

            if (amt <= 0.0)
            {
                if (mixOut != nullptr && !inPlace)
                {
                    std::copy_n(xBuf_.data(), uChunk, mixOut + offset);
                }
                if (dbg != nullptr)
                {
                    if (dbg->dryLoaded != nullptr) { std::copy_n(xBuf_.data(), uChunk, dbg->dryLoaded + offset); }
                    if (dbg->ioFiltered != nullptr) { std::fill_n(dbg->ioFiltered + offset, uChunk, 0.0); }
                    if (dbg->spring1Out != nullptr) { std::fill_n(dbg->spring1Out + offset, uChunk, 0.0); }
                    if (dbg->spring2Out != nullptr) { std::fill_n(dbg->spring2Out + offset, uChunk, 0.0); }
                    if (dbg->wetOut != nullptr) { std::fill_n(dbg->wetOut + offset, uChunk, 0.0); }
                }
                offset += chunk;
                continue;
            }

            ioFilter_.processBlock(xBuf_.data(), drvBuf_.data(), chunk);
            s1Bwd_.peek(b1Buf_.data(), chunk);
            s2Bwd_.peek(b2Buf_.data(), chunk);

            for (int i = 0; i < chunk; ++i)
            {
                const std::size_t ui = static_cast<std::size_t>(i);
                const double coupledB1 = cosTh * b1Buf_[ui] - sinTh * b2Buf_[ui];
                const double coupledB2 = sinTh * b1Buf_[ui] + cosTh * b2Buf_[ui];
                f1Buf_[ui] = drvBuf_[ui] + inv1 * coupledB1;
                f2Buf_[ui] = drvBuf_[ui] + inv2 * coupledB2;
            }

            s1Fwd_.stepInPlace(f1Buf_.data(), chunk);
            s2Fwd_.stepInPlace(f2Buf_.data(), chunk);

            for (int i = 0; i < chunk; ++i)
            {
                const std::size_t ui = static_cast<std::size_t>(i);
                b1InBuf_[ui] = cosTh * f1Buf_[ui] - sinTh * f2Buf_[ui];
                b2InBuf_[ui] = sinTh * f1Buf_[ui] + cosTh * f2Buf_[ui];
            }

            s1Bwd_.stepInPlace(b1InBuf_.data(), chunk);
            s2Bwd_.stepInPlace(b2InBuf_.data(), chunk);

            for (int i = 0; i < chunk; ++i)
            {
                const std::size_t ui = static_cast<std::size_t>(i);
                const double dl = xBuf_[ui] - loadDepth * dryHpBuf_[ui];
                const double s1 = f1Buf_[ui] + even1 * b1Buf_[ui];
                const double s2 = f2Buf_[ui] + even2 * b2Buf_[ui];
                const double wScaled = wetGain * (0.5 * (s1 + s2));
                const double mix = dl + wScaled;

                if (mixOut != nullptr)
                {
                    mixOut[offset + i] = mix;
                }
                if (dbg != nullptr)
                {
                    if (dbg->dryLoaded != nullptr) { dbg->dryLoaded[offset + i] = dl; }
                    if (dbg->ioFiltered != nullptr) { dbg->ioFiltered[offset + i] = drvBuf_[ui]; }
                    if (dbg->spring1Out != nullptr) { dbg->spring1Out[offset + i] = s1; }
                    if (dbg->spring2Out != nullptr) { dbg->spring2Out[offset + i] = s2; }
                    if (dbg->wetOut != nullptr) { dbg->wetOut[offset + i] = wScaled; }
                }
            }

            offset += chunk;
        }
    }

    double fs_ = 48000.0;
    BiquadCascade<1> dryLoadHp_{};
    BiquadCascade<spring_reverb::kNumIoFilterSections> ioFilter_{};
    OneWaySpring s1Fwd_{};
    OneWaySpring s1Bwd_{};
    OneWaySpring s2Fwd_{};
    OneWaySpring s2Bwd_{};

    std::array<double, kMaxScratch> xBuf_{};
    std::array<double, kMaxScratch> dryHpBuf_{};
    std::array<double, kMaxScratch> drvBuf_{};
    std::array<double, kMaxScratch> b1Buf_{};
    std::array<double, kMaxScratch> b2Buf_{};
    std::array<double, kMaxScratch> f1Buf_{};
    std::array<double, kMaxScratch> f2Buf_{};
    std::array<double, kMaxScratch> b1InBuf_{};
    std::array<double, kMaxScratch> b2InBuf_{};
};

} // namespace ke310::dsp
