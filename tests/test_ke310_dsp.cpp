#include "dsp/KE310Engine.hpp"
#include "dsp/MidiRouter.hpp"
#include "dsp/RotarySpeaker.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <vector>

namespace
{

using namespace ke310::dsp;

#if defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer) || __has_feature(thread_sanitizer)
#    define KE310_SANITIZER_BUILD 1
#  endif
#endif
#if !defined(KE310_SANITIZER_BUILD) && (defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__))
#  define KE310_SANITIZER_BUILD 1
#endif
#if !defined(KE310_SANITIZER_BUILD)
#  define KE310_SANITIZER_BUILD 0
#endif

constexpr bool kStrictPerfChecks = (KE310_SANITIZER_BUILD == 0)
#if defined(NDEBUG)
    && true;
#else
    && false;
#endif

bool isCiEnvironment() noexcept
{
#if defined(_MSC_VER)
    char* val = nullptr;
    std::size_t len = 0;
    const bool hasCi = (_dupenv_s(&val, &len, "CI") == 0 && val != nullptr && val[0] != '\0');
    std::free(val);
    return hasCi;
#else
    const char* val = std::getenv("CI");
    return (val != nullptr && val[0] != '\0');
#endif
}

static_assert(sizeof(KE310Engine) <= 256,
              "KE310Engine must remain small on the stack (Windows 1 MB stack safety)");

struct TimedEvent
{
    double timeS;
    bool isOn;
    Manual manual;
    int midi;
};

struct RenderedBuses
{
    std::vector<double> mix;
    std::vector<double> rotor;
    std::vector<double> stationary;
};

RenderedBuses renderEvents(KE310Engine& eng, const std::vector<TimedEvent>& events,
                           double durationS, double fs = 48000.0, int blockSize = 128)
{
    const int totalSamples = static_cast<int>(std::llround(durationS * fs));
    auto evSorted = events;
    std::stable_sort(evSorted.begin(), evSorted.end(),
                     [](const TimedEvent& a, const TimedEvent& b) { return a.timeS < b.timeS; });

    RenderedBuses out;
    out.mix.resize(static_cast<std::size_t>(totalSamples));
    out.rotor.resize(static_cast<std::size_t>(totalSamples));
    out.stationary.resize(static_cast<std::size_t>(totalSamples));

    std::size_t evIdx = 0;
    int pos = 0;
    while (pos < totalSamples)
    {
        const double tCur = static_cast<double>(pos) / fs;
        while (evIdx < evSorted.size() && evSorted[evIdx].timeS <= tCur + 1e-9)
        {
            const auto& e = evSorted[evIdx++];
            if (e.isOn)
            {
                eng.noteOn(e.manual, e.midi);
            }
            else
            {
                eng.noteOff(e.manual, e.midi);
            }
        }

        int nextEvSample = totalSamples;
        if (evIdx < evSorted.size())
        {
            nextEvSample = std::min(totalSamples,
                                    std::max(pos + 1, static_cast<int>(std::llround(evSorted[evIdx].timeS * fs))));
        }
        const int nBlk = std::min({blockSize, nextEvSample - pos, totalSamples - pos});
        eng.processBlock(nBlk, out.mix.data() + pos, out.rotor.data() + pos, out.stationary.data() + pos);
        pos += nBlk;
    }
    return out;
}

double computeRms(const double* data, int n)
{
    double acc = 0.0;
    for (int i = 0; i < n; ++i)
    {
        acc += data[i] * data[i];
    }
    return std::sqrt(acc / static_cast<double>(std::max(1, n)) + 1e-24);
}

// Evaluate DFT peak frequency in [fMin, fMax] Hz using Hann window
double dominantFreqHz(const double* seg, int n, double fs, double fMin, double fMax)
{
    constexpr int kBins = 160;
    double bestFreq = fMin;
    double bestMag = -1.0;
    for (int b = 0; b <= kBins; ++b)
    {
        const double f = fMin + (fMax - fMin) * (static_cast<double>(b) / kBins);
        const double w = 2.0 * std::numbers::pi * f / fs;
        double re = 0.0, im = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double win = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * i / std::max(1, n - 1)));
            const double x = seg[i] * win;
            re += x * std::cos(w * i);
            im -= x * std::sin(w * i);
        }
        const double mag = re * re + im * im;
        if (mag > bestMag)
        {
            bestMag = mag;
            bestFreq = f;
        }
    }
    return bestFreq;
}

double goertzelDb(const double* seg, int n, double fs, double targetHz)
{
    double re = 0.0, im = 0.0, wSum = 0.0;
    const double w = 2.0 * std::numbers::pi * targetHz / fs;
    for (int i = 0; i < n; ++i)
    {
        const double win = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * i / std::max(1, n - 1)));
        wSum += win;
        const double x = seg[i] * win;
        re += x * std::cos(w * i);
        im -= x * std::sin(w * i);
    }
    const double amp = std::hypot(re, im) / std::max(1e-12, 0.5 * wSum);
    return 20.0 * std::log10(std::max(amp, 1e-12));
}

} // namespace

TEST_CASE("1. Multirate filter stability (44.1 / 48 / 88.2 / 96 kHz)", "[dsp][stability]")
{
    KE310Engine eng;
    for (double sr : {44100.0, 48000.0, 88200.0, 96000.0})
    {
        eng.prepare(sr);
        REQUIRE(eng.maxAllFilterPoleRadius() < 0.9999);
        for (std::size_t v = 0; v < kNumUpperLowerVoices; ++v)
        {
            const auto& vs = kUpperLowerVoiceSpecs[v];
            for (std::size_t b = 0; b < vs.numBlocks; ++b)
            {
                const int midMidi = vs.blocks[b].blockId * 6 + 2;
                const double r = eng.upperLowerBlockFilter(v, midMidi).maxPoleRadius();
                INFO("Voice " << vs.name << " blk " << vs.blocks[b].blockId << " @ " << sr << " Hz pole_r=" << r);
                REQUIRE(r < 0.9999);
            }
        }
        REQUIRE(eng.pedalBourdonFilter().maxPoleRadius() < 0.9999);
        REQUIRE(eng.pedalFluteFilter().maxPoleRadius() < 0.9999);
        for (std::size_t p = 0; p < kNumFixedPresets; ++p)
        {
            const double r = eng.fixedPresetFilter(static_cast<FixedPresetId>(p)).maxPoleRadius();
            INFO("Preset " << kFixedPresetSpecs[p].name << " @ " << sr << " Hz pole_r=" << r);
            REQUIRE(r < 0.9999);
        }
        REQUIRE(eng.wowBaseFilter().maxPoleRadius() < 0.9999);
        REQUIRE(eng.marimbaBusFilter().maxPoleRadius() < 0.9999);
        for (int m : {48, 60, 72, 84, 96})
        {
            const auto pair = eng.makeMarimbaNoteFilters(eng.tos().noteFreq(m));
            REQUIRE(pair.first.maxPoleRadius() < 0.9999);
            REQUIRE(pair.second.maxPoleRadius() < 0.9999);
        }
    }
}

TEST_CASE("2. TOS integer dividers and Pedal integer divider (exp70/exp75/exp80)", "[dsp][tuning]")
{
    KE310Engine eng;
    eng.prepare(48000.0);

    // Vintage TOS (exp02 / exp64 verified): A4 = kTuningParams.a4HzDefault, C4 / A4 = 301 / 506 * 0.5
    const double a4Def = kTuningParams.a4HzDefault;
    REQUIRE(eng.tos().noteFreq(69) == Catch::Approx(a4Def).epsilon(1e-6));
    REQUIRE(eng.tos().noteFreq(60) == Catch::Approx(a4Def * (301.0 / 506.0)).epsilon(1e-6));

    // Pedal integer divider (exp70 / exp75 / exp80): M=[1017..506], f_p = pedalDividerClockFpHz
    const double fp = kTuningParams.pedalDividerClockFpHz;
    const double fC2 = eng.pedalVco().noteFreq(36);
    const double fC3 = eng.pedalVco().noteFreq(48);
    REQUIRE(fC2 == Catch::Approx(fp / static_cast<double>(kTuningParams.pedalDividersC2ToC3[0])).epsilon(1e-9));
    REQUIRE(fC3 == Catch::Approx(fp / static_cast<double>(kTuningParams.pedalDividersC2ToC3[12])).epsilon(1e-9));
    const double stretchCents = 1200.0 * std::log2(fC3 / (2.0 * fC2));
    const double expectedStretch = 1200.0 * std::log2(
        static_cast<double>(kTuningParams.pedalDividersC2ToC3[0]) /
        (2.0 * static_cast<double>(kTuningParams.pedalDividersC2ToC3[12])));
    REQUIRE(stretchCents == Catch::Approx(expectedStretch).margin(1e-6));
    REQUIRE(stretchCents == Catch::Approx(kTuningParams.pedalOctaveStretchCents).margin(1e-4));

    // Extended upper octave (exp75 Part D): C#3..B3 -> 2 * f_p / M[midi - 48]
    for (int m = 49; m <= 59; ++m)
    {
        const double fExp = (2.0 * fp) / static_cast<double>(kTuningParams.pedalDividersC2ToC3[static_cast<std::size_t>(m - 48)]);
        REQUIRE(eng.pedalVco().noteFreq(m) == Catch::Approx(fExp).epsilon(1e-9));
    }

    // Disabling vintage modes falls back cleanly to exact 12-TET
    KE310State st;
    st.vintageTos = false;
    st.vintagePedalVco = false;
    st.a4Hz = 440.0;
    eng.applyState(st);
    REQUIRE(eng.tos().noteFreq(69) == Catch::Approx(440.0).epsilon(1e-9));
    REQUIRE(eng.tos().noteFreq(60) == Catch::Approx(261.625565).epsilon(1e-5));
    REQUIRE(eng.pedalVco().noteFreq(36) == Catch::Approx(65.406391).epsilon(1e-5));
    const double stretch12Tet = 1200.0 * std::log2(eng.pedalVco().noteFreq(48) / (2.0 * eng.pedalVco().noteFreq(36)));
    REQUIRE(stretch12Tet == Catch::Approx(0.0).margin(1e-6));
}

TEST_CASE("3. Pedal low-note priority and String Bass decay/retrigger", "[dsp][pedal]")
{
    KE310Engine eng;
    eng.prepare(48000.0);
    KE310State st;
    st.upperTibia8 = false;
    st.pedalMajorFlute8 = true;
    st.pedalVolume = 1.0;
    eng.applyState(st);

    const auto out = renderEvents(eng,
        {{0.05, true, Manual::Pedal, 40},
         {0.60, true, Manual::Pedal, 36},
         {1.20, false, Manual::Pedal, 36},
         {1.80, false, Manual::Pedal, 40}},
        2.0);

    const double f1 = dominantFreqHz(out.mix.data() + static_cast<int>(0.20 * 48000), static_cast<int>(0.35 * 48000), 48000.0, 55.0, 100.0);
    const double f2 = dominantFreqHz(out.mix.data() + static_cast<int>(0.75 * 48000), static_cast<int>(0.35 * 48000), 48000.0, 55.0, 100.0);
    const double f3 = dominantFreqHz(out.mix.data() + static_cast<int>(1.35 * 48000), static_cast<int>(0.35 * 48000), 48000.0, 55.0, 100.0);
    REQUIRE(f1 > 80.0);
    REQUIRE(f1 < 85.0);
    REQUIRE(f2 > 63.0);
    REQUIRE(f2 < 67.5);
    REQUIRE(f3 > 80.0);
    REQUIRE(f3 < 85.0);

    // String Bass natural decay & low-note retrigger
    eng.reset();
    KE310State sbSt;
    sbSt.upperTibia8 = false;
    sbSt.pedalStringBass = true;
    sbSt.pedalVolume = 1.0;
    eng.applyState(sbSt);
    const auto outSb = renderEvents(eng,
        {{0.05, true, Manual::Pedal, 43},
         {1.10, true, Manual::Pedal, 36},
         {2.00, false, Manual::Pedal, 36},
         {2.00, false, Manual::Pedal, 43}},
        2.2);
    const double rAtk = computeRms(outSb.mix.data() + static_cast<int>(0.07 * 48000), static_cast<int>(0.10 * 48000));
    const double rDec = computeRms(outSb.mix.data() + static_cast<int>(0.90 * 48000), static_cast<int>(0.15 * 48000));
    const double rRetrig = computeRms(outSb.mix.data() + static_cast<int>(1.12 * 48000), static_cast<int>(0.10 * 48000));
    REQUIRE(rDec < rAtk * 0.25);
    REQUIRE(rRetrig > rDec * 3.0);
}

TEST_CASE("4. PERCUS 2 2/3' single-trigger (suppresses legato retrigger)", "[dsp][presets]")
{
    KE310Engine eng;
    eng.prepare(48000.0);
    KE310State st;
    st.upperTibia8 = false;
    st.organSilent = true;
    st.presetPerc2_23 = true;
    eng.applyState(st);

    const auto out = renderEvents(eng,
        {{0.05, true, Manual::Upper, 60},
         {0.45, true, Manual::Upper, 67},
         {0.95, false, Manual::Upper, 60},
         {0.95, false, Manual::Upper, 67}},
        1.1);

    const double rInit = computeRms(out.mix.data() + static_cast<int>(0.06 * 48000), static_cast<int>(0.19 * 48000));
    const double rLegato = computeRms(out.mix.data() + static_cast<int>(0.46 * 48000), static_cast<int>(0.24 * 48000));
    REQUIRE(rLegato < rInit * 0.08);
}

TEST_CASE("5. Piano takeover & 2-bus Ensemble routing", "[dsp][routing]")
{
    KE310Engine eng;
    eng.prepare(48000.0);

    // Piano takeover decays Upper 8'/4' (Tibia 8') while keeping Tibia 16' sustained (isolated via Rotor bus)
    KE310State st8;
    st8.upperTibia8 = true;
    st8.presetPiano = true;
    st8.presetVolume = 0.0;
    eng.applyState(st8);
    const auto out8 = renderEvents(eng, {{0.05, true, Manual::Upper, 60}, {2.20, false, Manual::Upper, 60}}, 2.3);
    const double rStart = computeRms(out8.rotor.data() + static_cast<int>(0.08 * 48000), static_cast<int>(0.12 * 48000));
    const double rLate = computeRms(out8.rotor.data() + static_cast<int>(1.60 * 48000), static_cast<int>(0.30 * 48000));
    REQUIRE(rLate < rStart * 0.15);

    eng.reset();
    KE310State st16;
    st16.upperTibia16 = true;
    st16.upperTibia8 = false;
    st16.presetPiano = true;
    st16.presetVolume = 0.0;
    eng.applyState(st16);
    const auto out16 = renderEvents(eng, {{0.05, true, Manual::Upper, 60}, {2.20, false, Manual::Upper, 60}}, 2.3);
    const double r16Start = computeRms(out16.rotor.data() + static_cast<int>(0.08 * 48000), static_cast<int>(0.12 * 48000));
    const double r16Late = computeRms(out16.rotor.data() + static_cast<int>(1.60 * 48000), static_cast<int>(0.30 * 48000));
    REQUIRE(r16Late > r16Start * 0.85);

    // 2-bus Ensemble routing
    eng.reset();
    KE310State stOff;
    stOff.upperTibia8 = false;
    stOff.upperClarinet8 = true;
    stOff.ensemble = false;
    eng.applyState(stOff);
    const auto busOff = renderEvents(eng, {{0.02, true, Manual::Upper, 60}, {0.30, false, Manual::Upper, 60}}, 0.35);
    REQUIRE(computeRms(busOff.rotor.data(), static_cast<int>(busOff.rotor.size())) < 1e-6);
    REQUIRE(computeRms(busOff.stationary.data(), static_cast<int>(busOff.stationary.size())) > 0.01);

    eng.reset();
    stOff.ensemble = true;
    eng.applyState(stOff);
    const auto busOn = renderEvents(eng, {{0.02, true, Manual::Upper, 60}, {0.30, false, Manual::Upper, 60}}, 0.35);
    REQUIRE(computeRms(busOn.stationary.data(), static_cast<int>(busOn.stationary.size())) < 1e-6);
    REQUIRE(computeRms(busOn.rotor.data(), static_cast<int>(busOn.rotor.size())) > 0.01);
}

TEST_CASE("6. MARIMBA key-tracking 3-pole overlapping RC-VCA & clean note-off tail", "[dsp][marimba]")
{
    KE310Engine eng;
    eng.prepare(48000.0);
    KE310State st;
    st.upperTibia8 = false;
    st.organSilent = true;
    st.presetMarimba = true;
    st.totalVolume = 1.0;
    st.presetVolume = 1.0;
    st.hasRepeatRateHzOverride = true;
    st.repeatRateHzOverride = 6.71;
    eng.applyState(st);

    const auto out = renderEvents(eng, {{0.05, true, Manual::Upper, 60}, {2.05, false, Manual::Upper, 60}}, 2.50);
    for (double x : out.mix)
    {
        REQUIRE(std::isfinite(x));
    }

    // Verify alternating 8' (262 Hz) and 4' (524 Hz) energy and clean 4' 1-bit H2 suppression
    const double f0 = eng.tos().noteFreq(60);
    const double h1Db = goertzelDb(out.mix.data() + static_cast<int>(0.40 * 48000), static_cast<int>(0.04 * 48000), 48000.0, f0);
    const double h4fDb = goertzelDb(out.mix.data() + static_cast<int>(0.47 * 48000), static_cast<int>(0.04 * 48000), 48000.0, 2.0 * f0);
    REQUIRE(h1Db > -45.0);
    REQUIRE(h4fDb > -45.0);

    const double tailRms = computeRms(out.mix.data() + static_cast<int>(2.35 * 48000), static_cast<int>(0.15 * 48000));
    REQUIRE(tailRms < 1e-4);
}

TEST_CASE("7. WOW TRUMPET monotonic ZDF-SVF wah, onset delay & legato carry-over", "[dsp][wow]")
{
    static_assert(kWowTrumpetParams.wahFClosedHz < kWowTrumpetParams.wahFOpenHz);
    static_assert(kWowTrumpetParams.wahQClosed < kWowTrumpetParams.wahQOpen);

    KE310State st;
    st.upperTibia8 = false;
    st.organSilent = true;
    st.presetWowTrumpet = true;
    st.totalVolume = 1.0;
    st.presetVolume = 1.0;
    st.hasRepeatRateHzOverride = true;
    st.repeatRateHzOverride = 4.08;

    for (double sr : {44100.0, 48000.0, 88200.0, 96000.0})
    {
        KE310Engine eng;
        eng.prepare(sr);
        eng.applyState(st);
        const auto out = renderEvents(eng, {{0.05, true, Manual::Upper, 48}, {1.55, false, Manual::Upper, 48}}, 1.65, sr);
        for (double x : out.mix)
        {
            REQUIRE(std::isfinite(x));
        }

        if (std::abs(sr - 48000.0) < 1.0)
        {
            const double f0 = eng.tos().noteFreq(48);
            // Straight-open hold (85..145 ms after 0.05s onset) vs first closed rest (275..335 ms)
            const double hold9 = goertzelDb(out.mix.data() + static_cast<int>(0.135 * sr), static_cast<int>(0.060 * sr), sr, 9.0 * f0);
            const double rest9 = goertzelDb(out.mix.data() + static_cast<int>(0.325 * sr), static_cast<int>(0.060 * sr), sr, 9.0 * f0);
            const double pk2_9 = goertzelDb(out.mix.data() + static_cast<int>(0.440 * sr), static_cast<int>(0.060 * sr), sr, 9.0 * f0);
            REQUIRE(hold9 - rest9 > 15.0);
            REQUIRE(pk2_9 - rest9 > 15.0);
        }
    }

    // Legato state carry-over: G3 (55) triggered overlapping C3 (48) at 0.48s lands in closed rest in 0.565..0.625s
    KE310Engine eng;
    eng.prepare(48000.0);
    eng.applyState(st);
    const auto legSig = renderEvents(eng,
        {{0.05, true, Manual::Upper, 48},
         {0.48, true, Manual::Upper, 55},
         {0.55, false, Manual::Upper, 48},
         {1.10, false, Manual::Upper, 55}},
        1.20);

    eng.reset();
    eng.applyState(st);
    const auto isoSig = renderEvents(eng,
        {{0.48, true, Manual::Upper, 55},
         {1.10, false, Manual::Upper, 55}},
        1.20);

    const double fG3 = eng.tos().noteFreq(55);
    const double legDb = goertzelDb(legSig.mix.data() + static_cast<int>(0.565 * 48000), static_cast<int>(0.060 * 48000), 48000.0, 6.0 * fG3);
    const double isoDb = goertzelDb(isoSig.mix.data() + static_cast<int>(0.565 * 48000), static_cast<int>(0.060 * 48000), 48000.0, 6.0 * fG3);
    REQUIRE(legDb < isoDb - 12.0);
}

TEST_CASE("8. SpringReverb dry bypass and bounded decaying wet tail", "[dsp][reverb]")
{
    KE310Engine eng;
    eng.prepare(48000.0);
    KE310State st;
    st.upperTibia8 = true;
    st.reverb = 0.0;
    eng.applyState(st);
    const auto dry = renderEvents(eng, {{0.05, true, Manual::Upper, 60}, {0.40, false, Manual::Upper, 60}}, 1.50);

    eng.reset();
    st.reverb = 0.55;
    eng.applyState(st);
    const auto wet = renderEvents(eng, {{0.05, true, Manual::Upper, 60}, {0.40, false, Manual::Upper, 60}}, 1.50);

    const double tailDry = computeRms(dry.mix.data() + static_cast<int>(0.70 * 48000), static_cast<int>(0.30 * 48000));
    const double tailWetEarly = computeRms(wet.mix.data() + static_cast<int>(0.65 * 48000), static_cast<int>(0.20 * 48000));
    const double tailWetLate = computeRms(wet.mix.data() + static_cast<int>(1.30 * 48000), static_cast<int>(0.20 * 48000));
    REQUIRE(tailDry < 1e-6);
    REQUIRE(tailWetEarly > 2e-4);
    REQUIRE(tailWetLate < tailWetEarly);
}

TEST_CASE("8b. Physical SpringReverb multirate stability, dry loading, block invariance, and 10s passivity", "[dsp][reverb]")
{
    // 1) Multirate IIR pole stability across 44.1 / 48 / 88.2 / 96 kHz
    for (double sr : {44100.0, 48000.0, 88200.0, 96000.0})
    {
        SpringReverb rev;
        rev.prepare(sr);
        REQUIRE(rev.dryLoadFilter().maxPoleRadius() < 0.9999);
        REQUIRE(rev.ioFilter().maxPoleRadius() < 0.9999);
        REQUIRE(rev.spring1DampingFilter().maxPoleRadius() < 0.9999);
        REQUIRE(rev.spring2DampingFilter().maxPoleRadius() < 0.9999);
    }

    // 2) amount == 0.0 bit-exact bypass + AC-coupled dry bus loading on 1000 Hz vs 20 Hz sine
    {
        constexpr double fs = 48000.0;
        constexpr int n = 48000;
        std::vector<double> sin1k(n), sin20(n);
        for (int i = 0; i < n; ++i)
        {
            const double t = static_cast<double>(i) / fs;
            sin1k[static_cast<std::size_t>(i)] = std::sin(2.0 * std::numbers::pi * 1000.0 * t);
            sin20[static_cast<std::size_t>(i)] = std::sin(2.0 * std::numbers::pi * 20.0 * t);
        }

        SpringReverb revZero;
        revZero.prepare(fs);
        std::vector<double> bypassBuf = sin1k;
        revZero.processBlock(bypassBuf.data(), n, 0.0);
        double maxBypassDiff = 0.0;
        for (int i = 0; i < n; ++i)
        {
            maxBypassDiff = std::max(maxBypassDiff, std::abs(bypassBuf[static_cast<std::size_t>(i)] - sin1k[static_cast<std::size_t>(i)]));
        }
        REQUIRE(maxBypassDiff == 0.0);

        auto measureDryGainDb = [&](const std::vector<double>& sig) {
            SpringReverb rev;
            rev.prepare(fs);
            std::vector<double> dl(n), io(n), s1(n), s2(n), wet(n), mix(n);
            SpringReverbDebugBuffers dbg{dl.data(), io.data(), s1.data(), s2.data(), wet.data(), mix.data()};
            rev.processBlockDebug(sig.data(), n, 1.0, dbg);
            const double inRms = computeRms(sig.data() + n / 2, n / 2);
            const double outRms = computeRms(dl.data() + n / 2, n / 2);
            return 20.0 * std::log10(outRms / inRms);
        };

        const double g1kDb = measureDryGainDb(sin1k);
        const double g20Db = measureDryGainDb(sin20);
        REQUIRE(g1kDb > -1.25);
        REQUIRE(g1kDb < -0.95);
        REQUIRE(std::abs(g20Db) < 0.30);
    }

    // 3) processBlock in-place == processBlockDebug().mixOut bit-exact & block-size invariance (1/37/128/512)
    {
        constexpr double fs = 48000.0;
        constexpr int n = 8192;
        std::vector<double> stimulus(n, 0.0);
        stimulus[0] = 1.0;
        for (int i = 1; i < n; ++i)
        {
            stimulus[static_cast<std::size_t>(i)] = 0.25 * std::sin(0.137 * i) * std::cos(0.041 * i);
        }

        SpringReverb revRef;
        revRef.prepare(fs);
        std::vector<double> dl(n), io(n), s1(n), s2(n), wet(n), mixRef(n);
        SpringReverbDebugBuffers dbg{dl.data(), io.data(), s1.data(), s2.data(), wet.data(), mixRef.data()};
        revRef.processBlockDebug(stimulus.data(), n, 0.85, dbg);

        for (int blk : {1, 37, 128, 512})
        {
            SpringReverb revBlk;
            revBlk.prepare(fs);
            std::vector<double> outBlk = stimulus;
            for (int pos = 0; pos < n; pos += blk)
            {
                revBlk.processBlock(outBlk.data() + pos, std::min(blk, n - pos), 0.85);
            }
            double maxDiff = 0.0;
            for (int i = 0; i < n; ++i)
            {
                maxDiff = std::max(maxDiff, std::abs(outBlk[static_cast<std::size_t>(i)] - mixRef[static_cast<std::size_t>(i)]));
            }
            REQUIRE(maxDiff == 0.0);
        }
    }

    // 4) 10-second impulse passivity: all finite, monotonic decay per second, final second < -180 dBFS
    {
        constexpr int fsInt = 48000;
        constexpr int total = 10 * fsInt;
        std::vector<double> imp(total, 0.0);
        imp[0] = 1.0;

        SpringReverb rev;
        rev.prepare(static_cast<double>(fsInt));
        std::vector<double> wet(total), mix(total);
        SpringReverbDebugBuffers dbg{nullptr, nullptr, nullptr, nullptr, wet.data(), mix.data()};
        rev.processBlockDebug(imp.data(), total, 1.0, dbg);

        double prevSecRms = 1e9;
        double lastSecDb = 0.0;
        for (int sec = 0; sec < 10; ++sec)
        {
            const int off = sec * fsInt;
            for (int i = 0; i < fsInt; ++i)
            {
                REQUIRE(std::isfinite(wet[static_cast<std::size_t>(off + i)]));
            }
            const double secRms = computeRms(wet.data() + off, fsInt);
            REQUIRE(secRms < prevSecRms);
            prevSecRms = secRms;
            lastSecDb = 20.0 * std::log10(secRms);
        }
        REQUIRE(lastSecDb < -180.0);
    }
}

TEST_CASE("9. MidiRouter multi-channel, custom user channels, layering, split & stuck-note protection", "[dsp][midi]")
{
    MidiRouter router;

    // Default Multi-Channel (Ch1 Upper, Ch2 Lower, Ch3 Pedal) + unassigned channel filtering
    MidiRouterConfig mc;
    mc.mode = MidiMode::MultiChannel;
    router.setConfig(mc);
    REQUIRE(router.route(1, 60).valid);
    REQUIRE(router.route(1, 60).manual == Manual::Upper);
    REQUIRE(router.route(2, 48).valid);
    REQUIRE(router.route(2, 48).manual == Manual::Lower);
    const auto pedMc = router.route(3, 24);
    REQUIRE(pedMc.valid);
    REQUIRE(pedMc.manual == Manual::Pedal);
    REQUIRE(pedMc.midiNote == 36);
    // Unassigned channel (Ch 10) must NOT falsely trigger Upper
    REQUIRE_FALSE(router.route(10, 60).valid);
    REQUIRE(router.routeNote(10, 60).empty());

    // Custom user-selected channels (Upper=Ch 5, Lower=Ch 12, Pedal=Ch 16) + Octave shift
    MidiRouterConfig customCh;
    customCh.mode = MidiMode::MultiChannel;
    customCh.upperChannel = 5;
    customCh.lowerChannel = 12;
    customCh.pedalChannel = 16;
    customCh.lowerOctaveShift = -1;
    router.setConfig(customCh);
    REQUIRE_FALSE(router.route(1, 60).valid);
    REQUIRE(router.route(5, 60).manual == Manual::Upper);
    const auto lowCustom = router.route(12, 60);
    REQUIRE(lowCustom.valid);
    REQUIRE(lowCustom.manual == Manual::Lower);
    REQUIRE(lowCustom.midiNote == 48);
    REQUIRE(router.route(16, 38).manual == Manual::Pedal);

    // Same-channel layering (Upper=Ch 1, Lower=Ch 1) + Disabled Pedal (Off=-1)
    MidiRouterConfig layered;
    layered.upperChannel = 1;
    layered.lowerChannel = 1;
    layered.pedalChannel = kMidiChannelOff;
    router.setConfig(layered);
    const auto layeredList = router.routeNote(1, 60);
    REQUIRE(layeredList.count == 2);
    REQUIRE(layeredList.items[0].manual == Manual::Lower);
    REQUIRE(layeredList.items[1].manual == Manual::Upper);
    REQUIRE(router.routeNote(3, 36).empty());

    // Omni mode (Upper=Omni 0) responds to any channel 1..16
    MidiRouterConfig omniCfg;
    omniCfg.upperChannel = kMidiChannelOmni;
    omniCfg.lowerChannel = kMidiChannelOff;
    omniCfg.pedalChannel = kMidiChannelOff;
    router.setConfig(omniCfg);
    for (int ch : {1, 7, 16})
    {
        REQUIRE(router.route(ch, 64).valid);
        REQUIRE(router.route(ch, 64).manual == Manual::Upper);
    }

    // Stuck-note prevention when user changes MIDI channel while holding a key
    KE310Engine eng;
    eng.prepare(48000.0);
    KE310State st;
    st.upperTibia8 = true;
    eng.applyState(st);

    MidiRouterConfig liveCfg;
    liveCfg.upperChannel = 2;
    liveCfg.lowerChannel = 3;
    liveCfg.pedalChannel = 4;
    router.reset();
    router.setConfig(liveCfg, eng);
    router.handleNoteOn(2, 60, eng); // Hold C4 on Ch 2 (Upper)

    std::array<double, 256> mix{}, rot{}, stat{};
    eng.processBlock(256, mix.data(), rot.data(), stat.data());
    REQUIRE(computeRms(mix.data(), 256) > 0.01);

    // User reassigns Upper from Ch 2 -> Ch 9 while key is still held!
    liveCfg.upperChannel = 9;
    router.setConfig(liveCfg, eng);

    // Let release envelope decay (~200 ms, >11*tau_rel) and confirm no stuck note remains
    std::vector<double> decayBuf(9600), rBuf(9600), sBuf(9600);
    eng.processBlock(9600, decayBuf.data(), rBuf.data(), sBuf.data());
    REQUIRE(computeRms(decayBuf.data() + 8400, 1200) < 1e-5);

    // Single-Keyboard Split mode
    MidiRouterConfig sp;
    sp.mode = MidiMode::SingleKeyboardSplit;
    router.setConfig(sp);
    const auto pedSp = router.route(1, 35); // below C2 -> folds to B2 (47)
    REQUIRE(pedSp.manual == Manual::Pedal);
    REQUIRE(pedSp.midiNote == 47);
    REQUIRE(router.route(1, 52).manual == Manual::Lower);
    REQUIRE(router.route(1, 72).manual == Manual::Upper);
}

TEST_CASE("10. Block-size invariance and dense realtime CPU benchmark", "[dsp][perf]")
{
    auto runWithBlock = [](int blockSize) -> std::vector<double>
    {
        KE310Engine eng;
        eng.prepare(48000.0);
        KE310State st;
        st.upperTibia16 = true;
        st.upperTibia8 = true;
        st.upperTibia4 = true;
        st.upperString8 = true;
        st.lowerHorn8 = true;
        st.pedalBourdon16 = true;
        st.vibrato = true;
        st.reverb = 0.35;
        eng.applyState(st);

        constexpr int total = 24000; // 0.5 s
        eng.noteOn(Manual::Pedal, 36);
        eng.noteOn(Manual::Lower, 48);
        eng.noteOn(Manual::Lower, 55);
        eng.noteOn(Manual::Upper, 60);
        eng.noteOn(Manual::Upper, 64);
        eng.noteOn(Manual::Upper, 67);

        std::vector<double> mix(total), r(total), s(total);
        int pos = 0;
        while (pos < total)
        {
            const int n = std::min(blockSize, total - pos);
            eng.processBlock(n, mix.data() + pos, r.data() + pos, s.data() + pos);
            pos += n;
        }
        return mix;
    };

    const auto ref128 = runWithBlock(128);
    for (int bs : {37, 64, 512})
    {
        const auto cmp = runWithBlock(bs);
        double maxDiff = 0.0;
        for (std::size_t i = 0; i < ref128.size(); ++i)
        {
            maxDiff = std::max(maxDiff, std::abs(cmp[i] - ref128[i]));
        }
        INFO("Block size " << bs << " maxDiff vs 128 = " << maxDiff);
        REQUIRE(maxDiff < 1e-12);
    }

    // Benchmark 2.0 seconds of dense 10-voice organ + Marimba + Vibrato + Spring Reverb at 48 kHz
    KE310Engine benchEng;
    benchEng.prepare(48000.0);
    KE310State bst;
    bst.upperTibia16 = true;
    bst.upperTibia8 = true;
    bst.upperTibia4 = true;
    bst.upperString8 = true;
    bst.lowerDiapason8 = true;
    bst.lowerHorn8 = true;
    bst.pedalBourdon16 = true;
    bst.pedalStringBass = true;
    bst.presetMarimba = true;
    bst.vibrato = true;
    bst.reverb = 0.40;
    benchEng.applyState(bst);

    for (int m : {60, 64, 67, 71, 74})
    {
        benchEng.noteOn(Manual::Upper, m);
    }
    for (int m : {48, 52, 55, 59})
    {
        benchEng.noteOn(Manual::Lower, m);
    }
    benchEng.noteOn(Manual::Pedal, 36);

    std::array<float, 128> mOut{}, rOut{}, sOut{};
    for (int w = 0; w < 16; ++w)
    {
        benchEng.processBlock(128, mOut.data(), rOut.data(), sOut.data());
    }
    constexpr int kBlocks = (48000 * 2) / 128; // 750 blocks = 2.0s audio
    const bool onCi = isCiEnvironment();
    const double maxRtf = onCi ? 0.50 : 0.25;
    const int maxTrials = kStrictPerfChecks ? 3 : 1;
    double bestElapsedS = 1e9;
    double bestRtf = 1e9;
    bool outputsFinite = true;
    for (int trial = 0; trial < maxTrials; ++trial)
    {
        const auto t0 = std::chrono::steady_clock::now();
        for (int b = 0; b < kBlocks; ++b)
        {
            benchEng.processBlock(128, mOut.data(), rOut.data(), sOut.data());
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double elapsedS = std::chrono::duration<double>(t1 - t0).count();
        const double rtf = elapsedS / 2.0;
        for (std::size_t i = 0; i < mOut.size(); ++i)
        {
            if (!std::isfinite(mOut[i]) || !std::isfinite(rOut[i]) || !std::isfinite(sOut[i]))
            {
                outputsFinite = false;
            }
        }
        if (rtf < bestRtf)
        {
            bestRtf = rtf;
            bestElapsedS = elapsedS;
        }
        if (bestRtf < maxRtf)
        {
            break;
        }
    }
    REQUIRE(outputsFinite);
    const double speedup = 2.0 / std::max(bestElapsedS, 1e-9);
    if constexpr (kStrictPerfChecks)
    {
        std::printf("[PERF] 10-voice dense KE-310 + Marimba + Vibrato + Reverb (2.0s @ 48kHz, CI=%d): %.4fs elapsed (RTF=%.4f, %.1fx realtime, limit=%.2f)\n",
                    onCi ? 1 : 0, bestElapsedS, bestRtf, speedup, maxRtf);
        REQUIRE(bestRtf < maxRtf);
    }
    else
    {
        std::printf("[PERF][skipped strict threshold: sanitizer/debug build] 10-voice dense KE-310 (2.0s @ 48kHz): %.4fs elapsed (RTF=%.4f, %.1fx realtime)\n",
                    bestElapsedS, bestRtf, speedup);
    }
}

TEST_CASE("11. Expression pedal loudness compensation, smooth automation & Knee Sustainer", "[dsp][effects]")
{
    // 1) At expression = 1.0, loudness compensation is 100% bypassed (bit-exact parity with false)
    KE310Engine eTrue, eFalse;
    eTrue.prepare(48000.0);
    eFalse.prepare(48000.0);
    KE310State st;
    st.upperTibia8 = false;
    st.upperString8 = true;
    st.expression = 1.0;
    st.expressionLoudnessComp = true;
    eTrue.applyState(st);
    st.expressionLoudnessComp = false;
    eFalse.applyState(st);

    const auto outT = renderEvents(eTrue, {{0.02, true, Manual::Upper, 60}, {0.40, false, Manual::Upper, 60}}, 0.50);
    const auto outF = renderEvents(eFalse, {{0.02, true, Manual::Upper, 60}, {0.40, false, Manual::Upper, 60}}, 0.50);
    double maxDiff = 0.0;
    for (std::size_t i = 0; i < outT.mix.size(); ++i)
    {
        maxDiff = std::max(maxDiff, std::abs(outT.mix[i] - outF.mix[i]));
    }
    REQUIRE(maxDiff == 0.0);

    // 2) At expression = 0.25, loudness compensation preserves bass/warmth (> +1.5 dB H1-to-H5 relative lift)
    eTrue.reset();
    eFalse.reset();
    st.expression = 0.25;
    st.expressionLoudnessComp = true;
    eTrue.applyState(st);
    st.expressionLoudnessComp = false;
    eFalse.applyState(st);

    const auto quietT = renderEvents(eTrue, {{0.02, true, Manual::Upper, 60}, {0.50, false, Manual::Upper, 60}}, 0.55);
    const auto quietF = renderEvents(eFalse, {{0.02, true, Manual::Upper, 60}, {0.50, false, Manual::Upper, 60}}, 0.55);
    const double f0 = eTrue.tos().noteFreq(60);
    const double tiltT = goertzelDb(quietT.mix.data() + 9600, 9600, 48000.0, f0)
                       - goertzelDb(quietT.mix.data() + 9600, 9600, 48000.0, 5.0 * f0);
    const double tiltF = goertzelDb(quietF.mix.data() + 9600, 9600, 48000.0, f0)
                       - goertzelDb(quietF.mix.data() + 9600, 9600, 48000.0, 5.0 * f0);
    REQUIRE(tiltT - tiltF > 1.5);

    // 3) Knee Sustainer extends Upper 8'/4' release identically to Upper Sustain (Manual P.21)
    KE310Engine eKnee, eUpper;
    eKnee.prepare(48000.0);
    eUpper.prepare(48000.0);
    KE310State stSust;
    stSust.upperTibia8 = true;
    stSust.upperSustainTime = 0.50;
    stSust.kneeSustain = true;
    stSust.upperSustain = false;
    eKnee.applyState(stSust);
    stSust.kneeSustain = false;
    stSust.upperSustain = true;
    eUpper.applyState(stSust);

    const auto outKnee = renderEvents(eKnee, {{0.02, true, Manual::Upper, 60}, {0.15, false, Manual::Upper, 60}}, 0.60);
    const auto outUp = renderEvents(eUpper, {{0.02, true, Manual::Upper, 60}, {0.15, false, Manual::Upper, 60}}, 0.60);
    double maxSustDiff = 0.0;
    for (std::size_t i = 0; i < outKnee.mix.size(); ++i)
    {
        maxSustDiff = std::max(maxSustDiff, std::abs(outKnee.mix[i] - outUp.mix[i]));
    }
    REQUIRE(maxSustDiff == 0.0);
    REQUIRE(computeRms(outKnee.mix.data() + 20000, 4000) > 0.002);

    // 4) Dense multi-manual chord scales linearly with totalVolume and stays below 0 dBFS (< 1.0 peak)
    auto renderFullChord = [](double totalVol)
    {
        KE310Engine eng;
        eng.prepare(48000.0);
        KE310State chordSt;
        chordSt.upperTibia16 = true;
        chordSt.upperTibia8 = true;
        chordSt.upperTibia4 = true;
        chordSt.upperDiapason8 = true;
        chordSt.lowerTibia8 = true;
        chordSt.lowerTibia4 = true;
        chordSt.lowerDiapason8 = true;
        chordSt.pedalBourdon16 = true;
        chordSt.pedalMajorFlute8 = true;
        chordSt.reverb = 0.25;
        chordSt.totalVolume = totalVol;
        eng.applyState(chordSt);

        for (int n : {60, 64, 67, 72})
        {
            eng.noteOn(Manual::Upper, n);
        }
        for (int n : {48, 52, 55})
        {
            eng.noteOn(Manual::Lower, n);
        }
        eng.noteOn(Manual::Pedal, 36);

        RenderedBuses res;
        constexpr int kN = 12000;
        res.mix.resize(kN);
        res.rotor.resize(kN);
        res.stationary.resize(kN);
        eng.processBlock(kN, res.mix.data(), res.rotor.data(), res.stationary.data());
        return res;
    };

    const auto loudChord = renderFullChord(0.85);
    const auto quietChord = renderFullChord(0.20);
    double peakLoud = 0.0;
    double maxLinErr = 0.0;
    constexpr double kVolRatio = 0.85 / 0.20;
    for (std::size_t i = 0; i < loudChord.mix.size(); ++i)
    {
        peakLoud = std::max(peakLoud, std::abs(loudChord.mix[i]));
        maxLinErr = std::max(maxLinErr, std::abs(loudChord.mix[i] - quietChord.mix[i] * kVolRatio));
    }
    REQUIRE(peakLoud > 0.10);
    REQUIRE(peakLoud < 1.0);
    REQUIRE(maxLinErr < 1e-12);
}

TEST_CASE("12. Upper Preset circuit authenticity (clickless repeat, Vibrato cancel, combined decay, Upper Sustain)", "[dsp][presets]")
{
    constexpr double fs = 48000.0;

    // 1) Banjo & Mandolin rapid staccato / release clicklessness (continuous RC pulse)
    for (bool isMandolin : {false, true})
    {
        KE310Engine eng;
        eng.prepare(fs);
        KE310State st;
        st.upperTibia8 = false;
        st.organSilent = true;
        st.presetBanjo = !isMandolin;
        st.presetMandolin = isMandolin;
        st.repeatRate = 0.83; // exp58: ~9.03 Hz -> period ~110.7 ms
        st.presetVolume = 1.0;
        st.totalVolume = 0.85;
        eng.applyState(st);

        // Trigger note and release just after a pulse peak (~0.115s after noteOn)
        std::vector<TimedEvent> evs;
        for (int k = 0; k < 4; ++k)
        {
            const double t0 = 0.01 + 0.20 * static_cast<double>(k);
            evs.push_back({t0, true, Manual::Upper, 60 + k});
            evs.push_back({t0 + 0.115, false, Manual::Upper, 60 + k});
        }
        const auto res = renderEvents(eng, evs, 0.95);

        const std::size_t sOff = static_cast<std::size_t>((0.01 + 0.115) * fs);
        const std::size_t win2ms = static_cast<std::size_t>(0.002 * fs);
        const double preRms = computeRms(res.mix.data() + sOff - win2ms, win2ms);
        const double postRms = computeRms(res.mix.data() + sOff, win2ms);
        REQUIRE(preRms > 0.002);
        // Continuous RC decays smoothly instead of instantaneous zero-drop click
        REQUIRE(postRms > 0.60 * preRms);

        // Transition-local discontinuity right across noteOn/noteOff (+/- 3 samples) stays tiny (no step click)
        for (const auto& ev : evs)
        {
            const std::size_t idx = static_cast<std::size_t>(ev.timeS * fs);
            const std::size_t lo = (idx > 3) ? (idx - 3) : 1;
            const std::size_t hi = std::min(res.mix.size(), idx + 4);
            double boundaryJump = 0.0;
            for (std::size_t j = lo; j < hi; ++j)
            {
                boundaryJump = std::max(boundaryJump, std::abs(res.mix[j] - res.mix[j - 1]));
            }
            REQUIRE(boundaryJump < 0.035);
        }

        // Also compare single noteOff against continuous held note to verify zero cutoff impulse
        KE310Engine eHeld;
        eHeld.prepare(fs);
        eHeld.applyState(st);
        const auto resHeld = renderEvents(eHeld, {{0.01, true, Manual::Upper, 60}}, 0.20);
        double maxCutoffStep = 0.0;
        for (std::size_t j = sOff; j < sOff + 8; ++j)
        {
            const double dPrev = res.mix[j - 1] - resHeld.mix[j - 1];
            const double dCurr = res.mix[j] - resHeld.mix[j];
            maxCutoffStep = std::max(maxCutoffStep, std::abs(dCurr - dPrev));
        }
        REQUIRE(maxCutoffStep < 0.001);
    }

    // 2) PIANO / HARPSICHORD forcibly cancel VIBRATO and DELAY VIBRATO, and can layer together
    for (bool useHarpsi : {false, true})
    {
        KE310Engine eVib, eNoVib;
        eVib.prepare(fs);
        eNoVib.prepare(fs);
        KE310State st;
        st.upperTibia8 = true;
        st.presetPiano = !useHarpsi;
        st.presetHarpsichord = useHarpsi;
        st.vibrato = true;
        st.delayVibrato = true;
        eVib.applyState(st);
        st.vibrato = false;
        st.delayVibrato = false;
        eNoVib.applyState(st);

        const auto outVib = renderEvents(eVib, {{0.02, true, Manual::Upper, 60}, {0.95, false, Manual::Upper, 60}}, 1.05);
        const auto outNoVib = renderEvents(eNoVib, {{0.02, true, Manual::Upper, 60}, {0.95, false, Manual::Upper, 60}}, 1.05);
        double maxDiff = 0.0;
        for (std::size_t i = 0; i < outVib.mix.size(); ++i)
        {
            maxDiff = std::max(maxDiff, std::abs(outVib.mix[i] - outNoVib.mix[i]));
        }
        REQUIRE(maxDiff == 0.0);
    }

    {
        KE310Engine eBoth, eHarpsiOnly;
        eBoth.prepare(fs);
        eHarpsiOnly.prepare(fs);
        KE310State st;
        st.upperTibia8 = false;
        st.organSilent = true;
        st.presetPiano = true;
        st.presetHarpsichord = true;
        eBoth.applyState(st);
        st.presetPiano = false;
        eHarpsiOnly.applyState(st);
        const auto outBoth = renderEvents(eBoth, {{0.02, true, Manual::Upper, 60}, {0.50, false, Manual::Upper, 60}}, 0.55);
        const auto outH = renderEvents(eHarpsiOnly, {{0.02, true, Manual::Upper, 60}, {0.50, false, Manual::Upper, 60}}, 0.55);
        std::vector<double> diff(outBoth.mix.size());
        for (std::size_t i = 0; i < diff.size(); ++i)
        {
            diff[i] = outBoth.mix[i] - outH.mix[i];
        }
        REQUIRE(computeRms(diff.data() + 960, 4800) > 0.01);
    }

    // 3) Combining WOW TRUMPET / BANJO / MANDOLIN / MARIMBA with PIANO decays cleanly (zero stuck drone)
    for (int presetKind = 0; presetKind < 4; ++presetKind)
    {
        KE310Engine eng;
        eng.prepare(fs);
        KE310State st;
        st.upperTibia8 = false;
        st.organSilent = true;
        st.presetPiano = true;
        st.presetWowTrumpet = (presetKind == 0);
        st.presetBanjo = (presetKind == 1);
        st.presetMandolin = (presetKind == 2);
        st.presetMarimba = (presetKind == 3);
        eng.applyState(st);

        const auto res = renderEvents(eng, {{0.02, true, Manual::Upper, 60}}, 2.60);
        const double earlyRms = computeRms(res.mix.data() + static_cast<std::size_t>(0.02 * fs),
                                           static_cast<std::size_t>(0.25 * fs));
        const double lateRms = computeRms(res.mix.data() + static_cast<std::size_t>(2.15 * fs),
                                          static_cast<std::size_t>(0.40 * fs));
        REQUIRE(earlyRms > 0.01);
        REQUIRE(lateRms < 0.015 * earlyRms);
    }

    // 4) UPPER SUSTAIN on non-PERCUS Upper Presets, PERCUS immunity, and Piano early-vs-late release
    {
        // 4a) MARIMBA (alone + Reg #28 "Surf"), WOW TRUMPET, BANJO, MANDOLIN all receive UPPER SUSTAIN
        for (int presetKind = 0; presetKind < 4; ++presetKind)
        {
            auto renderSust = [&](bool sustainOn)
            {
                KE310Engine eng;
                eng.prepare(fs);
                KE310State st;
                st.upperTibia8 = false;
                st.organSilent = true;
                st.presetMarimba = (presetKind == 0);
                st.presetWowTrumpet = (presetKind == 1);
                st.presetBanjo = (presetKind == 2);
                st.presetMandolin = (presetKind == 3);
                st.upperSustain = sustainOn;
                st.upperSustainTime = 0.85;
                eng.applyState(st);
                return renderEvents(eng, {{0.02, true, Manual::Upper, 60}, {0.15, false, Manual::Upper, 60}}, 0.90);
            };
            const auto outSust = renderSust(true);
            const auto outDry = renderSust(false);
            const double tailSust = computeRms(outSust.mix.data() + static_cast<std::size_t>(0.35 * fs),
                                               static_cast<std::size_t>(0.40 * fs));
            const double tailDry = computeRms(outDry.mix.data() + static_cast<std::size_t>(0.35 * fs),
                                              static_cast<std::size_t>(0.40 * fs));
            REQUIRE(tailSust > 0.005);
            REQUIRE(tailSust > 20.0 * std::max(tailDry, 1e-9));

            if (presetKind == 0)
            {
                // Verify MARIMBA Dual-VCA continues pulsing during sustain tail (enabling Reg #28 "Surf")
                double minWin = 1e9;
                double maxWin = 0.0;
                const std::size_t win20ms = static_cast<std::size_t>(0.020 * fs);
                for (std::size_t s = static_cast<std::size_t>(0.22 * fs);
                     s + win20ms <= static_cast<std::size_t>(0.55 * fs);
                     s += static_cast<std::size_t>(0.010 * fs))
                {
                    const double r = computeRms(outSust.mix.data() + s, win20ms);
                    minWin = std::min(minWin, r);
                    maxWin = std::max(maxWin, r);
                }
                REQUIRE(maxWin > 1.35 * std::max(minWin, 1e-9));
            }
        }

        // Verify Reg #28 "Surf" (TIBIA 8' + MARIMBA + UPPER SUSTAIN) layers both voices in sustain tail
        {
            KE310Engine eSurf, eTibiaOnly;
            eSurf.prepare(fs);
            eTibiaOnly.prepare(fs);
            KE310State stSurf;
            stSurf.upperTibia8 = true;
            stSurf.presetMarimba = true;
            stSurf.upperSustain = true;
            stSurf.upperSustainTime = 0.85;
            eSurf.applyState(stSurf);
            stSurf.presetMarimba = false;
            eTibiaOnly.applyState(stSurf);
            const auto outSurf = renderEvents(eSurf, {{0.02, true, Manual::Upper, 60}, {0.15, false, Manual::Upper, 60}}, 0.90);
            const auto outTib = renderEvents(eTibiaOnly, {{0.02, true, Manual::Upper, 60}, {0.15, false, Manual::Upper, 60}}, 0.90);
            std::vector<double> marimbaDiff(outSurf.mix.size());
            for (std::size_t i = 0; i < marimbaDiff.size(); ++i)
            {
                marimbaDiff[i] = outSurf.mix[i] - outTib.mix[i];
            }
            REQUIRE(computeRms(marimbaDiff.data() + static_cast<std::size_t>(0.35 * fs),
                               static_cast<std::size_t>(0.40 * fs)) > 0.008);
        }

        // 4b) PERCUS 2 2/3' ignores UPPER SUSTAIN
        KE310Engine ePSust, ePDry;
        ePSust.prepare(fs);
        ePDry.prepare(fs);
        KE310State stP;
        stP.upperTibia8 = false;
        stP.organSilent = true;
        stP.presetPerc2_23 = true;
        stP.upperSustainTime = 0.90;
        stP.upperSustain = true;
        ePSust.applyState(stP);
        stP.upperSustain = false;
        ePDry.applyState(stP);
        const auto oPS = renderEvents(ePSust, {{0.02, true, Manual::Upper, 60}, {0.08, false, Manual::Upper, 60}}, 0.45);
        const auto oPD = renderEvents(ePDry, {{0.02, true, Manual::Upper, 60}, {0.08, false, Manual::Upper, 60}}, 0.45);
        double maxPercDiff = 0.0;
        for (std::size_t i = 0; i < oPS.mix.size(); ++i)
        {
            maxPercDiff = std::max(maxPercDiff, std::abs(oPS.mix[i] - oPD.mix[i]));
        }
        REQUIRE(maxPercDiff == 0.0);

        // 4c) PIANO with UPPER SUSTAIN: early release sustains strongly, late release has no sustain tail
        for (bool useHarpsi : {false, true})
        {
            KE310Engine eEarly, eEarlyDry, eLate;
            eEarly.prepare(fs);
            eEarlyDry.prepare(fs);
            eLate.prepare(fs);
            KE310State stPH;
            stPH.upperTibia8 = false;
            stPH.organSilent = true;
            stPH.presetPiano = !useHarpsi;
            stPH.presetHarpsichord = useHarpsi;
            stPH.upperSustainTime = 0.85;
            stPH.upperSustain = true;
            eEarly.applyState(stPH);
            eLate.applyState(stPH);
            stPH.upperSustain = false;
            eEarlyDry.applyState(stPH);

            const auto rEarly = renderEvents(eEarly, {{0.02, true, Manual::Upper, 60}, {0.07, false, Manual::Upper, 60}}, 1.00);
            const auto rEarlyDry = renderEvents(eEarlyDry, {{0.02, true, Manual::Upper, 60}, {0.07, false, Manual::Upper, 60}}, 1.00);
            const auto rLate = renderEvents(eLate, {{0.02, true, Manual::Upper, 60}, {2.80, false, Manual::Upper, 60}}, 3.30);

            const double atkRms = computeRms(rEarly.mix.data() + static_cast<std::size_t>(0.02 * fs),
                                             static_cast<std::size_t>(0.05 * fs));
            const double earlyTailSust = computeRms(rEarly.mix.data() + static_cast<std::size_t>(0.25 * fs),
                                                    static_cast<std::size_t>(0.40 * fs));
            const double earlyTailDry = computeRms(rEarlyDry.mix.data() + static_cast<std::size_t>(0.25 * fs),
                                                   static_cast<std::size_t>(0.40 * fs));
            const double lateTail = computeRms(rLate.mix.data() + static_cast<std::size_t>(2.85 * fs),
                                               static_cast<std::size_t>(0.40 * fs));
            REQUIRE(earlyTailSust > 0.25 * atkRms);
            REQUIRE(earlyTailSust > 10.0 * std::max(earlyTailDry, 1e-9));
            REQUIRE(lateTail < 0.005 * atkRms);
        }
    }
}

TEST_CASE("13. Hornless RotaryDrumSpeaker inertia, Doppler/baffle stereo modulation, custom speeds & dry bypass", "[dsp][rotary]")
{
    static constexpr double kFs = 48000.0;
    static constexpr int kBlock = 128;

    auto renderSilentBlocks = [](RotaryDrumSpeaker& spk, double seconds, double fs = 48000.0)
    {
        const int total = static_cast<int>(std::llround(seconds * fs));
        std::array<double, kBlock> in{}, outL{}, outR{};
        int pos = 0;
        while (pos < total)
        {
            const int n = std::min(kBlock, total - pos);
            spk.processBlock(n, in.data(), outL.data(), outR.data());
            pos += n;
        }
    };

    // 1) Bit-exact dry bypass at rest (CHORUS OFF, TREMOLO OFF)
    {
        RotaryDrumSpeaker spk;
        spk.prepare(kFs);
        REQUIRE(spk.isBypassed());

        std::vector<double> in(1024), outL(1024), outR(1024);
        for (int i = 0; i < 1024; ++i)
        {
            in[static_cast<std::size_t>(i)] = 0.5 * std::sin(2.0 * std::numbers::pi * 440.0 * i / kFs);
        }
        spk.processBlock(1024, in.data(), outL.data(), outR.data());
        for (int i = 0; i < 1024; ++i)
        {
            REQUIRE(outL[static_cast<std::size_t>(i)] == in[static_cast<std::size_t>(i)]);
            REQUIRE(outR[static_cast<std::size_t>(i)] == in[static_cast<std::size_t>(i)]);
        }
        REQUIRE(spk.isBypassed());
    }

    // 2) Smooth acceleration (0 -> Slow -> Fast) and slower coast-down (Fast -> Slow -> Brake 0 Hz)
    {
        RotaryDrumSpeaker spk;
        spk.prepare(kFs);
        RotaryDrumConfig cfg;
        cfg.chorus = true;
        cfg.tremolo = false;
        spk.setConfig(cfg);

        // Engage CHORUS: at 0.5 s mid-ramp, at 4.0 s settled near 0.80 Hz
        renderSilentBlocks(spk, 0.5);
        REQUIRE(spk.currentSpeedHz() > 0.25);
        REQUIRE(spk.currentSpeedHz() < 0.65);
        renderSilentBlocks(spk, 3.5);
        REQUIRE(spk.currentSpeedHz() == Catch::Approx(0.80).margin(0.03));

        // Engage TREMOLO (with CHORUS still ON -> TREMOLO overrides): smooth spin-up to 6.00 Hz
        cfg.tremolo = true;
        spk.setConfig(cfg);
        renderSilentBlocks(spk, 0.5);
        REQUIRE(spk.currentSpeedHz() > 1.5);
        REQUIRE(spk.currentSpeedHz() < 4.5);
        renderSilentBlocks(spk, 4.5);
        const double fastSettled = spk.currentSpeedHz();
        REQUIRE(fastSettled == Catch::Approx(6.00).margin(0.05));

        // Compare acceleration rate (1.0 s from slow->fast) vs coast deceleration rate (1.0 s fast->slow)
        cfg.tremolo = false;
        spk.setConfig(cfg);
        renderSilentBlocks(spk, 1.0);
        const double speedAfter1sDecel = spk.currentSpeedHz();
        const double decelFraction = (fastSettled - speedAfter1sDecel) / (fastSettled - 0.80);
        REQUIRE(decelFraction > 0.30);
        REQUIRE(decelFraction < 0.55); // noticeably slower than accel (1 - exp(-1/0.9) ≈ 0.67)

        renderSilentBlocks(spk, 10.0);
        REQUIRE(spk.currentSpeedHz() == Catch::Approx(0.80).margin(0.05));

        // Brake to rest (both switches OFF): audible spin-down first, then bit-exact bypass
        cfg.chorus = false;
        spk.setConfig(cfg);
        renderSilentBlocks(spk, 0.5);
        REQUIRE(spk.currentSpeedHz() > 0.35);
        REQUIRE(spk.currentWetMix() > 0.99);
        renderSilentBlocks(spk, 8.0);
        REQUIRE(spk.currentSpeedHz() == 0.0);
        REQUIRE(spk.isBypassed());

        std::array<double, 256> dryIn{}, dryL{}, dryR{};
        for (int i = 0; i < 256; ++i)
        {
            dryIn[static_cast<std::size_t>(i)] = 0.4 * std::sin(2.0 * std::numbers::pi * 330.0 * i / kFs);
        }
        spk.processBlock(256, dryIn.data(), dryL.data(), dryR.data());
        for (int i = 0; i < 256; ++i)
        {
            REQUIRE(dryL[static_cast<std::size_t>(i)] == dryIn[static_cast<std::size_t>(i)]);
            REQUIRE(dryR[static_cast<std::size_t>(i)] == dryIn[static_cast<std::size_t>(i)]);
        }
    }

    // 3) User-adjustable Slow & Fast speeds
    {
        RotaryDrumSpeaker spk;
        spk.prepare(kFs);
        RotaryDrumConfig cfg;
        cfg.slowHz = 1.40;
        cfg.fastHz = 7.80;
        cfg.chorus = true;
        spk.setConfig(cfg);
        renderSilentBlocks(spk, 6.0);
        REQUIRE(spk.currentSpeedHz() == Catch::Approx(1.40).margin(0.05));

        cfg.tremolo = true;
        spk.setConfig(cfg);
        renderSilentBlocks(spk, 6.0);
        REQUIRE(spk.currentSpeedHz() == Catch::Approx(7.80).margin(0.08));
    }

    // 4) Stereo L/R decorrelation, AM/baffle modulation, linear headroom & multirate stability
    for (double fs : {44100.0, 48000.0, 88200.0, 96000.0})
    {
        RotaryDrumSpeaker spk;
        spk.prepare(fs);
        RotaryDrumConfig cfg;
        cfg.tremolo = true;
        cfg.fastHz = 6.00;
        spk.setConfig(cfg);

        // Warm up motor to steady-state fast rotation
        renderSilentBlocks(spk, 5.5, fs);

        const int total = static_cast<int>(std::llround(1.0 * fs));
        std::vector<double> in(static_cast<std::size_t>(total));
        std::vector<double> outL(static_cast<std::size_t>(total));
        std::vector<double> outR(static_cast<std::size_t>(total));
        for (int i = 0; i < total; ++i)
        {
            in[static_cast<std::size_t>(i)] = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * i / fs);
        }

        int pos = 0;
        while (pos < total)
        {
            const int n = std::min(kBlock, total - pos);
            spk.processBlock(n, in.data() + pos, outL.data() + pos, outR.data() + pos);
            pos += n;
        }

        double peak = 0.0;
        double diffSq = 0.0;
        for (int i = 0; i < total; ++i)
        {
            const double l = outL[static_cast<std::size_t>(i)];
            const double r = outR[static_cast<std::size_t>(i)];
            REQUIRE(std::isfinite(l));
            REQUIRE(std::isfinite(r));
            peak = std::max({peak, std::abs(l), std::abs(r)});
            const double d = l - r;
            diffSq += d * d;
        }
        const double rmsL = computeRms(outL.data(), total);
        const double rmsDiff = std::sqrt(diffSq / static_cast<double>(total));

        INFO("Sample rate = " << fs << " peak=" << peak << " rmsL=" << rmsL << " rmsDiff=" << rmsDiff);
        REQUIRE(peak < 0.70);
        REQUIRE(rmsL > 0.22);
        REQUIRE(rmsL < 0.45);
        REQUIRE(rmsDiff > 0.05 * rmsL);

        // Verify periodic amplitude/baffle modulation over one second of 20 ms windows
        const int win = static_cast<int>(0.020 * fs);
        const int hop = static_cast<int>(0.010 * fs);
        double minWin = 1e9;
        double maxWin = 0.0;
        for (int s = win; s + win <= total; s += hop)
        {
            const double wRms = computeRms(outL.data() + s, win);
            minWin = std::min(minWin, wRms);
            maxWin = std::max(maxWin, wRms);
        }
        REQUIRE(maxWin > 1.35 * std::max(minWin, 1e-9));
    }
}

TEST_CASE("14. Upper String 16' bypasses Upper Sustain & clickless live tone-tab switching", "[dsp][sustain][clickless]")
{
    constexpr double fs = 48000.0;

    // 1) UPPER STRING 16' ignores UPPER SUSTAIN & KNEE SUSTAIN (matches UPPER TIBIA 16')
    {
        KE310Engine eSust, eKnee, eDry, eStr8;
        eSust.prepare(fs);
        eKnee.prepare(fs);
        eDry.prepare(fs);
        eStr8.prepare(fs);

        KE310State st;
        st.upperTibia8 = false;
        st.upperString16 = true;
        st.upperSustainTime = 0.85;
        st.upperSustain = false;
        st.kneeSustain = false;
        eDry.applyState(st);

        st.upperSustain = true;
        eSust.applyState(st);

        st.upperSustain = false;
        st.kneeSustain = true;
        eKnee.applyState(st);

        KE310State st8;
        st8.upperTibia8 = false;
        st8.upperString8 = true;
        st8.upperSustain = true;
        st8.upperSustainTime = 0.85;
        eStr8.applyState(st8);

        const auto outDry = renderEvents(eDry, {{0.02, true, Manual::Upper, 60}, {0.15, false, Manual::Upper, 60}}, 0.60);
        const auto outSust = renderEvents(eSust, {{0.02, true, Manual::Upper, 60}, {0.15, false, Manual::Upper, 60}}, 0.60);
        const auto outKnee = renderEvents(eKnee, {{0.02, true, Manual::Upper, 60}, {0.15, false, Manual::Upper, 60}}, 0.60);
        const auto outStr8 = renderEvents(eStr8, {{0.02, true, Manual::Upper, 60}, {0.15, false, Manual::Upper, 60}}, 0.60);

        double maxSustDiff = 0.0;
        double maxKneeDiff = 0.0;
        for (std::size_t i = 0; i < outDry.mix.size(); ++i)
        {
            maxSustDiff = std::max(maxSustDiff, std::abs(outSust.mix[i] - outDry.mix[i]));
            maxKneeDiff = std::max(maxKneeDiff, std::abs(outKnee.mix[i] - outDry.mix[i]));
        }
        INFO("maxSustDiff=" << maxSustDiff << " maxKneeDiff=" << maxKneeDiff);
        REQUIRE(maxSustDiff < 1e-12);
        REQUIRE(maxKneeDiff < 1e-12);

        const double tail16 = computeRms(outSust.mix.data() + static_cast<std::size_t>(0.25 * fs),
                                         static_cast<std::size_t>(0.20 * fs));
        const double tail8 = computeRms(outStr8.mix.data() + static_cast<std::size_t>(0.25 * fs),
                                        static_cast<std::size_t>(0.20 * fs));
        REQUIRE(tail16 < 1e-5);
        REQUIRE(tail8 > 0.005);

        // Also stays sustained during key-hold under Piano takeover (matching UPPER TIBIA 16')
        KE310Engine ePiano16, ePianoOnly;
        ePiano16.prepare(fs);
        ePianoOnly.prepare(fs);
        KE310State stP16;
        stP16.upperTibia8 = false;
        stP16.upperString16 = true;
        stP16.presetPiano = true;
        stP16.presetVolume = 0.0;
        ePiano16.applyState(stP16);
        stP16.upperString16 = false;
        ePianoOnly.applyState(stP16);
        const auto outP16 = renderEvents(ePiano16, {{0.05, true, Manual::Upper, 60}, {2.20, false, Manual::Upper, 60}}, 2.30);
        const auto outPO = renderEvents(ePianoOnly, {{0.05, true, Manual::Upper, 60}, {2.20, false, Manual::Upper, 60}}, 2.30);
        std::vector<double> str16Iso(outP16.mix.size());
        for (std::size_t i = 0; i < str16Iso.size(); ++i)
        {
            str16Iso[i] = outP16.mix[i] - outPO.mix[i];
        }
        const double rStart = computeRms(str16Iso.data() + static_cast<std::size_t>(0.08 * fs), static_cast<std::size_t>(0.12 * fs));
        const double rLate = computeRms(str16Iso.data() + static_cast<std::size_t>(1.60 * fs), static_cast<std::size_t>(0.30 * fs));
        REQUIRE(rStart > 0.005);
        REQUIRE(rLate > rStart * 0.85);
    }

    // Helper: measure max sample-to-sample jump around a switch sample index vs steady-state
    auto maxAbsDelta = [](const std::vector<double>& sig, int startIdx, int endIdx) -> double
    {
        const int lo = std::max(1, startIdx);
        const int hi = std::min(static_cast<int>(sig.size()), endIdx);
        double mx = 0.0;
        for (int i = lo; i < hi; ++i)
        {
            mx = std::max(mx, std::abs(sig[static_cast<std::size_t>(i)] - sig[static_cast<std::size_t>(i - 1)]));
        }
        return mx;
    };

    auto renderLiveToggle = [&](const KE310State& initialState,
                                const KE310State& toggledOffState,
                                const KE310State& toggledOnState,
                                Manual manual,
                                int midiNote,
                                std::vector<double>& outMix,
                                int& offSample,
                                int& onSample)
    {
        KE310Engine eng;
        eng.prepare(fs);
        eng.applyState(initialState);
        eng.noteOn(manual, midiNote);

        constexpr int kWarmupSamples = 4800; // 100 ms steady hold
        constexpr int kOffSamples = 2400;    // 50 ms off (well past 6 ms ramp)
        constexpr int kOnSamples = 2400;     // 50 ms back on
        constexpr int kBlock = 64;
        const int total = kWarmupSamples + kOffSamples + kOnSamples;
        outMix.assign(static_cast<std::size_t>(total), 0.0);
        std::vector<double> r(static_cast<std::size_t>(kBlock)), s(static_cast<std::size_t>(kBlock));

        offSample = kWarmupSamples;
        onSample = kWarmupSamples + kOffSamples;

        int pos = 0;
        while (pos < total)
        {
            if (pos == offSample)
            {
                eng.applyState(toggledOffState);
            }
            else if (pos == onSample)
            {
                eng.applyState(toggledOnState);
            }
            const int nextStop = (pos < offSample) ? offSample : ((pos < onSample) ? onSample : total);
            const int n = std::min(kBlock, nextStop - pos);
            eng.processBlock(n, outMix.data() + pos, r.data(), s.data());
            pos += n;
        }
    };

    // 2) Live toggling of Upper String 8' while note is held: smooth fade-out, silence, clickless fade-in
    {
        KE310State sOn, sOff;
        sOn.upperTibia8 = false;
        sOn.upperString8 = true;
        sOff = sOn;
        sOff.upperString8 = false;

        std::vector<double> sig;
        int offSample = 0, onSample = 0;
        renderLiveToggle(sOn, sOff, sOn, Manual::Upper, 60, sig, offSample, onSample);

        const double steadyDelta = maxAbsDelta(sig, offSample - 1024, offSample - 64);
        const double offEdgeDelta = maxAbsDelta(sig, offSample - 16, offSample + 16);
        const double onEdgeDelta = maxAbsDelta(sig, onSample - 16, onSample + 16);
        const double silentRms = computeRms(sig.data() + offSample + static_cast<int>(0.025 * fs),
                                            static_cast<int>(0.020 * fs));

        REQUIRE(steadyDelta > 1e-4);
        REQUIRE(silentRms < 1e-6);
        REQUIRE(offEdgeDelta <= steadyDelta * 1.25);
        REQUIRE(onEdgeDelta <= steadyDelta * 1.25);
    }

    // 3) Live toggling of Upper Tibia 4' alongside Tibia 8' (also exercises tibiaLoadGain smoothing)
    {
        KE310State sBoth, sOnly8;
        sBoth.upperTibia8 = true;
        sBoth.upperTibia4 = true;
        sOnly8.upperTibia8 = true;
        sOnly8.upperTibia4 = false;

        std::vector<double> sig;
        int offSample = 0, onSample = 0;
        renderLiveToggle(sBoth, sOnly8, sBoth, Manual::Upper, 60, sig, offSample, onSample);

        const double steadyDelta = maxAbsDelta(sig, offSample - 1024, offSample - 64);
        const double offEdgeDelta = maxAbsDelta(sig, offSample - 16, offSample + 16);
        const double onEdgeDelta = maxAbsDelta(sig, onSample - 16, onSample + 16);
        REQUIRE(offEdgeDelta <= steadyDelta * 1.25);
        REQUIRE(onEdgeDelta <= steadyDelta * 1.25);
    }

    // 4) Live toggling of WOW TRUMPET & MARIMBA presets mid-note (clears filter state & fades smoothly)
    {
        KE310State sOn, sOff;
        sOn.upperTibia8 = false;
        sOn.organSilent = true;
        sOn.presetWowTrumpet = true;
        sOn.presetMarimba = true;
        sOn.presetVolume = 1.0;
        sOff = sOn;
        sOff.presetWowTrumpet = false;
        sOff.presetMarimba = false;

        std::vector<double> sig;
        int offSample = 0, onSample = 0;
        renderLiveToggle(sOn, sOff, sOn, Manual::Upper, 60, sig, offSample, onSample);

        const double steadyDelta = maxAbsDelta(sig, offSample - 1024, offSample - 64);
        const double offEdgeDelta = maxAbsDelta(sig, offSample - 16, offSample + 16);
        const double onEdgeDelta = maxAbsDelta(sig, onSample - 16, onSample + 16);
        const double silentRms = computeRms(sig.data() + offSample + static_cast<int>(0.025 * fs),
                                            static_cast<int>(0.020 * fs));

        REQUIRE(steadyDelta > 1e-4);
        REQUIRE(silentRms < 1e-6);
        REQUIRE(offEdgeDelta <= steadyDelta * 1.25);
        REQUIRE(onEdgeDelta <= steadyDelta * 1.25);
    }

    // 5) Live toggling of ORGAN SILENT & Pedal Bourdon 16' mid-note
    {
        KE310State sOn, sOff;
        sOn.upperTibia8 = false;
        sOn.upperString8 = true;
        sOff = sOn;
        sOff.organSilent = true;

        std::vector<double> sig;
        int offSample = 0, onSample = 0;
        renderLiveToggle(sOn, sOff, sOn, Manual::Upper, 60, sig, offSample, onSample);

        const double steadyDelta = maxAbsDelta(sig, offSample - 1024, offSample - 64);
        const double silentRms = computeRms(sig.data() + offSample + static_cast<int>(0.025 * fs),
                                            static_cast<int>(0.020 * fs));
        REQUIRE(silentRms < 1e-6);
        REQUIRE(maxAbsDelta(sig, offSample - 16, offSample + 16) <= steadyDelta * 1.25);
        REQUIRE(maxAbsDelta(sig, onSample - 16, onSample + 16) <= steadyDelta * 1.25);
    }

    {
        KE310State sOn, sOff;
        sOn.upperTibia8 = false;
        sOn.pedalBourdon16 = true;
        sOn.pedalVolume = 1.0;
        sOff = sOn;
        sOff.pedalBourdon16 = false;

        std::vector<double> sig;
        int offSample = 0, onSample = 0;
        renderLiveToggle(sOn, sOff, sOn, Manual::Pedal, 36, sig, offSample, onSample);

        const double steadyDelta = maxAbsDelta(sig, offSample - 1024, offSample - 64);
        const double silentRms = computeRms(sig.data() + offSample + static_cast<int>(0.025 * fs),
                                            static_cast<int>(0.020 * fs));
        REQUIRE(steadyDelta > 1e-4);
        REQUIRE(silentRms < 1e-6);
        REQUIRE(maxAbsDelta(sig, offSample - 16, offSample + 16) <= steadyDelta * 1.25);
        REQUIRE(maxAbsDelta(sig, onSample - 16, onSample + 16) <= steadyDelta * 1.25);
    }
}

TEST_CASE("15. V2 Block-size invariance (1, 16, 64, 128, 512, 1024 samples)", "[dsp][v2][block]")
{
    auto renderWithBlock = [](int blockSize) -> std::vector<double>
    {
        KE310Engine eng;
        eng.prepare(48000.0);
        KE310State st;
        st.upperTibia16 = true;
        st.upperTibia8 = true;
        st.upperTibia4 = true;
        st.upperTibia2_23 = true;
        st.upperString8 = true;
        st.upperOboe8 = true;
        st.lowerHorn8 = true;
        st.pedalBourdon16 = true;
        st.pedalMajorFlute8 = true;
        st.pedalStringBass = true;
        st.pedalSustain = true;
        st.upperSustain = true;
        st.vibrato = true;
        st.reverb = 0.25;
        st.enableKeyingTransients = true;
        st.enableCrosstalk = true;
        st.enableSubOctBleed = true;
        st.enableKeyClickNoise = false;
        st.enableIdleTosLeakage = false;
        st.freeRunPhase = false;
        eng.applyState(st);

        constexpr int total = 16384;
        eng.noteOn(Manual::Pedal, 36);
        eng.noteOn(Manual::Lower, 48);
        eng.noteOn(Manual::Upper, 60);
        eng.noteOn(Manual::Upper, 72);

        std::vector<double> mix(total), rot(total), stat(total);
        int pos = 0;
        while (pos < total)
        {
            if (pos == 8192)
            {
                eng.noteOff(Manual::Pedal, 36);
                eng.noteOff(Manual::Upper, 60);
            }
            const int nextStop = (pos < 8192) ? 8192 : total;
            const int n = std::min({blockSize, nextStop - pos, total - pos});
            eng.processBlock(n, mix.data() + pos, rot.data() + pos, stat.data() + pos);
            pos += n;
        }
        return mix;
    };

    const auto ref = renderWithBlock(128);
    for (int bs : {1, 16, 64, 512, 1024})
    {
        const auto cmp = renderWithBlock(bs);
        double maxDiff = 0.0;
        for (std::size_t i = 0; i < ref.size(); ++i)
        {
            maxDiff = std::max(maxDiff, std::abs(cmp[i] - ref[i]));
        }
        INFO("V2 block size " << bs << " maxDiff vs 128 = " << maxDiff);
        REQUIRE(maxDiff <= 1e-6);
    }
}

void fftRadix2(std::vector<std::complex<double>>& a)
{
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i)
    {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
        {
            j ^= bit;
        }
        j ^= bit;
        if (i < j)
        {
            std::swap(a[i], a[j]);
        }
    }
    for (std::size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * std::numbers::pi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (std::size_t i = 0; i < n; i += len)
        {
            std::complex<double> w(1.0, 0.0);
            const std::size_t half = len >> 1;
            for (std::size_t j = 0; j < half; ++j)
            {
                const auto u = a[i + j];
                const auto v = a[i + j + half] * w;
                a[i + j] = u + v;
                a[i + j + half] = u - v;
                w *= wlen;
            }
        }
    }
}

double hzToErbNumber(double fHz) noexcept
{
    return 21.4 * std::log10(0.00437 * fHz + 1.0);
}

double erbNumberToHz(double erb) noexcept
{
    return (std::pow(10.0, erb / 21.4) - 1.0) / 0.00437;
}

std::array<double, 40> computeErbBandPower(const double* x, std::size_t n, double sr,
                                           double fMin = 20.0, double fMax = 16000.0)
{
    std::array<double, 40> bands{};
    if (n < 256)
    {
        return bands;
    }
    const double rms = computeRms(x, static_cast<int>(n)) + 1e-12;
    std::size_t nfft = 4096;
    while (nfft < n && nfft < 65536)
    {
        nfft <<= 1;
    }
    const std::size_t useN = std::min(n, nfft);
    std::vector<std::complex<double>> buf(nfft, std::complex<double>(0.0, 0.0));
    const double invNm1 = (useN > 1) ? (1.0 / static_cast<double>(useN - 1)) : 1.0;
    double winSum = 0.0;
    for (std::size_t i = 0; i < useN; ++i)
    {
        const double w = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * static_cast<double>(i) * invNm1));
        buf[i] = std::complex<double>((x[i] / rms) * w, 0.0);
        winSum += w;
    }
    const double invWinSum = (winSum > 0.0) ? (1.0 / winSum) : 1.0;
    for (std::size_t i = 0; i < useN; ++i)
    {
        buf[i] *= invWinSum;
    }
    fftRadix2(buf);

    const std::size_t nBins = nfft / 2 + 1;
    std::vector<double> pwr(nBins);
    for (std::size_t k = 0; k < nBins; ++k)
    {
        pwr[k] = std::norm(buf[k]);
    }

    const double hi = std::min(fMax, 0.48 * sr);
    const double eLo = hzToErbNumber(fMin);
    const double eHi = hzToErbNumber(hi);
    std::array<double, 42> centers{};
    for (std::size_t i = 0; i < 42; ++i)
    {
        const double frac = static_cast<double>(i) / 41.0;
        centers[i] = erbNumberToHz(eLo + frac * (eHi - eLo));
    }

    const double df = sr / static_cast<double>(nfft);
    for (std::size_t b = 0; b < 40; ++b)
    {
        const double lo = centers[b];
        const double c = centers[b + 1];
        const double up = centers[b + 2];
        const double d1 = std::max(c - lo, 1e-9);
        const double d2 = std::max(up - c, 1e-9);
        double wSum = 0.0;
        double acc = 0.0;
        const std::size_t kStart = static_cast<std::size_t>(std::max(0.0, std::floor(lo / df)));
        const std::size_t kEnd = std::min(nBins - 1, static_cast<std::size_t>(std::ceil(up / df)));
        for (std::size_t k = kStart; k <= kEnd; ++k)
        {
            const double f = static_cast<double>(k) * df;
            const double w = std::max(0.0, std::min((f - lo) / d1, (up - f) / d2));
            if (w > 0.0)
            {
                wSum += w;
                acc += w * pwr[k];
            }
        }
        bands[b] = (wSum > 0.0) ? (acc / wSum) : 0.0;
    }
    return bands;
}

double computeErbLsdDb(const std::array<double, 40>& refBands, const std::array<double, 40>& cmpBands,
                       double floorBelowPeakDb = 60.0) noexcept
{
    double peakRef = 1e-18;
    for (double v : refBands)
    {
        peakRef = std::max(peakRef, v);
    }
    const double floorVal = peakRef * std::pow(10.0, -floorBelowPeakDb / 10.0);
    double sumSq = 0.0;
    for (std::size_t b = 0; b < 40; ++b)
    {
        const double d = 10.0 * std::log10(std::max(refBands[b], floorVal) / std::max(cmpBands[b], floorVal));
        sumSq += d * d;
    }
    return std::sqrt(sumSq / 40.0);
}

std::vector<double> computeRmsEnvelopeDb(const std::vector<double>& x, double sr,
                                         double hopMs = 10.0, double winMs = 25.0)
{
    const std::size_t n = x.size();
    const std::size_t win = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(sr * winMs * 1e-3)));
    const std::size_t hop = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(sr * hopMs * 1e-3)));
    std::vector<double> envDb;
    if (n < win)
    {
        return envDb;
    }
    const double rmsAll = computeRms(x.data(), static_cast<int>(n)) + 1e-12;
    for (std::size_t pos = 0; pos + win <= n; pos += hop)
    {
        double sumSq = 0.0;
        for (std::size_t i = 0; i < win; ++i)
        {
            const double v = x[pos + i] / rmsAll;
            sumSq += v * v;
        }
        const double frRms = std::sqrt(sumSq / static_cast<double>(win));
        envDb.push_back(20.0 * std::log10(std::max(frRms, 1e-6)));
    }
    return envDb;
}

double computeEnvRmseDb(const std::vector<double>& refEnvDb, const std::vector<double>& cmpEnvDb,
                        double floorBelowPeakDb = 40.0) noexcept
{
    const std::size_t m = std::min(refEnvDb.size(), cmpEnvDb.size());
    if (m < 3)
    {
        return 999.0;
    }
    double pk = -1e9;
    for (std::size_t i = 0; i < m; ++i)
    {
        pk = std::max(pk, refEnvDb[i]);
    }
    const double thr = pk - floorBelowPeakDb;
    double sumSq = 0.0;
    std::size_t cnt = 0;
    for (std::size_t i = 0; i < m; ++i)
    {
        if (refEnvDb[i] >= thr)
        {
            const double d = refEnvDb[i] - cmpEnvDb[i];
            sumSq += d * d;
            ++cnt;
        }
    }
    return (cnt >= 3) ? std::sqrt(sumSq / static_cast<double>(cnt)) : 999.0;
}

TEST_CASE("16. V2 Multirate stability (zero NaN/Inf/denormals) across 44.1 / 48 / 88.2 / 96 kHz", "[dsp][v2][multirate]")
{
    auto enableSingleVoice = [](KE310State& st, VoiceId id)
    {
        st.upperTibia16 = st.upperTibia8 = st.upperTibia4 = st.upperTibia2_23 = false;
        st.upperDiapason8 = st.upperString16 = st.upperString8 = st.upperString4 = false;
        st.upperOboe8 = st.upperClarinet8 = false;
        st.lowerTibia8 = st.lowerTibia4 = st.lowerDiapason8 = st.lowerString8 = st.lowerHorn8 = st.lowerString4 = false;
        st.pedalBourdon16 = st.pedalMajorFlute8 = st.pedalStringBass = false;
        switch (id)
        {
            case VoiceId::UpperTibia16:     st.upperTibia16 = true; break;
            case VoiceId::UpperTibia8:      st.upperTibia8 = true; break;
            case VoiceId::UpperTibia4:      st.upperTibia4 = true; break;
            case VoiceId::UpperTibia2_23:   st.upperTibia2_23 = true; break;
            case VoiceId::UpperDiapason8:   st.upperDiapason8 = true; break;
            case VoiceId::UpperString16:    st.upperString16 = true; break;
            case VoiceId::UpperString8:     st.upperString8 = true; break;
            case VoiceId::UpperString4:     st.upperString4 = true; break;
            case VoiceId::UpperOboe8:       st.upperOboe8 = true; break;
            case VoiceId::UpperClarinet8:   st.upperClarinet8 = true; break;
            case VoiceId::LowerTibia8:      st.lowerTibia8 = true; break;
            case VoiceId::LowerTibia4:      st.lowerTibia4 = true; break;
            case VoiceId::LowerDiapason8:   st.lowerDiapason8 = true; break;
            case VoiceId::LowerString8:     st.lowerString8 = true; break;
            case VoiceId::LowerHorn8:       st.lowerHorn8 = true; break;
            case VoiceId::LowerString4:     st.lowerString4 = true; break;
            case VoiceId::PedalBourdon16:   st.pedalBourdon16 = true; break;
            case VoiceId::PedalMajorFlute8: st.pedalMajorFlute8 = true; break;
            case VoiceId::PedalStringBass:  st.pedalStringBass = true; break;
            case VoiceId::Count: break;
        }
    };

    for (std::size_t v = 0; v < kNumVoices; ++v)
    {
        const auto vid = static_cast<VoiceId>(v);
        const Manual man = (v < 10) ? Manual::Upper : ((v < 16) ? Manual::Lower : Manual::Pedal);
        const int midi = (man == Manual::Upper) ? 60 : ((man == Manual::Lower) ? 48 : 36);

        KE310State st;
        enableSingleVoice(st, vid);
        st.totalVolume = 1.0;
        st.lowerVolume = 1.0;
        st.pedalVolume = 1.0;
        st.rawCalibrationGain = true;
        st.freeRunPhase = false;

        const double slStart = (vid == VoiceId::PedalStringBass) ? 0.02 : 0.10;
        const double slEnd = (vid == VoiceId::PedalStringBass) ? 0.22 : 0.30;

        auto renderAtSr = [&](double sr)
        {
            KE310Engine eng;
            eng.prepare(sr);
            eng.applyState(st);
            return renderEvents(eng, {{0.01, true, man, midi}, {0.35, false, man, midi}}, 0.55, sr, 128);
        };

        const auto refOut = renderAtSr(48000.0);
        const std::size_t refS0 = static_cast<std::size_t>(std::llround(slStart * 48000.0));
        const std::size_t refS1 = static_cast<std::size_t>(std::llround(slEnd * 48000.0));
        const auto refErb = computeErbBandPower(refOut.mix.data() + refS0, refS1 - refS0, 48000.0, 20.0, 16000.0);
        const auto refEnvDb = computeRmsEnvelopeDb(refOut.mix, 48000.0, 10.0, 25.0);

        for (double sr : {44100.0, 48000.0, 88200.0, 96000.0})
        {
            const auto out = (sr == 48000.0) ? refOut : renderAtSr(sr);
            int badCount = 0;
            double maxAbs = 0.0;
            for (double x : out.mix)
            {
                if (!std::isfinite(x) || std::fpclassify(x) == FP_SUBNORMAL)
                {
                    ++badCount;
                }
                maxAbs = std::max(maxAbs, std::abs(x));
            }
            const std::size_t s0 = static_cast<std::size_t>(std::llround(slStart * sr));
            const std::size_t s1 = static_cast<std::size_t>(std::llround(slEnd * sr));
            const auto cmpErb = computeErbBandPower(out.mix.data() + s0, s1 - s0, sr, 20.0, 16000.0);
            const auto cmpEnvDb = computeRmsEnvelopeDb(out.mix, sr, 10.0, 25.0);
            const double erbLsdDb = computeErbLsdDb(refErb, cmpErb, 60.0);
            const double envRmseDb = computeEnvRmseDb(refEnvDb, cmpEnvDb, 40.0);
            INFO("VoiceIdx=" << v << " @ " << sr << " Hz bad=" << badCount << " maxAbs=" << maxAbs
                 << " ERB-LSD=" << erbLsdDb << " dB EnvRMSE=" << envRmseDb << " dB");
            REQUIRE(badCount == 0);
            REQUIRE(maxAbs > 1e-3);
            REQUIRE(maxAbs < 4.0);
            REQUIRE(erbLsdDb <= 0.25);
            REQUIRE(envRmseDb <= 0.10);
        }
    }
}

TEST_CASE("17. V2 Pedal Sustain RC+v_th concave decay, String Bass ODE darkening & 16' bleed", "[dsp][v2][pedal]")
{
    constexpr double fs = 48000.0;

    // 1) Pedal Sustain RC+v_th concave decay (tau_late < tau_early in dB)
    PedalSustainEnvV2 sEnv;
    sEnv.reset();
    for (int i = 0; i < 4800; ++i)
    {
        sEnv.step(true, true, 0.5, fs, kPedalSustainV2.tauAttackMs);
    }
    const double v0 = sEnv.currentGain(true);
    REQUIRE(v0 > 0.99);
    std::vector<double> relDb;
    for (int i = 0; i < static_cast<int>(1.0 * fs); ++i)
    {
        relDb.push_back(20.0 * std::log10(std::max(sEnv.step(false, true, 0.5, fs, kPedalSustainV2.tauAttackMs), 1e-9)));
    }
    const double dropEarly = relDb[static_cast<std::size_t>(0.10 * fs)] - relDb[static_cast<std::size_t>(0.30 * fs)];
    const double dropLate = relDb[static_cast<std::size_t>(0.60 * fs)] - relDb[static_cast<std::size_t>(0.80 * fs)];
    REQUIRE(dropLate > dropEarly); // Concave-down in dB due to Vbe cutoff threshold v_th

    // 2) String Bass ODE: harmonic darkening (H3 decays faster than H1) & 16' bleed toggle
    auto renderSb = [&](bool bleedOn)
    {
        KE310Engine eng;
        eng.prepare(fs);
        KE310State st;
        st.upperTibia8 = false;
        st.pedalStringBass = true;
        st.pedalVolume = 1.0;
        st.totalVolume = 1.0;
        st.rawCalibrationGain = true;
        st.freeRunPhase = false;
        st.enableSubOctBleed = bleedOn;
        eng.applyState(st);
        return renderEvents(eng, {{0.0, true, Manual::Pedal, 36}}, 0.90, fs, 128);
    };

    const auto sbWithBleed = renderSb(true);
    const auto sbNoBleed = renderSb(false);
    const double f0 = kTuningParams.pedalDividerClockFpHz / static_cast<double>(kTuningParams.pedalDividersC2ToC3[0]);
    const double h1Early = goertzelDb(sbWithBleed.mix.data() + static_cast<int>(0.05 * fs), static_cast<int>(0.12 * fs), fs, f0);
    const double h3Early = goertzelDb(sbWithBleed.mix.data() + static_cast<int>(0.05 * fs), static_cast<int>(0.12 * fs), fs, 3.0 * f0);
    const double h1Late = goertzelDb(sbWithBleed.mix.data() + static_cast<int>(0.50 * fs), static_cast<int>(0.12 * fs), fs, f0);
    const double h3Late = goertzelDb(sbWithBleed.mix.data() + static_cast<int>(0.50 * fs), static_cast<int>(0.12 * fs), fs, 3.0 * f0);
    REQUIRE((h1Late - h3Late) > (h1Early - h3Early) + 2.0);

    double bleedDiff = 0.0;
    for (std::size_t i = 0; i < sbWithBleed.mix.size(); ++i)
    {
        bleedDiff = std::max(bleedDiff, std::abs(sbWithBleed.mix[i] - sbNoBleed.mix[i]));
    }
    REQUIRE(bleedDiff > 1e-4);

    // 3) Clickless String Bass legato low-note takeover, legato release return, and rapid tail re-strike
    for (bool sustOn : {false, true})
    {
        KE310Engine eng;
        eng.prepare(fs);
        KE310State st;
        st.upperTibia8 = false;
        st.pedalStringBass = true;
        st.pedalSustain = sustOn;
        st.pedalSustainTime = 0.50;
        st.pedalVolume = 1.0;
        st.totalVolume = 0.85;
        st.freeRunPhase = true;
        eng.applyState(st);

        const std::vector<TimedEvent> evs = {
            {0.05, true, Manual::Pedal, 40},  // E2
            {0.20, true, Manual::Pedal, 36},  // legato low-note takeover -> C2
            {0.35, false, Manual::Pedal, 36}, // legato release return -> E2
            {0.45, false, Manual::Pedal, 40}, // release into tail
            {0.48, true, Manual::Pedal, 38},  // rapid re-strike D2 during active tail
            {0.65, false, Manual::Pedal, 38},
        };
        const auto res = renderEvents(eng, evs, 0.80, fs, 128);
        for (double tCheck : {0.20, 0.35, 0.48})
        {
            const std::size_t idx = static_cast<std::size_t>(std::llround(tCheck * fs));
            double maxDy = 0.0;
            for (std::size_t k = idx - 5; k < idx + 20; ++k)
            {
                maxDy = std::max(maxDy, std::abs(res.mix[k + 1] - res.mix[k]));
            }
            INFO("String Bass sustain=" << sustOn << " @t=" << tCheck << "s max|dy|=" << maxDy);
            REQUIRE(maxDy < 0.005);
        }
        // Verify rapid re-strike still re-attacks strongly above decayed tail
        const double preRms = computeRms(res.mix.data() + static_cast<int>(0.460 * fs), static_cast<int>(0.020 * fs));
        const double postRms = computeRms(res.mix.data() + static_cast<int>(0.485 * fs), static_cast<int>(0.060 * fs));
        REQUIRE(postRms > preRms * 1.3);
    }
}

TEST_CASE("18. V2 Idle TOS clock leakage is opt-in and silent by default (exp53)", "[dsp][v2][leakage]")
{
    static_assert(kIdleLeakUpperRotor.defaultActive == false);
    static_assert(kIdleLeakUpperStationary.defaultActive == false);
    static_assert(kIdleLeakLowerRotor.defaultActive == false);
    static_assert(kIdleLeakLowerStationary.defaultActive == false);
    static_assert(kIdleLeakPedalLineout.defaultActive == false);

    KE310State defSt;
    REQUIRE_FALSE(defSt.enableIdleTosLeakage);

    KE310Engine eng;
    eng.prepare(48000.0);
    eng.applyState(defSt);
    std::vector<double> mix(4096), r(4096), s(4096);
    eng.processBlock(4096, mix.data(), r.data(), s.data());
    REQUIRE(computeRms(mix.data(), 4096) < 1e-11);

    defSt.enableIdleTosLeakage = true;
    eng.applyState(defSt);
    eng.processBlock(4096, mix.data(), r.data(), s.data());
    const double leakRms = computeRms(mix.data(), 4096);
    const double leakDb = 20.0 * std::log10(leakRms);
    REQUIRE(leakDb > -120.0);
    REQUIRE(leakDb < -70.0);
}

TEST_CASE("19. V2 Preset knob ranges match exp58, exp59, and exp60", "[dsp][v2][knobs]")
{
    // exp58: Repeat Speed linear Hz taper 3.591 .. 10.149 Hz
    REQUIRE(KE310Engine::repeatHzForParam(0.0) == Catch::Approx(3.591).margin(1e-3));
    REQUIRE(KE310Engine::repeatHzForParam(0.5) == Catch::Approx(6.870).margin(1e-3));
    REQUIRE(KE310Engine::repeatHzForParam(1.0) == Catch::Approx(10.149).margin(1e-3));

    // exp59: Preset Volume -7.28 .. 0.0 dB trim (gMin = 0.43276)
    REQUIRE(KE310Engine::presetVolumeGainForParam(0.0) == Catch::Approx(0.43276).margin(1e-4));
    REQUIRE(KE310Engine::presetVolumeGainForParam(1.0) == Catch::Approx(1.0).margin(1e-6));

    // exp60: Percus Decay power-law A-taper 52.46 .. 239.46 ms (mid 88.27 ms)
    REQUIRE(KE310Engine::percusDecayTauForParam(0.0) * 1000.0 == Catch::Approx(52.46).margin(0.05));
    REQUIRE(KE310Engine::percusDecayTauForParam(0.5) * 1000.0 == Catch::Approx(88.27).margin(0.05));
    REQUIRE(KE310Engine::percusDecayTauForParam(1.0) * 1000.0 == Catch::Approx(239.46).margin(0.05));
}

TEST_CASE("20. Hardware Lower/Pedal Volume non-mute floor & Pedal String Bass runtime trim (exp66)", "[dsp][v2][volume]")
{
    constexpr double fs = 48000.0;

    // 1) LowerTibia8 at lowerVolume = 0.0 vs 1.0 matches hardware non-mute floor (~-28.2 dB)
    auto renderLower = [&](double lv)
    {
        KE310Engine eng;
        eng.prepare(fs);
        KE310State st;
        st.upperTibia8 = false;
        st.lowerTibia8 = true;
        st.lowerVolume = lv;
        st.totalVolume = 1.0;
        st.freeRunPhase = false;
        eng.applyState(st);
        return renderEvents(eng, {{0.0, true, Manual::Lower, 57}}, 0.30, fs, 128);
    };
    const auto lo0 = renderLower(0.0);
    const auto lo1 = renderLower(1.0);
    const double lo0Rms = computeRms(lo0.mix.data() + static_cast<int>(0.10 * fs), static_cast<int>(0.15 * fs));
    const double lo1Rms = computeRms(lo1.mix.data() + static_cast<int>(0.10 * fs), static_cast<int>(0.15 * fs));
    REQUIRE(lo0Rms > 1e-4); // Non-mute at 0.0
    const double loDiffDb = 20.0 * std::log10(lo0Rms / lo1Rms);
    const double loExpDb = 20.0 * std::log10(kVolumeBalanceParams.lowerVolGMin);
    REQUIRE(loDiffDb == Catch::Approx(loExpDb).margin(0.05));

    // 2) PedalMajorFlute8 at pedalVolume = 0.0 vs 1.0 matches hardware -7.00 dB non-mute floor
    auto renderPedal = [&](double pv)
    {
        KE310Engine eng;
        eng.prepare(fs);
        KE310State st;
        st.upperTibia8 = false;
        st.pedalMajorFlute8 = true;
        st.pedalVolume = pv;
        st.totalVolume = 1.0;
        st.freeRunPhase = false;
        eng.applyState(st);
        return renderEvents(eng, {{0.0, true, Manual::Pedal, 48}}, 0.30, fs, 128);
    };
    const auto p0 = renderPedal(0.0);
    const auto p1 = renderPedal(1.0);
    const double p0Rms = computeRms(p0.mix.data() + static_cast<int>(0.10 * fs), static_cast<int>(0.15 * fs));
    const double p1Rms = computeRms(p1.mix.data() + static_cast<int>(0.10 * fs), static_cast<int>(0.15 * fs));
    REQUIRE(p0Rms > 1e-3); // Non-mute at 0.0
    const double pDiffDb = 20.0 * std::log10(p0Rms / p1Rms);
    const double pExpDb = 20.0 * std::log10(kVolumeBalanceParams.pedalVolGMin);
    REQUIRE(pDiffDb == Catch::Approx(pExpDb).margin(0.05));
    REQUIRE(pDiffDb == Catch::Approx(-7.00).margin(0.10));

    // 3) PedalStringBass runtime trim applies ONLY when rawCalibrationGain == false
    auto renderSbMode = [&](bool rawCal)
    {
        KE310Engine eng;
        eng.prepare(fs);
        KE310State st;
        st.upperTibia8 = false;
        st.pedalStringBass = true;
        st.pedalVolume = 1.0;
        st.totalVolume = 1.0;
        st.rawCalibrationGain = rawCal;
        st.freeRunPhase = false;
        eng.applyState(st);
        return renderEvents(eng, {{0.0, true, Manual::Pedal, 36}}, 0.30, fs, 128);
    };
    const auto sbRuntime = renderSbMode(false);
    const auto sbCal = renderSbMode(true);
    const double sbRunRms = computeRms(sbRuntime.mix.data() + static_cast<int>(0.02 * fs), static_cast<int>(0.20 * fs));
    const double sbCalRms = computeRms(sbCal.mix.data() + static_cast<int>(0.02 * fs), static_cast<int>(0.20 * fs));
    const double sbRatioDb = 20.0 * std::log10(sbRunRms / sbCalRms);
    const double sbExpectedDb = 20.0 * std::log10(0.5 * kVolumeBalanceParams.pedalStringBassRuntimeTrimLin);
    REQUIRE(sbRatioDb == Catch::Approx(sbExpectedDb).margin(0.05));
}

TEST_CASE("21. Clickless Upper/Lower/Pedal re-strike keying transients (exp67)", "[dsp][v2][transients]")
{
    constexpr double fs = 48000.0;
    auto db = [](double v) noexcept { return 20.0 * std::log10(std::max(v, 1e-12)); };
    auto maxAbsRange = [](const std::vector<double>& a, const std::vector<double>& b, double t0, double t1) noexcept
    {
        const std::size_t i0 = static_cast<std::size_t>(std::max(0.0, t0 * fs));
        const std::size_t i1 = std::min(a.size(), static_cast<std::size_t>(t1 * fs));
        double mx = 0.0;
        for (std::size_t i = i0; i < i1; ++i)
        {
            mx = std::max(mx, std::abs(a[i] - b[i]));
        }
        return mx;
    };

    struct CaseSpec
    {
        const char* name;
        bool isOboe;
        bool isDiap;
        bool isStr4;
        bool isTib8;
    };
    const std::array<CaseSpec, 4> cases = {{
        {"UpperOboe8", true, false, false, false},
        {"UpperDiapason8", false, true, false, false},
        {"UpperString4", false, false, true, false},
        {"UpperTibia8", false, false, false, true},
    }};

    for (const auto& c : cases)
    {
        for (int midi : {60, 72})
        {
            for (double gapS : {0.015, 0.050, 0.060})
            {
                const bool sustOn = (gapS == 0.060);
                const double t2 = 0.12 + gapS;
                const double dur = t2 + 0.16;
                const std::vector<TimedEvent> evs = {
                    {0.02, true, Manual::Upper, midi},
                    {0.12, false, Manual::Upper, midi},
                    {t2, true, Manual::Upper, midi},
                    {t2 + 0.12, false, Manual::Upper, midi},
                };

                auto render = [&](bool ktOn)
                {
                    KE310Engine eng;
                    eng.prepare(fs);
                    KE310State st;
                    st.upperTibia8 = c.isTib8;
                    st.upperOboe8 = c.isOboe;
                    st.upperDiapason8 = c.isDiap;
                    st.upperString4 = c.isStr4;
                    st.upperSustain = sustOn;
                    st.upperSustainTime = 0.50;
                    st.enableKeyingTransients = ktOn;
                    st.freeRunPhase = false;
                    st.totalVolume = 0.85;
                    eng.applyState(st);
                    return renderEvents(eng, evs, dur, fs, 128);
                };

                const auto yOn = render(true);
                const auto yOff = render(false);
                double stPk = 0.0;
                for (std::size_t i = static_cast<std::size_t>(0.06 * fs); i < static_cast<std::size_t>(0.11 * fs); ++i)
                {
                    stPk = std::max(stPk, std::abs(yOff.mix[i]));
                }
                const double firstKtDb = db(maxAbsRange(yOn.mix, yOff.mix, 0.019, 0.055) / std::max(stPk, 1e-12));
                const double restrikeKtDb = db(maxAbsRange(yOn.mix, yOff.mix, t2 - 0.001, t2 + 0.030) / std::max(stPk, 1e-12));

                INFO(c.name << " midi=" << midi << " gap=" << gapS << " sust=" << sustOn
                            << " first=" << firstKtDb << " dB restrike=" << restrikeKtDb << " dB");
                REQUIRE(restrikeKtDb <= firstKtDb + 1.0);
                if (c.isOboe)
                {
                    REQUIRE(restrikeKtDb < -30.0);
                }
            }
        }
    }
}

TEST_CASE("22. Bandlimited wavetable accuracy & dense glissando realtime budget (exp68)", "[dsp][v2][perf]")
{
    constexpr double fs = 48000.0;

    // 1) Radix-2 IFFT 2048-point cubic Hermite wavetable matches evalChebyshev across pitches & skew
    const double wSym[2] = {1.0, 0.70292};
    std::array<double, BandlimitedStaircaseTable::kWaveTableSize> fftRe{};
    std::array<double, BandlimitedStaircaseTable::kWaveTableSize> fftIm{};
    std::vector<float> wt(BandlimitedStaircaseTable::kWaveTableStride);
    BandlimitedStaircaseTable tbl;

    for (double skewUs : {0.0, 7.91})
    {
        for (double f0 : {65.406, 261.626, 1046.502, 4186.009})
        {
            tbl.prepare(f0, wSym, 2, 0.0, skewUs, fs, 19000.0);
            tbl.fillWavetable(wt.data(), fftRe, fftIm);

            // Exact integer grid-point parity (verifies radix-2 IFFT sign & phase)
            double maxGridErr = 0.0;
            for (std::size_t j = 0; j < BandlimitedStaircaseTable::kWaveTableSize; ++j)
            {
                const double ph = static_cast<double>(j) / static_cast<double>(BandlimitedStaircaseTable::kWaveTableSize);
                const double ref = tbl.evalChebyshev(2.0 * std::numbers::pi * ph);
                const double got = static_cast<double>(wt[j + 1]);
                maxGridErr = std::max(maxGridErr, std::abs(got - ref));
            }
            INFO("grid f0=" << f0 << " skewUs=" << skewUs << " maxGridErr=" << maxGridErr);
            REQUIRE(maxGridErr <= 1e-6);

            // Arbitrary non-grid cubic Hermite accuracy
            double errSq = 0.0;
            double refSq = 0.0;
            for (int i = 0; i < 4096; ++i)
            {
                const double ph = wrap01(static_cast<double>(i) * 0.371234567);
                const double ref = tbl.evalChebyshev(2.0 * std::numbers::pi * ph);
                const double got = BandlimitedStaircaseTable::evalWavetableCubic(wt.data(), ph);
                const double d = got - ref;
                errSq += d * d;
                refSq += ref * ref;
            }
            const double nrms = std::sqrt(errSq / std::max(refSq, 1e-24));
            const double thr = (f0 < 150.0) ? 2.0e-4 : 3.2e-5; // SNR >= 74 dB @ C2 (maxH=256), >= 90 dB @ >= C4
            INFO("f0=" << f0 << " skewUs=" << skewUs << " nRMS=" << nrms << " thr=" << thr);
            REQUIRE(nrms <= thr);
        }
    }

    // 2) User's exact 8-tab OBOE 8 / STRING 4 dense palm glissando + RH 4-note chord stays far under buffer budget
    for (bool useString4 : {false, true})
    {
        KE310Engine eng;
        eng.prepare(fs);
        KE310State st;
        st.upperTibia16 = true;
        st.upperTibia8 = true;
        st.upperTibia4 = true;
        st.upperTibia2_23 = true;
        st.upperString16 = true;
        st.upperString8 = true;
        st.upperDiapason8 = true;
        st.upperOboe8 = !useString4;
        st.upperString4 = useString4;
        st.freeRunPhase = true;
        eng.applyState(st);

        std::vector<TimedEvent> evs = {
            {0.0, true, Manual::Upper, 84},
            {0.0, true, Manual::Upper, 88},
            {0.0, true, Manual::Upper, 91},
            {0.0, true, Manual::Upper, 95},
        };
        double t = 0.02;
        std::vector<int> sweep;
        for (int m = 48; m <= 79; ++m) sweep.push_back(m);
        for (int m = 79; m >= 48; --m) sweep.push_back(m);
        for (std::size_t i = 0; i + 2 < sweep.size(); ++i)
        {
            for (int k = 0; k < 3; ++k)
            {
                evs.push_back({t, true, Manual::Upper, sweep[i + static_cast<std::size_t>(k)]});
                evs.push_back({t + 0.045, false, Manual::Upper, sweep[i + static_cast<std::size_t>(k)]});
            }
            t += 0.025;
        }
        std::stable_sort(evs.begin(), evs.end(),
                         [](const TimedEvent& a, const TimedEvent& b) { return a.timeS < b.timeS; });

        const double dur = t + 0.10;
        const int totalSamples = static_cast<int>(std::llround(dur * fs));
        constexpr int kBlk = 128;
        std::vector<double> mix(kBlk), r(kBlk), s(kBlk);
        for (int w = 0; w < 16; ++w)
        {
            eng.processBlock(kBlk, mix.data(), r.data(), s.data());
        }

        const double budgetMs = (static_cast<double>(kBlk) / fs) * 1000.0;
        const bool onCi = isCiEnvironment();
        const double maxRtf = onCi ? 0.60 : 0.35;
        const double maxP95Ms = budgetMs;
        const double maxP99Ms = onCi ? (1.5 * budgetMs) : budgetMs;
        const int maxTrials = kStrictPerfChecks ? 3 : 1;

        double bestRtf = 1e9;
        double bestP95Ms = 1e9;
        double bestP99Ms = 1e9;
        bool outputsFinite = true;

        std::vector<double> blkMs;
        blkMs.reserve(static_cast<std::size_t>(totalSamples / kBlk + 4));

        for (int trial = 0; trial < maxTrials; ++trial)
        {
            eng.reset();
            eng.applyState(st);
            blkMs.clear();
            std::size_t evIdx = 0;
            int pos = 0;
            double wallMs = 0.0;
            while (pos < totalSamples)
            {
                const auto t0 = std::chrono::steady_clock::now();
                const double tCur = static_cast<double>(pos) / fs;
                while (evIdx < evs.size() && evs[evIdx].timeS <= tCur + 1e-9)
                {
                    const auto& e = evs[evIdx++];
                    if (e.isOn) eng.noteOn(e.manual, e.midi);
                    else eng.noteOff(e.manual, e.midi);
                }
                const int n = std::min(kBlk, totalSamples - pos);
                eng.processBlock(n, mix.data(), r.data(), s.data());
                const double dtMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                wallMs += dtMs;
                for (int i = 0; i < n; ++i)
                {
                    const auto si = static_cast<std::size_t>(i);
                    if (!std::isfinite(mix[si]) || !std::isfinite(r[si]) || !std::isfinite(s[si]))
                    {
                        outputsFinite = false;
                    }
                }
                if (n == kBlk)
                {
                    blkMs.push_back(dtMs);
                }
                pos += n;
            }
            std::sort(blkMs.begin(), blkMs.end());
            const std::size_t p95Idx = std::min(blkMs.size() - 1,
                static_cast<std::size_t>(std::floor(0.95 * static_cast<double>(blkMs.size() - 1))));
            const std::size_t p99Idx = std::min(blkMs.size() - 1,
                static_cast<std::size_t>(std::floor(0.99 * static_cast<double>(blkMs.size() - 1))));
            const double p95BlkMs = blkMs[p95Idx];
            const double p99BlkMs = blkMs[p99Idx];
            const double rtf = (wallMs * 1e-3) / dur;

            if (p99BlkMs < bestP99Ms)
            {
                bestP99Ms = p99BlkMs;
            }
            if (p95BlkMs < bestP95Ms)
            {
                bestP95Ms = p95BlkMs;
            }
            if (rtf < bestRtf)
            {
                bestRtf = rtf;
            }
            if (rtf < maxRtf && p95BlkMs < maxP95Ms && p99BlkMs < maxP99Ms)
            {
                break;
            }
        }

        REQUIRE(outputsFinite);
        if constexpr (kStrictPerfChecks)
        {
            INFO("useString4=" << useString4 << " CI=" << (onCi ? 1 : 0)
                 << " bestRTF=" << bestRtf << " bestP95Ms=" << bestP95Ms
                 << " bestP99Ms=" << bestP99Ms << " budget=" << budgetMs);
            REQUIRE(bestRtf < maxRtf);
            REQUIRE(bestP95Ms < maxP95Ms);
            REQUIRE(bestP99Ms < maxP99Ms);
        }
        else
        {
            std::printf("[PERF][skipped strict threshold: sanitizer/debug build] useString4=%d RTF=%.4f p95=%.4fms p99=%.4fms (budget=%.4fms)\n",
                        useString4 ? 1 : 0, bestRtf, bestP95Ms, bestP99Ms, budgetMs);
        }
    }
}

TEST_CASE("20. Pedal vibrato independence and MF8+SB shared divider phase lock (exp71/exp75/exp80)", "[dsp][pedal][phase]")
{
    constexpr double fs = 48000.0;

    // 1) Independent ~66.15 kHz Pedal clock is unaffected by main-TOS (OSC-07) VIBRATO ON / FAST
    {
        auto renderPedal = [&](bool vibOn, bool vibFast)
        {
            KE310Engine eng;
            eng.prepare(fs);
            KE310State st;
            st.upperTibia8 = false;
            st.pedalBourdon16 = true;
            st.pedalMajorFlute8 = true;
            st.pedalStringBass = true;
            st.pedalVolume = 1.0;
            st.totalVolume = 1.0;
            st.rawCalibrationGain = true;
            st.vibrato = vibOn;
            st.vibratoFast = vibFast;
            eng.applyState(st);
            return renderEvents(eng, {{0.02, true, Manual::Pedal, 36}, {0.80, false, Manual::Pedal, 36}}, 1.0, fs, 128);
        };
        const auto pOff = renderPedal(false, false);
        const auto pOn = renderPedal(true, false);
        const auto pFast = renderPedal(true, true);

        // Step standalone VibratoLFO to confirm the ONLY difference on Pedal is the
        // pre-existing global statSub_ OSC-07 AM ripple (vibAm_), with ZERO pitch/phase modulation.
        const std::size_t nTot = pOff.mix.size();
        std::vector<double> pitchDummy(nTot), amOn(nTot), amFast(nTot);
        VibratoLFO lfoOn, lfoFast;
        lfoOn.prepare(fs);
        lfoFast.prepare(fs);
        for (std::size_t pos = 0; pos < nTot; pos += 128)
        {
            const int blk = static_cast<int>(std::min<std::size_t>(128, nTot - pos));
            lfoOn.processBlock(blk, true, false, false, true, pitchDummy.data() + pos, amOn.data() + pos);
            lfoFast.processBlock(blk, true, true, false, true, pitchDummy.data() + pos, amFast.data() + pos);
        }

        double maxResidualOn = 0.0;
        double maxResidualFast = 0.0;
        double maxAmDiffOn = 0.0;
        for (std::size_t i = 0; i < nTot; ++i)
        {
            maxAmDiffOn = std::max(maxAmDiffOn, std::abs(pOn.mix[i] - pOff.mix[i]));
            maxResidualOn = std::max(maxResidualOn, std::abs(pOn.mix[i] - pOff.mix[i] * amOn[i]));
            maxResidualFast = std::max(maxResidualFast, std::abs(pFast.mix[i] - pOff.mix[i] * amFast[i]));
        }
        INFO("maxAmDiffOn=" << maxAmDiffOn << " maxResidualOn=" << maxResidualOn << " maxResidualFast=" << maxResidualFast);
        REQUIRE(maxResidualOn < 1e-12);
        REQUIRE(maxResidualFast < 1e-12);
    }

    // 2) 20 repeated C3 and C2 hits with MAJOR FLUTE 8' + STRING BASS stay strictly phase-locked (zero slip)
    for (int midi : {36, 48})
    {
        std::vector<TimedEvent> evs;
        for (int i = 0; i < 20; ++i)
        {
            const double tOn = 0.05 + static_cast<double>(i) * 0.50;
            evs.push_back({tOn, true, Manual::Pedal, midi});
            evs.push_back({tOn + 0.35, false, Manual::Pedal, midi});
        }

        KE310Engine eMf, eBoth;
        eMf.prepare(fs);
        eBoth.prepare(fs);
        KE310State st;
        st.upperTibia8 = false;
        st.pedalMajorFlute8 = true;
        st.pedalVolume = 1.0;
        st.totalVolume = 1.0;
        st.rawCalibrationGain = true;
        st.freeRunPhase = false;
        eMf.applyState(st);
        st.pedalStringBass = true;
        eBoth.applyState(st);

        const auto mfOut = renderEvents(eMf, evs, 10.5, fs, 128);
        const auto boOut = renderEvents(eBoth, evs, 10.5, fs, 128);

        const double f0 = eMf.pedalVco().noteFreq(midi, 0);
        const int nCyc = (midi == 48) ? 20 : 10;
        const int len = static_cast<int>(std::llround(static_cast<double>(nCyc) * fs / f0));
        double minDsum = 1e9;
        double maxDsum = -1e9;
        for (int i = 0; i < 20; ++i)
        {
            const int a = static_cast<int>(std::llround((0.05 + static_cast<double>(i) * 0.50 + 0.05) * fs));
            const double rMf = std::max(computeRms(mfOut.mix.data() + a, len), 1e-12);
            const double rBo = std::max(computeRms(boOut.mix.data() + a, len), 1e-12);
            const double dSumDb = 20.0 * std::log10(rBo / rMf);
            minDsum = std::min(minDsum, dSumDb);
            maxDsum = std::max(maxDsum, dSumDb);
        }
        const double ppDb = maxDsum - minDsum;
        INFO("midi=" << midi << " dSum=[" << minDsum << ", " << maxDsum << "] pp=" << ppDb << " dB");
        REQUIRE(minDsum > 0.0);
        REQUIRE(ppDb < 0.30);
    }
}

TEST_CASE("21. Pedal shared deterministic RC bus switch step (exp81/exp82)", "[dsp][pedal][onset]")
{
    constexpr double fs = 48000.0;

    // 1) Standalone determinism, ON-only response, multirate stability, and natural HF rolloff
    for (double sr : {44100.0, 48000.0, 88200.0, 96000.0})
    {
        PedalBusSwitchStepV2 stepA, stepB;
        stepA.prepare(kPedalBusSwitchStepV2, sr);
        stepB.prepare(kPedalBusSwitchStepV2, sr);
        const int nSamp = static_cast<int>(std::llround(0.10 * sr));
        const int iOn = static_cast<int>(std::llround(0.01 * sr));
        double maxDiff = 0.0;
        double peak = 0.0;
        double tailAbs = 0.0;
        double endDc = 0.0;
        for (int i = 0; i < nSamp; ++i)
        {
            if (i == iOn)
            {
                stepA.triggerOn();
                stepB.triggerOn();
            }
            const double ya = stepA.processSample();
            const double yb = stepB.processSample();
            REQUIRE(std::isfinite(ya));
            maxDiff = std::max(maxDiff, std::abs(ya - yb));
            peak = std::max(peak, std::abs(ya));
            if (i == nSamp - 1)
            {
                endDc = std::abs(ya);
            }
            if (i >= nSamp - 64)
            {
                tailAbs = std::max(tailAbs, std::abs(ya));
            }
        }
        REQUIRE(maxDiff == 0.0);
        REQUIRE(peak > 0.004);
        REQUIRE(peak < 0.008);
        REQUIRE(endDc < 0.0005);
        REQUIRE(tailAbs < 0.0006);
    }

    // Check HF rolloff: 6-14 kHz energy of the step edge is strictly below 1.5-4 kHz by > 6 dB
    {
        PedalBusSwitchStepV2 step;
        step.prepare(kPedalBusSwitchStepV2, fs);
        constexpr int nF = 2048;
        std::vector<double> sig(nF, 0.0);
        step.triggerOn();
        for (int i = 0; i < nF; ++i)
        {
            sig[static_cast<std::size_t>(i)] = step.processSample();
        }
        auto dftBandPow = [&](double fLo, double fHi) -> double
        {
            double p = 0.0;
            int cnt = 0;
            const int k0 = static_cast<int>(std::ceil(fLo * nF / fs));
            const int k1 = static_cast<int>(std::floor(fHi * nF / fs));
            for (int k = k0; k <= k1; ++k)
            {
                double re = 0.0;
                double im = 0.0;
                const double w = 2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(nF);
                for (int n = 0; n < nF; ++n)
                {
                    const double x = sig[static_cast<std::size_t>(n)];
                    re += x * std::cos(w * n);
                    im -= x * std::sin(w * n);
                }
                p += re * re + im * im;
                ++cnt;
            }
            return p / static_cast<double>(std::max(1, cnt));
        };
        const double pMid = dftBandPow(1500.0, 4000.0);
        const double pHi = dftBandPow(6000.0, 14000.0);
        const double dropDb = 10.0 * std::log10(pMid / std::max(pHi, 1e-24));
        INFO("PedalBusSwitchStepV2 1.5-4k vs 6-14k drop = " << dropDb << " dB");
        REQUIRE(dropDb > 6.0);
    }

    // 2) Shared-bus 1x invariance: (B16 + MF8) == B16_solo + MF8_solo - 1x standalone bus step
    auto renderPedalCfg = [&](bool b16, bool mf8, bool sb, bool keying)
    {
        KE310Engine eng;
        eng.prepare(fs);
        KE310State st;
        st.upperTibia8 = false;
        st.pedalBourdon16 = b16;
        st.pedalMajorFlute8 = mf8;
        st.pedalStringBass = sb;
        st.pedalVolume = 1.0;
        st.totalVolume = 1.0;
        st.rawCalibrationGain = true;
        st.enableKeyingTransients = keying;
        st.freeRunPhase = false;
        eng.applyState(st);
        return renderEvents(eng, {{0.02, true, Manual::Pedal, 36}, {0.40, false, Manual::Pedal, 36}}, 0.55, fs, 128);
    };

    const auto outNone = renderPedalCfg(false, false, false, true);
    double maxNone = 0.0;
    for (double s : outNone.mix)
    {
        maxNone = std::max(maxNone, std::abs(s));
    }
    REQUIRE(maxNone == 0.0);

    const auto outB = renderPedalCfg(true, false, false, true);
    const auto outF = renderPedalCfg(false, true, false, true);
    const auto outBF = renderPedalCfg(true, true, false, true);

    PedalBusSwitchStepV2 refStep;
    refStep.prepare(kPedalBusSwitchStepV2, fs);
    const int sOn = static_cast<int>(std::llround(0.02 * fs));
    double maxInvErr = 0.0;
    for (int i = 0; i < static_cast<int>(outB.mix.size()); ++i)
    {
        if (i == sOn)
        {
            refStep.triggerOn();
        }
        const double expectedStep = refStep.processSample();
        const double diff = (outB.mix[static_cast<std::size_t>(i)] + outF.mix[static_cast<std::size_t>(i)]
                             - outBF.mix[static_cast<std::size_t>(i)])
                            - expectedStep;
        maxInvErr = std::max(maxInvErr, std::abs(diff));
    }
    INFO("Shared-bus 1x invariance max|err| = " << maxInvErr);
    REQUIRE(maxInvErr < 1e-12);
}

