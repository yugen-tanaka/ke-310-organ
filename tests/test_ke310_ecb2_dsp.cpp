// Catch2 unit tests for pure C++20 Electro Chord Bass II (ECB2) DSP (KE-310 Manual P.11 compliant).
#include <catch2/catch_test_macros.hpp>

#include "dsp/ElectroChordEngine.hpp"
#include "dsp/KE310Engine.hpp"
#include "dsp/rhythmbox/RhythmboxEngine.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace
{

using namespace ke310::dsp;
using ke310::rhythmbox::ClockMode;
using ke310::rhythmbox::HostTransportInfo;
using ke310::rhythmbox::RhythmboxEngine;
using ke310::rhythmbox::RhythmboxState;

double computeRms(const std::vector<double>& x) noexcept
{
    if (x.empty())
    {
        return 0.0;
    }
    double sumSq = 0.0;
    for (double s : x)
    {
        sumSq += s * s;
    }
    return std::sqrt(sumSq / static_cast<double>(x.size()));
}

double computeMaxAbs(const std::vector<double>& x) noexcept
{
    double m = 0.0;
    for (double s : x)
    {
        m = std::max(m, std::abs(s));
    }
    return m;
}

bool allFinite(const std::vector<double>& x) noexcept
{
    for (double s : x)
    {
        if (!std::isfinite(s))
        {
            return false;
        }
    }
    return true;
}

double maxAbsDiff(const std::vector<double>& a, const std::vector<double>& b) noexcept
{
    const std::size_t n = std::min(a.size(), b.size());
    double m = 0.0;
    for (std::size_t i = 0; i < n; ++i)
    {
        m = std::max(m, std::abs(a[i] - b[i]));
    }
    return m;
}

void setChordVoice(ElectroChordState& st, bool piano, bool banjo) noexcept
{
    st.chordPiano = piano;
    st.chordBanjo = banjo;
}

void setBassMode(ElectroChordState& st, bool b15, bool bPat) noexcept
{
    st.bass15 = b15;
    st.bassPattern = bPat;
}

std::vector<double> renderEcbWithBlockSize(double fs,
                                           double durSec,
                                           int blockSize,
                                           ClockMode clockMode,
                                           std::size_t patIdx,
                                           bool piano,
                                           bool banjo,
                                           bool b15,
                                           bool bPat,
                                           EcbChordMode chordMode = EcbChordMode::AutoRhythm)
{
    ElectroChordEngine eng;
    eng.prepare(fs);
    ElectroChordState st;
    st.enabled = true;
    st.keyingMode = EcbKeyingMode::SingleFinger;
    st.chordMode = chordMode;
    setChordVoice(st, piano, banjo);
    setBassMode(st, b15, bPat);
    st.enableBassMajorFlute8 = true;
    st.patternIndex = patIdx;
    st.clockMode = clockMode;
    st.bpm = 112.5;
    st.clockRunning = true;
    eng.applyState(st);
    eng.noteOnLower(36); // C2 major

    const std::size_t total = static_cast<std::size_t>(std::llround(durSec * fs));
    std::vector<double> chord(total, 0.0);
    std::vector<double> bassBuf(total, 0.0);
    std::vector<double> mix(total, 0.0);

    const double beatsPerSample = st.bpm / (60.0 * fs);
    std::size_t pos = 0;
    while (pos < total)
    {
        const int blk = static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(blockSize), total - pos));
        HostTransportInfo host{};
        host.hasTransport = (clockMode == ClockMode::HostSync);
        host.isPlaying = (clockMode == ClockMode::HostSync);
        host.hasBpm = (clockMode != ClockMode::Internal);
        host.bpm = st.bpm;
        host.hasPpqPosition = (clockMode == ClockMode::HostSync);
        host.ppqPosition = static_cast<double>(pos) * beatsPerSample;
        eng.processBlock(blk, chord.data() + pos, bassBuf.data() + pos, host);
        pos += static_cast<std::size_t>(blk);
    }
    for (std::size_t i = 0; i < total; ++i)
    {
        mix[i] = chord[i] + bassBuf[i];
    }
    return mix;
}

} // namespace

TEST_CASE("ECB2 multirate stability across 44.1 / 48 / 88.2 / 96 kHz (all 3 Pedal timbres)", "[ecb2][multirate]")
{
    constexpr std::array<double, 4> kRates = {44100.0, 48000.0, 88200.0, 96000.0};
    std::vector<double> rmsByRate;

    for (double fs : kRates)
    {
        ElectroChordEngine eng;
        eng.prepare(fs);
        REQUIRE(eng.maxPoleRadius() < 0.9999);

        ElectroChordState st;
        st.enabled = true;
        setChordVoice(st, true, true);
        setBassMode(st, false, true);
        st.enableBassBourdon16 = true;
        st.enableBassMajorFlute8 = true;
        st.enableBassStringBass = true;
        st.patternIndex = 4; // ROCK_1
        st.bpm = 106.8;
        st.clockRunning = true;
        eng.applyState(st);
        eng.noteOnLower(36); // C2 major

        const std::size_t n = static_cast<std::size_t>(std::llround(2.0 * fs));
        std::vector<double> chord(n, 0.0);
        std::vector<double> bassBuf(n, 0.0);
        std::vector<double> mix(n, 0.0);
        std::size_t pos = 0;
        while (pos < n)
        {
            const int blk = static_cast<int>(std::min<std::size_t>(128u, n - pos));
            eng.processBlock(blk, chord.data() + pos, bassBuf.data() + pos);
            pos += static_cast<std::size_t>(blk);
        }
        for (std::size_t i = 0; i < n; ++i)
        {
            mix[i] = chord[i] + bassBuf[i];
        }
        REQUIRE(allFinite(chord));
        REQUIRE(allFinite(bassBuf));
        REQUIRE(computeMaxAbs(mix) < 3.0);
        const double rms = computeRms(mix);
        REQUIRE(rms > 0.01);
        rmsByRate.push_back(rms);
    }

    const double refRms = rmsByRate[1]; // 48 kHz
    for (double r : rmsByRate)
    {
        const double diffDb = std::abs(20.0 * std::log10(r / refRms));
        REQUIRE(diffDb < 0.15);
    }
}

TEST_CASE("ECB2 block-size independence across Internal, TempoSync, and HostSync", "[ecb2][blocksize]")
{
    constexpr std::array<int, 9> kBlockSizes = {1, 7, 16, 32, 64, 128, 256, 513, 1024};
    constexpr std::array<ClockMode, 3> kModes = {
        ClockMode::Internal,
        ClockMode::TempoSync,
        ClockMode::HostSync,
    };

    for (ClockMode mode : kModes)
    {
        const auto ref = renderEcbWithBlockSize(48000.0, 1.5, 128, mode, 4, true, true, false, true);
        REQUIRE(computeRms(ref) > 0.01);
        for (int bs : kBlockSizes)
        {
            const auto test = renderEcbWithBlockSize(48000.0, 1.5, bs, mode, 4, true, true, false, true);
            REQUIRE(maxAbsDiff(ref, test) <= 1e-13);
        }
    }
}

TEST_CASE("ECB2 stays step-locked with RhythmboxEngine under shared HostTransportInfo", "[ecb2][sync]")
{
    constexpr double fs = 48000.0;
    constexpr double bpm = 116.0;
    constexpr std::array<std::size_t, 3> kPatterns = {0, 1, 4}; // WALTZ, BALLAD, ROCK_1

    for (std::size_t patIdx : kPatterns)
    {
        ElectroChordEngine ecb;
        RhythmboxEngine rb;
        ecb.prepare(fs);
        rb.prepare(fs);

        ElectroChordState es;
        es.enabled = true;
        es.patternIndex = patIdx;
        es.clockMode = ClockMode::HostSync;
        es.clockRunning = true;
        setChordVoice(es, true, false);
        setBassMode(es, false, true);
        es.enableBassMajorFlute8 = true;
        es.bpm = bpm;
        ecb.applyState(es);
        ecb.noteOnLower(36);

        RhythmboxState rs;
        rs.enabled = true;
        rs.patternMask = static_cast<std::uint16_t>(1u << patIdx);
        rs.multiPatternEnabled = false;
        rs.clockMode = ClockMode::HostSync;
        rs.bpm = bpm;
        rs.volume = 1.0;
        rs.analogVariation = 0.0;
        rb.applyState(rs);

        constexpr std::size_t kBlock = 256;
        const std::size_t total = static_cast<std::size_t>(std::llround(2.5 * fs));
        const double beatsPerSample = bpm / (60.0 * fs);
        std::vector<double> cBuf(kBlock, 0.0), bBuf(kBlock, 0.0), rBuf(kBlock, 0.0);

        std::vector<double> ecbRef(total, 0.0);
        std::size_t pos = 0;
        while (pos < total)
        {
            const int blk = static_cast<int>(std::min<std::size_t>(kBlock, total - pos));
            HostTransportInfo host{};
            host.hasTransport = true;
            host.isPlaying = true;
            host.hasBpm = true;
            host.bpm = bpm;
            host.hasPpqPosition = true;
            host.ppqPosition = static_cast<double>(pos) * beatsPerSample;
            ecb.processBlock(blk, cBuf.data(), bBuf.data(), host);
            rb.processBlock(rBuf.data(), blk, host);
            for (int i = 0; i < blk; ++i)
            {
                ecbRef[pos + static_cast<std::size_t>(i)] = cBuf[static_cast<std::size_t>(i)] + bBuf[static_cast<std::size_t>(i)];
            }
            pos += static_cast<std::size_t>(blk);
        }
        REQUIRE(allFinite(ecbRef));
        REQUIRE(computeRms(ecbRef) > 0.01);
        REQUIRE(rb.telemetry().lamp.isRunning);

        const double beatsPerBar = static_cast<double>(kEcbPatterns[patIdx].beatsPerBar);
        const std::size_t seekStart = static_cast<std::size_t>(std::llround(beatsPerBar / beatsPerSample));
        REQUIRE(seekStart < total);

        ElectroChordEngine ecbSeek;
        ecbSeek.prepare(fs);
        ecbSeek.applyState(es);
        ecbSeek.noteOnLower(36);

        HostTransportInfo seekHost{};
        seekHost.hasTransport = true;
        seekHost.isPlaying = true;
        seekHost.hasBpm = true;
        seekHost.bpm = bpm;
        seekHost.hasPpqPosition = true;
        seekHost.ppqPosition = static_cast<double>(seekStart) * beatsPerSample;
        constexpr int kSeekBlock = 512;
        std::vector<double> seekCBuf(static_cast<std::size_t>(kSeekBlock), 0.0);
        std::vector<double> seekBBuf(static_cast<std::size_t>(kSeekBlock), 0.0);
        ecbSeek.processBlock(kSeekBlock, seekCBuf.data(), seekBBuf.data(), seekHost);
        double seekSumSq = 0.0;
        for (int i = 0; i < kSeekBlock; ++i)
        {
            const double s = seekCBuf[static_cast<std::size_t>(i)] + seekBBuf[static_cast<std::size_t>(i)];
            seekSumSq += s * s;
        }
        REQUIRE(std::sqrt(seekSumSq / static_cast<double>(kSeekBlock)) > 1e-4);
    }
}

TEST_CASE("ECB2 Manual P.11 SINGLE mode, 7th hook, leftmost priority, BREAK/MEMO rules", "[ecb2][single]")
{
    ElectroChordEngine eng;
    eng.prepare(48000.0);
    ElectroChordState st;
    st.enabled = true;
    st.keyingMode = EcbKeyingMode::SingleFinger;
    st.memory = false;
    st.breakActive = false;
    eng.applyState(st);

    // Lower 12 keys (36..47) -> Major; next 12 (48..59) -> Minor; 60..72 ignored in SINGLE mode
    eng.noteOnLower(36);
    REQUIRE(eng.currentChord() == EcbChord{0, EcbChordQuality::Maj, true});
    eng.noteOffLower(36);
    REQUIRE(!eng.currentChord().valid);

    eng.noteOnLower(47); // B2 -> B major
    REQUIRE(eng.currentChord() == EcbChord{11, EcbChordQuality::Maj, true});
    eng.noteOffLower(47);

    eng.noteOnLower(48); // C3 -> C minor
    REQUIRE(eng.currentChord() == EcbChord{0, EcbChordQuality::Min, true});
    eng.noteOnLower(43); // G2 pressed simultaneously -> leftmost (G2 = G major) wins
    REQUIRE(eng.currentChord() == EcbChord{7, EcbChordQuality::Maj, true});
    eng.noteOffLower(43); // Back to C minor
    REQUIRE(eng.currentChord() == EcbChord{0, EcbChordQuality::Min, true});
    eng.noteOffLower(48);

    // Keys >= C4 (60) are ignored in SINGLE mode
    eng.noteOnLower(60);
    REQUIRE(!eng.currentChord().valid);
    eng.clearLowerNotes();

    // 7th bar hook upgrades Maj->Dom7 and Min->Min7
    st.seventhBarHeld = true;
    eng.applyState(st);
    eng.noteOnLower(43); // G2 + 7th -> G7
    REQUIRE(eng.currentChord() == EcbChord{7, EcbChordQuality::Dom7, true});
    eng.noteOffLower(43);
    eng.noteOnLower(57); // A3 + 7th -> Am7
    REQUIRE(eng.currentChord() == EcbChord{9, EcbChordQuality::Min7, true});
    eng.noteOffLower(57);
    st.seventhBarHeld = false;

    // SINGLE-MEMO latches when BREAK is OFF, disabled when BREAK is ON
    st.memory = true;
    st.breakActive = false;
    eng.applyState(st);
    eng.noteOnLower(41); // F2 -> F major
    eng.noteOffLower(41);
    REQUIRE(eng.currentChord() == EcbChord{5, EcbChordQuality::Maj, true});

    st.breakActive = true;
    eng.applyState(st);
    REQUIRE(!eng.currentChord().valid);
    eng.noteOnLower(41);
    eng.noteOffLower(41);
    REQUIRE(!eng.currentChord().valid);
}

TEST_CASE("ECB2 Manual P.11 NORMAL mode, button priority, and chordVolume isolation", "[ecb2][normal]")
{
    ElectroChordEngine eng;
    eng.prepare(48000.0);
    ElectroChordState st;
    st.enabled = true;
    st.keyingMode = EcbKeyingMode::Normal;
    st.memory = true; // MUST be ignored in NORMAL mode
    setChordVoice(st, true, true);
    setBassMode(st, true, true); // Both latched -> PATTERN priority
    REQUIRE(st.effectiveChordVoice() == EcbChordVoice::PianoAndBanjo);
    REQUIRE(st.effectiveBassMode() == EcbBassMode::Pattern);
    REQUIRE(!st.effectiveMemory());
    eng.applyState(st);

    // Detection spans C2..C5 (36..72); 73 ignored
    eng.noteOnLower(73);
    REQUIRE(!eng.currentChord().valid);
    eng.noteOffLower(73);

    eng.noteOnLower(60);
    eng.noteOnLower(64);
    eng.noteOnLower(67);
    eng.noteOnLower(72); // C5 edge
    REQUIRE(eng.currentChord() == EcbChord{0, EcbChordQuality::Maj, true});
    eng.clearLowerNotes();
    REQUIRE(!eng.currentChord().valid); // Memory MUST NOT latch in NORMAL mode

    // chordVolume scales chord bus only, NOT bass bus
    st.enableBassMajorFlute8 = true;
    st.clockRunning = true;
    st.chordVolume = 1.0;
    eng.applyState(st);
    eng.setChordOverride(EcbChord{0, EcbChordQuality::Maj, true});
    std::vector<double> c1(4096, 0.0), b1(4096, 0.0);
    eng.processBlock(4096, c1.data(), b1.data());

    eng.reset();
    st.chordVolume = 0.25;
    eng.applyState(st);
    eng.setChordOverride(EcbChord{0, EcbChordQuality::Maj, true});
    std::vector<double> c2(4096, 0.0), b2(4096, 0.0);
    eng.processBlock(4096, c2.data(), b2.data());
    REQUIRE(computeRms(c1) > 0.01);
    REQUIRE(computeRms(b1) > 0.005);
    REQUIRE(std::abs(computeRms(c2) / computeRms(c1) - 0.25) < 1e-6);
    REQUIRE(maxAbsDiff(b1, b2) < 1e-12);
}

TEST_CASE("ECB2 Pedal lever gating, ECB CONSTANT bass, and manual Pedal override", "[ecb2][pedal]")
{
    constexpr double fs = 48000.0;

    // 1) All 3 Pedal tone levers OFF -> auto-bass MUST be silent
    {
        ElectroChordEngine eng;
        eng.prepare(fs);
        ElectroChordState st;
        st.enabled = true;
        setChordVoice(st, false, false);
        setBassMode(st, false, true);
        st.enableBassBourdon16 = false;
        st.enableBassMajorFlute8 = false;
        st.enableBassStringBass = false;
        st.clockRunning = true;
        eng.applyState(st);
        eng.noteOnLower(36);
        std::vector<double> c(4096, 0.0), b(4096, 0.0);
        eng.processBlock(4096, c.data(), b.data());
        REQUIRE(computeRms(b) < 1e-12);
    }

    // 2) Each individual Pedal lever enables auto-bass
    for (int which = 0; which < 3; ++which)
    {
        ElectroChordEngine eng;
        eng.prepare(fs);
        ElectroChordState st;
        st.enabled = true;
        setChordVoice(st, false, false);
        setBassMode(st, true, false);
        st.enableBassBourdon16 = (which == 0);
        st.enableBassMajorFlute8 = (which == 1);
        st.enableBassStringBass = (which == 2);
        st.clockRunning = true;
        eng.applyState(st);
        eng.noteOnLower(36);
        std::vector<double> c(4096, 0.0), b(4096, 0.0);
        eng.processBlock(4096, c.data(), b.data());
        REQUIRE(computeRms(b) > 0.003);
    }

    // 3) ECB CONSTANT sustains bass continuously & manual Pedal stays suppressed until Lower re-press
    {
        ElectroChordEngine eng;
        eng.prepare(fs);
        ElectroChordState st;
        st.enabled = true;
        st.chordMode = EcbChordMode::Constant;
        setChordVoice(st, true, false);
        setBassMode(st, true, false);
        st.enableBassMajorFlute8 = true;
        st.clockRunning = false;
        eng.applyState(st);
        eng.noteOnLower(36); // C2

        std::vector<double> c(2048, 0.0), b(2048, 0.0);
        eng.processBlock(2048, c.data(), b.data());
        REQUIRE(computeRms(c) > 0.01);
        REQUIRE(computeRms(b) > 0.01);

        // Press manual Pedal -> auto-bass fades smoothly over 5 ms (240 samples) and decays through MF8 filter
        eng.setManualPedalHeld(true);
        REQUIRE(eng.isBassSuppressedByPedal());
        eng.processBlock(2048, c.data(), b.data());
        std::vector<double> bTail(b.begin() + 1024, b.end());
        REQUIRE(computeRms(bTail) < 0.005);

        // Release manual Pedal in CONSTANT mode -> STILL suppressed until Lower re-press
        eng.setManualPedalHeld(false);
        REQUIRE(eng.isBassSuppressedByPedal());
        eng.processBlock(2048, c.data(), b.data());
        eng.processBlock(2048, c.data(), b.data());
        REQUIRE(computeRms(b) < 1e-3);

        // Re-press Lower key -> auto-bass resumes
        eng.noteOnLower(41); // F2
        REQUIRE(!eng.isBassSuppressedByPedal());
        eng.processBlock(2048, c.data(), b.data());
        REQUIRE(computeRms(b) > 0.01);
    }

    // 4) In AutoRhythm mode, releasing manual Pedal resumes auto-bass immediately
    {
        ElectroChordEngine eng;
        eng.prepare(fs);
        ElectroChordState st;
        st.enabled = true;
        st.chordMode = EcbChordMode::AutoRhythm;
        setBassMode(st, true, false);
        st.enableBassMajorFlute8 = true;
        st.clockRunning = true;
        eng.applyState(st);
        eng.noteOnLower(36);
        eng.setManualPedalHeld(true);
        REQUIRE(eng.isBassSuppressedByPedal());
        eng.setManualPedalHeld(false);
        REQUIRE(!eng.isBassSuppressedByPedal());
    }
}

TEST_CASE("KE310Engine ECB2 SINGLE mutes Lower organ while NORMAL layers Lower organ on Rotor + ECB2 on Stationary", "[ecb2][engine]")
{
    constexpr double fs = 48000.0;
    constexpr int n = 4096;

    // 1) Legacy regression: ecb.enabled == false
    KE310Engine engOff;
    engOff.prepare(fs);
    KE310State stOff;
    stOff.upperTibia8 = false;
    stOff.lowerTibia8 = true;
    stOff.pedalMajorFlute8 = true;
    stOff.rawCalibrationGain = true;
    stOff.totalVolume = 1.0;
    stOff.pedalVolume = 1.0;
    stOff.expression = 1.0;
    stOff.reverb = 0.0;
    stOff.ensemble = false;
    stOff.freeRunPhase = false;
    stOff.ecb.enabled = false;
    engOff.applyState(stOff);
    engOff.noteOn(Manual::Lower, 48);

    std::vector<double> mixOff(n, 0.0), rotOff(n, 0.0), statOff(n, 0.0);
    engOff.processBlock(n, mixOff.data(), rotOff.data(), statOff.data());
    REQUIRE(computeRms(rotOff) > 0.01);
    REQUIRE(computeRms(statOff) < 1e-12);

    // 2) SINGLE mode: Lower organ MUTED on Rotor, ECB2 plays on Stationary
    KE310Engine engSingle;
    engSingle.prepare(fs);
    KE310State stSingle = stOff;
    stSingle.ecb.enabled = true;
    stSingle.ecb.keyingMode = EcbKeyingMode::SingleFinger;
    setChordVoice(stSingle.ecb, true, false);
    setBassMode(stSingle.ecb, false, true);
    stSingle.ecb.patternIndex = 4; // ROCK_1
    stSingle.ecb.clockRunning = true;
    engSingle.applyState(stSingle);
    engSingle.noteOn(Manual::Lower, 48); // C3 minor

    std::vector<double> mixS(n, 0.0), rotS(n, 0.0), statS(n, 0.0);
    engSingle.processBlock(n, mixS.data(), rotS.data(), statS.data());
    REQUIRE(computeRms(rotS) < 1e-12); // Lower organ muted in SINGLE
    REQUIRE(computeRms(statS) > 0.01); // ECB2 on Stationary

    // 3) NORMAL mode: Lower organ ACTIVE on Rotor (layered), ECB2 on Stationary
    KE310Engine engNorm;
    engNorm.prepare(fs);
    KE310State stNorm = stSingle;
    stNorm.ecb.keyingMode = EcbKeyingMode::Normal;
    engNorm.applyState(stNorm);
    engNorm.noteOn(Manual::Lower, 48);

    std::vector<double> mixN(n, 0.0), rotN(n, 0.0), statN(n, 0.0);
    engNorm.processBlock(n, mixN.data(), rotN.data(), statN.data());
    REQUIRE(computeRms(rotN) > 0.01);
    REQUIRE(maxAbsDiff(rotOff, rotN) < 1e-12);
    REQUIRE(computeRms(statN) > 0.01);
    REQUIRE(engNorm.maxAllFilterPoleRadius() < 0.9999);

    // 4) Ensemble ON routes ECB2 + Stationary into Rotor
    KE310Engine engEns;
    engEns.prepare(fs);
    KE310State stEns = stNorm;
    stEns.ensemble = true;
    stEns.lowerTibia8 = false;
    engEns.applyState(stEns);
    engEns.noteOn(Manual::Lower, 48);
    std::vector<double> mixE(n, 0.0), rotE(n, 0.0), statE(n, 0.0);
    engEns.processBlock(n, mixE.data(), rotE.data(), statE.data());
    REQUIRE(computeRms(rotE) > 0.01);
    REQUIRE(computeRms(statE) < 1e-12);
}

TEST_CASE("ElectroChordEngine auto-bass MF8+SB stays strictly phase-locked across repeated hits", "[ecb2][phase]")
{
    constexpr double fs = 48000.0;
    auto renderBassHits = [&](bool enableSb)
    {
        ElectroChordEngine ecb;
        ecb.prepare(fs);
        ElectroChordState st;
        st.enabled = true;
        st.keyingMode = EcbKeyingMode::SingleFinger;
        st.chordMode = EcbChordMode::AutoRhythm;
        setChordVoice(st, false, false);
        setBassMode(st, false, true);
        st.enableBassBourdon16 = false;
        st.enableBassMajorFlute8 = true;
        st.enableBassStringBass = enableSb;
        st.rawCalibrationGain = true;
        st.clockRunning = false;
        ecb.applyState(st);

        std::vector<double> out(static_cast<std::size_t>(10.5 * fs), 0.0);
        std::vector<double> chordTmp(static_cast<std::size_t>(0.50 * fs), 0.0);
        for (int i = 0; i < 20; ++i)
        {
            const std::size_t start = static_cast<std::size_t>(std::llround((0.05 + static_cast<double>(i) * 0.50) * fs));
            const int len = static_cast<int>(std::llround(0.45 * fs));
            ecb.triggerBassNote(48); // C3
            ecb.processDirect(len, chordTmp.data(), out.data() + start);
        }
        return out;
    };

    const auto mf = renderBassHits(false);
    const auto bo = renderBassHits(true);
    const double f0 = ecb2BassFreqHz(48, kElectroChordParams.tosA4Hz, true);
    const std::size_t len = static_cast<std::size_t>(std::llround(20.0 * fs / f0));
    double minDsum = 1e9;
    double maxDsum = -1e9;
    for (int i = 0; i < 20; ++i)
    {
        const std::size_t a = static_cast<std::size_t>(std::llround((0.05 + static_cast<double>(i) * 0.50 + 0.05) * fs));
        double sm = 0.0, sb = 0.0;
        for (std::size_t k = 0; k < len; ++k)
        {
            sm += mf[a + k] * mf[a + k];
            sb += bo[a + k] * bo[a + k];
        }
        const double rMf = std::max(std::sqrt(sm / static_cast<double>(len)), 1e-12);
        const double rBo = std::max(std::sqrt(sb / static_cast<double>(len)), 1e-12);
        const double dSum = 20.0 * std::log10(rBo / rMf);
        minDsum = std::min(minDsum, dSum);
        maxDsum = std::max(maxDsum, dSum);
    }
    const double ppDb = maxDsum - minDsum;
    INFO("ECB2 auto-bass C3 MF8+SB dSum=[" << minDsum << ", " << maxDsum << "] pp=" << ppDb << " dB");
    REQUIRE(minDsum > 0.0);
    REQUIRE(ppDb < 0.30);
}
