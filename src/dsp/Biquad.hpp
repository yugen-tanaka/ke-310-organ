// Sample-rate-independent RBJ biquad cascades (DF2T), matched-48k multirate design,
// exact derivative step cancellation for AC-coupled keying steps, and Cytomic TPT/ZDF SVF.
#pragma once

#include "FilterTypes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>

namespace ke310::dsp
{

struct BiquadCoeffs
{
    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a1 = 0.0;
    double a2 = 0.0;
};

inline BiquadCoeffs designSection(const FilterSectionSpec& spec, double fs) noexcept
{
    double fcMin = 5.0;
    double fcMax = 0.47 * fs;
    if (spec.type == FilterType::LP1 || spec.type == FilterType::LP2)
    {
        fcMin = 15.0;
    }
    else if (spec.type == FilterType::HP1 || spec.type == FilterType::HP2)
    {
        fcMin = 10.0;
    }
    else if (spec.type == FilterType::Peaking)
    {
        fcMin = 20.0;
    }
    const double fcSafe = std::clamp(spec.freqHz, fcMin, fcMax);
    const double q = std::max(0.05, spec.q);

    if (spec.type == FilterType::LP1)
    {
        const double k = std::tan(std::numbers::pi * fcSafe / fs);
        const double norm = 1.0 / (1.0 + k);
        return BiquadCoeffs{k * norm, k * norm, 0.0, (k - 1.0) * norm, 0.0};
    }
    if (spec.type == FilterType::HP1)
    {
        const double k = std::tan(std::numbers::pi * fcSafe / fs);
        const double norm = 1.0 / (1.0 + k);
        return BiquadCoeffs{norm, -norm, 0.0, (k - 1.0) * norm, 0.0};
    }
    if (spec.type == FilterType::Allpass1)
    {
        const double k = std::tan(std::numbers::pi * fcSafe / fs);
        const double a = (k - 1.0) / (k + 1.0);
        return BiquadCoeffs{a, 1.0, 0.0, a, 0.0};
    }

    const double w0 = 2.0 * std::numbers::pi * fcSafe / fs;
    const double cosW0 = std::cos(w0);
    const double sinW0 = std::sin(w0);
    const double alpha = sinW0 / (2.0 * q);

    double b0 = 1.0, b1 = 0.0, b2 = 0.0;
    double a0 = 1.0, a1 = 0.0, a2 = 0.0;

    switch (spec.type)
    {
        case FilterType::LP2:
            b0 = 0.5 * (1.0 - cosW0);
            b1 = 1.0 - cosW0;
            b2 = 0.5 * (1.0 - cosW0);
            a0 = 1.0 + alpha;
            a1 = -2.0 * cosW0;
            a2 = 1.0 - alpha;
            break;

        case FilterType::HP2:
            b0 = 0.5 * (1.0 + cosW0);
            b1 = -(1.0 + cosW0);
            b2 = 0.5 * (1.0 + cosW0);
            a0 = 1.0 + alpha;
            a1 = -2.0 * cosW0;
            a2 = 1.0 - alpha;
            break;

        case FilterType::BP2:
            b0 = alpha;
            b1 = 0.0;
            b2 = -alpha;
            a0 = 1.0 + alpha;
            a1 = -2.0 * cosW0;
            a2 = 1.0 - alpha;
            break;

        case FilterType::Peaking:
        {
            const double gdb = std::clamp(spec.gainDb, -36.0, 36.0);
            const double aLin = std::pow(10.0, gdb / 40.0);
            b0 = 1.0 + alpha * aLin;
            b1 = -2.0 * cosW0;
            b2 = 1.0 - alpha * aLin;
            a0 = 1.0 + alpha / aLin;
            a1 = -2.0 * cosW0;
            a2 = 1.0 - alpha / aLin;
            break;
        }

        case FilterType::LowShelf:
        {
            const double aLin = std::pow(10.0, spec.gainDb / 40.0);
            const double twoSqrtAAlpha = 2.0 * std::sqrt(aLin) * alpha;
            b0 = aLin * ((aLin + 1.0) - (aLin - 1.0) * cosW0 + twoSqrtAAlpha);
            b1 = 2.0 * aLin * ((aLin - 1.0) - (aLin + 1.0) * cosW0);
            b2 = aLin * ((aLin + 1.0) - (aLin - 1.0) * cosW0 - twoSqrtAAlpha);
            a0 = (aLin + 1.0) + (aLin - 1.0) * cosW0 + twoSqrtAAlpha;
            a1 = -2.0 * ((aLin - 1.0) + (aLin + 1.0) * cosW0);
            a2 = (aLin + 1.0) + (aLin - 1.0) * cosW0 - twoSqrtAAlpha;
            break;
        }

        case FilterType::HighShelf:
        {
            const double aLin = std::pow(10.0, spec.gainDb / 40.0);
            const double twoSqrtAAlpha = 2.0 * std::sqrt(aLin) * alpha;
            b0 = aLin * ((aLin + 1.0) + (aLin - 1.0) * cosW0 + twoSqrtAAlpha);
            b1 = -2.0 * aLin * ((aLin - 1.0) + (aLin + 1.0) * cosW0);
            b2 = aLin * ((aLin + 1.0) + (aLin - 1.0) * cosW0 - twoSqrtAAlpha);
            a0 = (aLin + 1.0) - (aLin - 1.0) * cosW0 + twoSqrtAAlpha;
            a1 = 2.0 * ((aLin - 1.0) - (aLin + 1.0) * cosW0);
            a2 = (aLin + 1.0) - (aLin - 1.0) * cosW0 - twoSqrtAAlpha;
            break;
        }

        case FilterType::LP1:
        case FilterType::HP1:
        case FilterType::Allpass1:
            break;
    }

    const double invA0 = 1.0 / a0;
    return BiquadCoeffs{b0 * invA0, b1 * invA0, b2 * invA0, a1 * invA0, a2 * invA0};
}

namespace detail
{

inline BiquadCoeffs minphaseFromMag2Cos(double c0, double c1, double c2, bool isFirstOrder) noexcept
{
    double valsMin = std::min(c0 - c1 + c2, c0 + c1 + c2);
    if (!isFirstOrder && std::abs(c2) > 1e-14)
    {
        const double xv = -c1 / (4.0 * c2);
        if (xv >= -1.0 && xv <= 1.0)
        {
            valsMin = std::min(valsMin, (c0 - c2) + c1 * xv + 2.0 * c2 * xv * xv);
        }
    }
    if (valsMin < 0.0)
    {
        c0 += (-valsMin + 1e-12);
    }

    if (isFirstOrder || std::abs(c2) < 1e-14)
    {
        const double sp = std::sqrt(std::max(c0 + c1, 0.0));
        const double sm = std::sqrt(std::max(c0 - c1, 0.0));
        return BiquadCoeffs{0.5 * (sp + sm), 0.5 * (sp - sm), 0.0, 0.0, 0.0};
    }

    const std::complex<double> aCoeff(0.5 * c2, 0.0);
    const std::complex<double> bCoeff(0.5 * c1, 0.0);
    const std::complex<double> cCoeff(c0 - c2, 0.0);
    const std::complex<double> sq = std::sqrt(bCoeff * bCoeff - 4.0 * aCoeff * cCoeff);
    const std::complex<double> u1 = (-bCoeff + sq) / (2.0 * aCoeff);
    const std::complex<double> u2 = (-bCoeff - sq) / (2.0 * aCoeff);

    auto pickInside = [](std::complex<double> uk) noexcept -> std::complex<double>
    {
        const std::complex<double> s = std::sqrt(uk * uk - 4.0);
        const std::complex<double> r1 = 0.5 * (uk + s);
        const std::complex<double> r2 = 0.5 * (uk - s);
        return (std::abs(r1) <= std::abs(r2)) ? r1 : r2;
    };

    const std::complex<double> z1 = pickInside(u1);
    const std::complex<double> z2 = pickInside(u2);
    const double p0 = 1.0;
    const double p1 = -(z1 + z2).real();
    const double p2 = (z1 * z2).real();

    const double d0 = (p0 + p1 + p2) * (p0 + p1 + p2);
    const double d1 = (p0 - p2) * (p0 - p2) + p1 * p1;
    const double d2 = (p0 - p1 + p2) * (p0 - p1 + p2);
    double den = d0;
    double num = std::max(c0 + c1 + c2, 0.0);
    if (d1 > den)
    {
        den = d1;
        num = std::max(c0 - c2, 0.0);
    }
    if (d2 > den)
    {
        den = d2;
        num = std::max(c0 - c1 + c2, 0.0);
    }
    const double g = std::sqrt(num / std::max(den, 1e-24));
    return BiquadCoeffs{g * p0, g * p1, g * p2, 0.0, 0.0};
}

inline void solve3x3(const std::array<std::array<double, 3>, 3>& aIn,
                     const std::array<double, 3>& bIn,
                     std::array<double, 3>& xOut) noexcept
{
    std::array<std::array<double, 4>, 3> m{};
    for (std::size_t r = 0; r < 3; ++r)
    {
        for (std::size_t c = 0; c < 3; ++c)
        {
            m[r][c] = aIn[r][c];
        }
        m[r][3] = bIn[r];
    }

    for (std::size_t col = 0; col < 3; ++col)
    {
        std::size_t piv = col;
        double best = std::abs(m[col][col]);
        for (std::size_t r = col + 1; r < 3; ++r)
        {
            const double val = std::abs(m[r][col]);
            if (val > best)
            {
                best = val;
                piv = r;
            }
        }
        if (piv != col)
        {
            std::swap(m[col], m[piv]);
        }
        const double diag = m[col][col];
        if (std::abs(diag) < 1e-18)
        {
            xOut = {1.0, 0.0, 0.0};
            return;
        }
        for (std::size_t r = col + 1; r < 3; ++r)
        {
            const double f = m[r][col] / diag;
            for (std::size_t c = col; c < 4; ++c)
            {
                m[r][c] -= f * m[col][c];
            }
        }
    }

    for (int r = 2; r >= 0; --r)
    {
        const std::size_t sr = static_cast<std::size_t>(r);
        double s = m[sr][3];
        for (std::size_t c = sr + 1; c < 3; ++c)
        {
            s -= m[sr][c] * xOut[c];
        }
        xOut[sr] = s / m[sr][sr];
    }
}

} // namespace detail

// Exact RBJ at 48 kHz; Matched-Z pole mapping + DC-anchored zero matching at other rates.
// Eliminates bilinear Nyquist warping and ill-conditioned 3x3 normal-equation gain drift across 44.1/88.2/96 kHz.
inline BiquadCoeffs designSectionMatched48k(const FilterSectionSpec& spec, double fs) noexcept
{
    constexpr double kRefFs = 48000.0;
    if (std::abs(fs - kRefFs) <= 1e-6 || spec.type == FilterType::Allpass1)
    {
        return designSection(spec, fs);
    }

    const BiquadCoeffs c48 = designSection(spec, kRefFs);
    const double ratio = kRefFs / fs;
    const double disc = c48.a1 * c48.a1 - 4.0 * c48.a2;
    double a1T = 0.0;
    double a2T = 0.0;

    if (disc >= 0.0)
    {
        const double sq = std::sqrt(disc);
        const double p1 = 0.5 * (-c48.a1 + sq);
        const double p2 = 0.5 * (-c48.a1 - sq);
        if (p1 < 0.0 && p2 < 0.0)
        {
            const double rT = std::pow(std::sqrt(p1 * p2), ratio);
            const double thT = std::min(std::numbers::pi - 1e-4, std::numbers::pi * ratio);
            a1T = -2.0 * rT * std::cos(thT);
            a2T = rT * rT;
        }
        else
        {
            auto mapReal = [ratio](double p) noexcept -> double
            {
                if (std::abs(p) < 1e-12)
                {
                    return 0.0;
                }
                return (p > 0.0) ? std::pow(p, ratio) : -std::pow(-p, ratio);
            };
            const double q1 = mapReal(p1);
            const double q2 = mapReal(p2);
            a1T = -(q1 + q2);
            a2T = q1 * q2;
        }
    }
    else
    {
        const double r = std::sqrt(std::max(c48.a2, 0.0));
        const double cosArg = std::clamp(-c48.a1 / (2.0 * std::max(r, 1e-15)), -1.0, 1.0);
        const double theta = std::acos(cosArg);
        const double rT = std::pow(r, ratio);
        const double thT = std::min(std::numbers::pi - 1e-4, theta * ratio);
        a1T = -2.0 * rT * std::cos(thT);
        a2T = rT * rT;
    }

    if (spec.type == FilterType::HP1)
    {
        return designSection(spec, fs);
    }

    if (spec.type == FilterType::HP2)
    {
        const double fRef = std::clamp(spec.freqHz * 2.0, 200.0, 12000.0);
        const double w48 = 2.0 * std::numbers::pi * fRef / kRefFs;
        const double wt = 2.0 * std::numbers::pi * fRef / fs;
        const std::complex<double> z48(std::cos(w48), -std::sin(w48));
        const std::complex<double> zt(std::cos(wt), -std::sin(wt));
        const std::complex<double> num48 = c48.b0 + c48.b1 * z48 + c48.b2 * z48 * z48;
        const std::complex<double> den48 = 1.0 + c48.a1 * z48 + c48.a2 * z48 * z48;
        const double h48 = std::abs(num48) / std::max(std::abs(den48), 1e-15);
        const double hDen = std::abs(1.0 + a1T * zt + a2T * zt * zt);
        const double hZ = std::abs((1.0 - zt) * (1.0 - zt));
        const double g = h48 * hDen / std::max(hZ, 1e-15);
        return BiquadCoeffs{g, -2.0 * g, g, a1T, a2T};
    }

    constexpr int kNumFreqs = 64;
    const double fLo = 20.0;
    const double fHi = std::min(16500.0, 0.48 * fs);
    const double logRatio = std::log(fHi / fLo);

    std::array<double, kNumFreqs> cw{};
    std::array<double, kNumFreqs> wtArr{};
    std::array<double, kNumFreqs> h48Sq{};
    std::array<double, kNumFreqs> targetSq{};

    const double dcG = (c48.b0 + c48.b1 + c48.b2) / (1.0 + c48.a1 + c48.a2);
    const double denDc = 1.0 + a1T + a2T;

    for (int i = 0; i < kNumFreqs; ++i)
    {
        const double f = fLo * std::exp(logRatio * (static_cast<double>(i) / static_cast<double>(kNumFreqs - 1)));
        const double w48 = 2.0 * std::numbers::pi * f / kRefFs;
        const double wt = 2.0 * std::numbers::pi * f / fs;
        wtArr[static_cast<std::size_t>(i)] = wt;
        cw[static_cast<std::size_t>(i)] = std::cos(wt);
        const std::complex<double> z48(std::cos(w48), -std::sin(w48));
        const std::complex<double> zt(std::cos(wt), -std::sin(wt));
        const std::complex<double> num48 = c48.b0 + c48.b1 * z48 + c48.b2 * z48 * z48;
        const std::complex<double> den48 = 1.0 + c48.a1 * z48 + c48.a2 * z48 * z48;
        h48Sq[static_cast<std::size_t>(i)] = std::norm(num48) / std::max(std::norm(den48), 1e-24);
        targetSq[static_cast<std::size_t>(i)] = h48Sq[static_cast<std::size_t>(i)] * std::norm(1.0 + a1T * zt + a2T * zt * zt);
    }

    if (spec.type == FilterType::LP1 || spec.type == FilterType::LP2)
    {
        const double dcTarget = std::max(dcG * denDc, 1e-15);
        std::array<double, kNumFreqs> tDb{};
        for (int i = 0; i < kNumFreqs; ++i)
        {
            const double mag = std::sqrt(targetSq[static_cast<std::size_t>(i)]) / dcTarget;
            tDb[static_cast<std::size_t>(i)] = 20.0 * std::log10(std::max(mag, 1e-4));
        }

        double bestErr = 1e30;
        double bestB0 = dcTarget;
        double bestB1 = 0.0;
        double bestB2 = 0.0;

        // Unit-circle symmetric zero pair: (1 - 2c z^-1 + z^-2) / (2 - 2c)
        if (spec.type == FilterType::LP1)
        {
            for (int k = 0; k <= 60; ++k)
            {
                const double c = -1.0 + 1.5 * (static_cast<double>(k) / 60.0);
                const double invDen = 1.0 / std::max(1.0 - c, 1e-6);
                double err = 0.0;
                for (int i = 0; i < kNumFreqs; ++i)
                {
                    const double m = std::abs(cw[static_cast<std::size_t>(i)] - c) * invDen;
                    const double d = 20.0 * std::log10(std::max(m, 1e-4)) - tDb[static_cast<std::size_t>(i)];
                    err += d * d;
                }
                if (err < bestErr)
                {
                    bestErr = err;
                    const double g = dcTarget / std::max(2.0 - 2.0 * c, 1e-9);
                    bestB0 = g;
                    bestB1 = -2.0 * c * g;
                    bestB2 = g;
                }
            }
        }
        else // FilterType::LP2: guaranteed minimum-phase zero pair (1 - 2*r*c z^-1 + r^2 z^-2)
        {
            constexpr std::array<double, 6> kZeroRadii = {{0.60, 0.75, 0.85, 0.92, 0.96, 1.00}};
            for (double rz : kZeroRadii)
            {
                const double b2Raw = rz * rz;
                const double b02Sum = 1.0 + b2Raw;
                for (int k = 0; k <= 66; ++k)
                {
                    const double c = -1.0 + 1.65 * (static_cast<double>(k) / 66.0);
                    const double b1Raw = -2.0 * rz * c;
                    const double dcRaw = b02Sum + b1Raw;
                    if (dcRaw < 1e-4)
                    {
                        continue;
                    }
                    const double invDcSq = 1.0 / (dcRaw * dcRaw);
                    const double pConst = 1.0 + b2Raw * b2Raw + b1Raw * b1Raw - 2.0 * b2Raw;
                    const double pCos = 2.0 * b1Raw * b02Sum;
                    const double pCos2 = 4.0 * b2Raw;
                    double err = 0.0;
                    for (int i = 0; i < kNumFreqs; ++i)
                    {
                        const double cv = cw[static_cast<std::size_t>(i)];
                        const double magSq = std::max((pConst + pCos * cv + pCos2 * cv * cv) * invDcSq, 1e-8);
                        const double d = 10.0 * std::log10(magSq) - tDb[static_cast<std::size_t>(i)];
                        err += d * d;
                    }
                    if (err < bestErr)
                    {
                        bestErr = err;
                        const double g = dcTarget / dcRaw;
                        if (fs > kRefFs)
                        {
                            // Reverse FIR numerator to keep |H| identical while matching 48 kHz group delay more closely
                            bestB0 = g * b2Raw;
                            bestB1 = g * b1Raw;
                            bestB2 = g;
                        }
                        else
                        {
                            bestB0 = g;
                            bestB1 = g * b1Raw;
                            bestB2 = g * b2Raw;
                        }
                    }
                }
            }
        }

        if (spec.type == FilterType::LP1 && fs <= kRefFs)
        {
            for (int k = 0; k <= 40; ++k)
            {
                const double r = static_cast<double>(k) / 40.0;
                const double invDen = 1.0 / (1.0 + r);
                double err = 0.0;
                for (int i = 0; i < kNumFreqs; ++i)
                {
                    const double m = std::sqrt(std::max(1.0 + r * r + 2.0 * r * cw[static_cast<std::size_t>(i)], 1e-12)) * invDen;
                    const double d = 20.0 * std::log10(std::max(m, 1e-4)) - tDb[static_cast<std::size_t>(i)];
                    err += d * d;
                }
                if (err < bestErr)
                {
                    bestErr = err;
                    const double g = dcTarget * invDen;
                    bestB0 = g;
                    bestB1 = g * r;
                    bestB2 = 0.0;
                }
            }
        }
        else if (spec.type == FilterType::LP2)
        {
            for (int k = 0; k <= 48; ++k)
            {
                const double r = -0.2 + 1.2 * (static_cast<double>(k) / 48.0);
                const double invDen = 1.0 / std::max((1.0 + r) * (1.0 + r), 1e-6);
                double err = 0.0;
                for (int i = 0; i < kNumFreqs; ++i)
                {
                    const double m = (1.0 + r * r + 2.0 * r * cw[static_cast<std::size_t>(i)]) * invDen;
                    const double d = 20.0 * std::log10(std::max(m, 1e-4)) - tDb[static_cast<std::size_t>(i)];
                    err += d * d;
                }
                if (err < bestErr)
                {
                    bestErr = err;
                    const double g = dcTarget * invDen;
                    if (fs > kRefFs && r >= 0.0)
                    {
                        bestB0 = r * r * g;
                        bestB1 = 2.0 * r * g;
                        bestB2 = g;
                    }
                    else
                    {
                        bestB0 = g;
                        bestB1 = 2.0 * r * g;
                        bestB2 = r * r * g;
                    }
                }
            }
        }

        return BiquadCoeffs{bestB0, bestB1, bestB2, a1T, a2T};
    }

    // Peaking / Shelves: exact DC-anchored [1 - cos(w), 1 - cos(2w)] relative LS with exact non-negativity bisection
    const double S = (dcG * denDc) * (dcG * denDc);
    const double sFloor = 1e-6 * std::max(S, 1e-12);
    double a00 = 0.0, a01 = 0.0, a11 = 0.0, b0r = 0.0, b1r = 0.0;
    for (int i = 0; i < kNumFreqs; ++i)
    {
        const double tgt = targetSq[static_cast<std::size_t>(i)];
        const double wtVal = 1.0 / std::max(tgt, sFloor);
        const double wSq = wtVal * wtVal;
        const double u = 1.0 - cw[static_cast<std::size_t>(i)];
        const double v = 1.0 - std::cos(2.0 * wtArr[static_cast<std::size_t>(i)]);
        const double rhs = tgt - S;
        a00 += wSq * u * u;
        a01 += wSq * u * v;
        a11 += wSq * v * v;
        b0r += wSq * u * rhs;
        b1r += wSq * v * rhs;
    }

    double d1 = 0.0;
    double d2 = 0.0;
    const double det = a00 * a11 - a01 * a01;
    if (std::abs(det) > 1e-24)
    {
        d1 = (b0r * a11 - b1r * a01) / det;
        d2 = (a00 * b1r - a01 * b0r) / det;
    }

    auto pMinVal = [S](double dd1, double dd2) noexcept -> double
    {
        double mv = std::min(S, S + 2.0 * dd1);
        if (std::abs(dd2) > 1e-18)
        {
            const double ust = (dd1 + 4.0 * dd2) / (4.0 * dd2);
            if (ust > 0.0 && ust < 2.0)
            {
                mv = std::min(mv, S + ust * (dd1 + 2.0 * dd2 * (2.0 - ust)));
            }
        }
        return mv;
    };

    if (pMinVal(d1, d2) < 0.0)
    {
        double lo = 0.0;
        double hi = 1.0;
        for (int it = 0; it < 32; ++it)
        {
            const double mid = 0.5 * (lo + hi);
            if (pMinVal(mid * d1, mid * d2) >= 0.0)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
        d1 *= lo;
        d2 *= lo;
    }

    BiquadCoeffs bt = detail::minphaseFromMag2Cos(S + d1 + d2, -d1, -d2, false);
    if ((c48.b0 + c48.b1 + c48.b2) * (bt.b0 + bt.b1 + bt.b2) < 0.0)
    {
        bt.b0 = -bt.b0;
        bt.b1 = -bt.b1;
        bt.b2 = -bt.b2;
    }
    bt.a1 = a1T;
    bt.a2 = a2T;
    return bt;
}

template <std::size_t MaxSections>
class BiquadCascade
{
public:
    void design(const FilterSectionSpec* specs, std::size_t count, double gainDb, double fs) noexcept
    {
        const double g = std::pow(10.0, gainDb / 20.0);
        if (specs == nullptr || count == 0)
        {
            numSections_ = 1;
            coeffs_[0] = BiquadCoeffs{g, 0.0, 0.0, 0.0, 0.0};
            return;
        }
        numSections_ = std::min(count, MaxSections);
        for (std::size_t s = 0; s < numSections_; ++s)
        {
            coeffs_[s] = designSection(specs[s], fs);
        }
        coeffs_[0].b0 *= g;
        coeffs_[0].b1 *= g;
        coeffs_[0].b2 *= g;
    }

    template <std::size_t N>
    void design(const std::array<FilterSectionSpec, N>& specs, std::size_t count, double gainDb, double fs) noexcept
    {
        design(specs.data(), std::min(count, N), gainDb, fs);
    }

    void designMatched48k(const FilterSectionSpec* specs, std::size_t count, double gainDb, double fs) noexcept
    {
        const double g = std::pow(10.0, gainDb / 20.0);
        if (specs == nullptr || count == 0)
        {
            numSections_ = 1;
            coeffs_[0] = BiquadCoeffs{g, 0.0, 0.0, 0.0, 0.0};
            return;
        }
        numSections_ = std::min(count, MaxSections);
        for (std::size_t s = 0; s < numSections_; ++s)
        {
            coeffs_[s] = designSectionMatched48k(specs[s], fs);
        }
        coeffs_[0].b0 *= g;
        coeffs_[0].b1 *= g;
        coeffs_[0].b2 *= g;
    }

    template <std::size_t N>
    void designMatched48k(const std::array<FilterSectionSpec, N>& specs, std::size_t count, double gainDb, double fs) noexcept
    {
        designMatched48k(specs.data(), std::min(count, N), gainDb, fs);
    }

    // Algebraic (1 - z^-1) cancellation on HPF section 0 so feeding first-difference ds[n] = s[n] - s[n-1]
    // yields exact step response without DC buildup or click on note deactivation.
    void designDerivStepMatched48k(const FilterSectionSpec* specs, std::size_t count, double gainDb, double fs) noexcept
    {
        const double g = std::pow(10.0, gainDb / 20.0);
        if (specs == nullptr || count == 0)
        {
            const FilterSectionSpec hp5{FilterType::HP1, 5.0, 0.70710678, 0.0};
            numSections_ = 1;
            const BiquadCoeffs c = designSection(hp5, fs);
            coeffs_[0] = BiquadCoeffs{c.b0 * g, 0.0, 0.0, c.a1, 0.0};
            return;
        }

        const bool firstIsHp = (specs[0].type == FilterType::HP1 || specs[0].type == FilterType::HP2);
        std::size_t outIdx = 0;
        if (firstIsHp)
        {
            if (specs[0].type == FilterType::HP1)
            {
                const double fcSafe = std::clamp(specs[0].freqHz, 10.0, 0.47 * fs);
                const double k = std::tan(std::numbers::pi * fcSafe / fs);
                const double norm = 1.0 / (1.0 + k);
                coeffs_[outIdx++] = BiquadCoeffs{norm, 0.0, 0.0, (k - 1.0) * norm, 0.0};
            }
            else
            {
                const BiquadCoeffs c = designSectionMatched48k(specs[0], fs);
                // HP2 numerator is b0 * (1 - z^-1)^2; dividing by (1 - z^-1) leaves b0 * (1 - z^-1).
                coeffs_[outIdx++] = BiquadCoeffs{c.b0, -c.b0, 0.0, c.a1, c.a2};
            }
            for (std::size_t s = 1; s < count && outIdx < MaxSections; ++s)
            {
                coeffs_[outIdx++] = designSectionMatched48k(specs[s], fs);
            }
        }
        else
        {
            // Insert 5 Hz HP1 derivative stage when tone cascade lacks an HPF
            const double fcSafe = std::clamp(5.0, 5.0, 0.47 * fs);
            const double k = std::tan(std::numbers::pi * fcSafe / fs);
            const double norm = 1.0 / (1.0 + k);
            coeffs_[outIdx++] = BiquadCoeffs{norm, 0.0, 0.0, (k - 1.0) * norm, 0.0};
            for (std::size_t s = 0; s < count && outIdx < MaxSections; ++s)
            {
                coeffs_[outIdx++] = designSectionMatched48k(specs[s], fs);
            }
        }

        numSections_ = outIdx;
        coeffs_[0].b0 *= g;
        coeffs_[0].b1 *= g;
        coeffs_[0].b2 *= g;
    }

    template <std::size_t N>
    void designDerivStepMatched48k(const std::array<FilterSectionSpec, N>& specs, std::size_t count, double gainDb, double fs) noexcept
    {
        designDerivStepMatched48k(specs.data(), std::min(count, N), gainDb, fs);
    }

    void reset() noexcept
    {
        z1_.fill(0.0);
        z2_.fill(0.0);
    }

    double processSample(double x) noexcept
    {
        double sig = x;
        for (std::size_t s = 0; s < numSections_; ++s)
        {
            const auto& c = coeffs_[s];
            const double y = c.b0 * sig + z1_[s];
            double nz1 = c.b1 * sig - c.a1 * y + z2_[s];
            double nz2 = c.b2 * sig - c.a2 * y;
            if (std::abs(nz1) < 1e-30)
            {
                nz1 = 0.0;
            }
            if (std::abs(nz2) < 1e-30)
            {
                nz2 = 0.0;
            }
            z1_[s] = nz1;
            z2_[s] = nz2;
            sig = y;
        }
        return sig;
    }

    void processBlock(const double* in, double* out, int n) noexcept
    {
        for (int i = 0; i < n; ++i)
        {
            out[i] = processSample(in[i]);
        }
    }

    void processInPlace(double* buf, int n) noexcept
    {
        processBlock(buf, buf, n);
    }

    double magnitudeAtHz(double freqHz, double fs) const noexcept
    {
        const double w = 2.0 * std::numbers::pi * std::clamp(freqHz, 1.0, 0.49 * fs) / fs;
        const std::complex<double> zInv(std::cos(w), -std::sin(w));
        const std::complex<double> zInv2 = zInv * zInv;
        double mag = 1.0;
        for (std::size_t s = 0; s < numSections_; ++s)
        {
            const auto& c = coeffs_[s];
            const std::complex<double> num = c.b0 + c.b1 * zInv + c.b2 * zInv2;
            const std::complex<double> den = 1.0 + c.a1 * zInv + c.a2 * zInv2;
            mag *= std::abs(num) / std::max(std::abs(den), 1e-24);
        }
        return mag;
    }

    double maxPoleRadius() const noexcept
    {
        double maxR = 0.0;
        for (std::size_t s = 0; s < numSections_; ++s)
        {
            const double a1 = coeffs_[s].a1;
            const double a2 = coeffs_[s].a2;
            const double disc = a1 * a1 - 4.0 * a2;
            if (disc >= 0.0)
            {
                const double sq = std::sqrt(disc);
                const double r1 = 0.5 * (-a1 + sq);
                const double r2 = 0.5 * (-a1 - sq);
                maxR = std::max({maxR, std::abs(r1), std::abs(r2)});
            }
            else
            {
                maxR = std::max(maxR, std::sqrt(std::max(0.0, a2)));
            }
        }
        return maxR;
    }

    std::size_t numSections() const noexcept { return numSections_; }
    const BiquadCoeffs& section(std::size_t idx) const noexcept { return coeffs_[idx]; }

private:
    std::array<BiquadCoeffs, MaxSections> coeffs_{};
    std::array<double, MaxSections> z1_{};
    std::array<double, MaxSections> z2_{};
    std::size_t numSections_ = 0;
};

class ZdfSvfLP2
{
public:
    void prepare(double fs) noexcept
    {
        fs_ = fs;
        invFs_ = 1.0 / fs_;
        fcMax_ = 0.45 * fs_;
        reset();
    }

    void reset() noexcept
    {
        ic1eq_ = 0.0;
        ic2eq_ = 0.0;
    }

    void processModulated(const double* in, const double* fcHz, const double* q,
                          double* out, int n, int ctrlStep = 16) noexcept
    {
        if (n <= 0)
        {
            return;
        }
        const int step = (n <= 64) ? 1 : std::max(1, ctrlStep);
        double ic1 = ic1eq_;
        double ic2 = ic2eq_;
        double a1 = 0.0;
        double a2 = 0.0;
        double a3 = 0.0;

        for (int i = 0; i < n; ++i)
        {
            if (i % step == 0)
            {
                const double fcS = std::clamp(fcHz[i], 10.0, fcMax_);
                const double qS = std::clamp(q[i], 0.35, 12.0);
                const double g = std::tan(std::numbers::pi * fcS * invFs_);
                const double k = 1.0 / qS;
                a1 = 1.0 / (1.0 + g * (g + k));
                a2 = g * a1;
                a3 = g * a2;
            }
            const double v3 = in[i] - ic2;
            const double v1 = a1 * ic1 + a2 * v3;
            const double v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0 * v1 - ic1;
            ic2 = 2.0 * v2 - ic2;
            if (std::abs(ic1) < 1e-30) ic1 = 0.0;
            if (std::abs(ic2) < 1e-30) ic2 = 0.0;
            out[i] = v2;
        }

        ic1eq_ = ic1;
        ic2eq_ = ic2;
    }

private:
    double fs_ = 48000.0;
    double invFs_ = 1.0 / 48000.0;
    double fcMax_ = 0.45 * 48000.0;
    double ic1eq_ = 0.0;
    double ic2eq_ = 0.0;
};

} // namespace ke310::dsp
