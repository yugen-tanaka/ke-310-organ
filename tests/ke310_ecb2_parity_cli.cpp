// Offline C++20 Electro Chord Bass II (ECB2) parity CLI for strict Python <-> C++20 verification.
#include "dsp/ElectroChordEngine.hpp"
#include "dsp/KE310Engine.hpp"
#include "dsp/rhythmbox/RhythmboxEngine.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace
{

using namespace ke310::dsp;
using ke310::rhythmbox::ClockMode;
using ke310::rhythmbox::HostTransportInfo;
using ke310::rhythmbox::RhythmboxEngine;
using ke310::rhythmbox::RhythmboxState;

void writeF64(const std::string& path, const std::vector<double>& data)
{
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs)
    {
        std::cerr << "Failed to open output file: " << path << "\n";
        std::exit(2);
    }
    ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size() * sizeof(double)));
}

std::vector<double> readF64(const std::string& path)
{
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs)
    {
        std::cerr << "Failed to open input file: " << path << "\n";
        std::exit(2);
    }
    const auto sz = ifs.tellg();
    if (sz < 0)
    {
        return {};
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<double> buf(static_cast<std::size_t>(sz) / sizeof(double), 0.0);
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size() * sizeof(double)));
    return buf;
}

EcbChord parseChordSymbol(const std::string& sym)
{
    if (sym.empty())
    {
        return EcbChord{};
    }
    auto pcFromChar = [](char c) -> int {
        switch (c)
        {
            case 'C': case 'c': return 0;
            case 'D': case 'd': return 2;
            case 'E': case 'e': return 4;
            case 'F': case 'f': return 5;
            case 'G': case 'g': return 7;
            case 'A': case 'a': return 9;
            case 'B': case 'b': return 11;
            default: return -1;
        }
    };
    int pc = pcFromChar(sym[0]);
    if (pc < 0)
    {
        std::cerr << "Invalid chord symbol: " << sym << "\n";
        std::exit(2);
    }
    std::size_t pos = 1;
    if (pos < sym.size() && (sym[pos] == '#' || sym[pos] == 'b'))
    {
        pc = (pc + (sym[pos] == '#' ? 1 : 11)) % 12;
        ++pos;
    }
    const std::string rest = sym.substr(pos);
    EcbChordQuality q = EcbChordQuality::Maj;
    if (rest.empty()) { q = EcbChordQuality::Maj; }
    else if (rest == "m" || rest == "min") { q = EcbChordQuality::Min; }
    else if (rest == "7") { q = EcbChordQuality::Dom7; }
    else if (rest == "m7" || rest == "min7") { q = EcbChordQuality::Min7; }
    else if (rest == "maj7" || rest == "M7") { q = EcbChordQuality::Maj7; }
    else if (rest == "dim") { q = EcbChordQuality::Dim; }
    else if (rest == "aug") { q = EcbChordQuality::Aug; }
    else
    {
        std::cerr << "Invalid chord quality: " << sym << "\n";
        std::exit(2);
    }
    return EcbChord{pc, q, true};
}

EcbChordVoice parseVoice(const std::string& s)
{
    if (s == "off" || s == "none") return EcbChordVoice::Off;
    if (s == "piano") return EcbChordVoice::Piano;
    if (s == "banjo") return EcbChordVoice::Banjo;
    if (s == "piano+banjo") return EcbChordVoice::PianoAndBanjo;
    std::cerr << "Invalid voice: " << s << "\n";
    std::exit(2);
}

EcbBassMode parseBass(const std::string& s)
{
    if (s == "off" || s == "none") return EcbBassMode::Off;
    if (s == "1-5") return EcbBassMode::OneFive;
    if (s == "pat" || s == "pattern") return EcbBassMode::Pattern;
    std::cerr << "Invalid bass mode: " << s << "\n";
    std::exit(2);
}

EcbChordMode parseChordMode(const std::string& s)
{
    if (s == "sf") return EcbChordMode::AutoRhythm;
    if (s == "const") return EcbChordMode::Constant;
    std::cerr << "Invalid chord mode: " << s << "\n";
    std::exit(2);
}

EcbEnvelopeModel parseEnvModel(const std::string& s)
{
    if (s == "sat_rc") return EcbEnvelopeModel::SaturatedRc;
    if (s == "exp") return EcbEnvelopeModel::Exponential;
    std::cerr << "Invalid env model: " << s << "\n";
    std::exit(2);
}

std::vector<std::string> splitStr(const std::string& s, char delim)
{
    std::vector<std::string> out;
    if (s.empty())
    {
        return out;
    }
    std::stringstream ss(s);
    std::string tok;
    while (std::getline(ss, tok, delim))
    {
        if (!tok.empty())
        {
            out.push_back(tok);
        }
    }
    return out;
}

std::vector<int> parseIntList(const std::string& s)
{
    std::vector<int> out;
    for (const auto& t : splitStr(s, ','))
    {
        out.push_back(std::stoi(t));
    }
    return out;
}

int runProbeFreqs(const std::string& outPath)
{
    std::ofstream ofs(outPath);
    if (!ofs)
    {
        return 2;
    }
    ofs << std::setprecision(15);
    ofs << "{\n  \"tos_chord_hz\": {\n";
    for (int m = kEcbChordLowMidi; m <= kEcbChordHighMidi; ++m)
    {
        ofs << "    \"" << m << "\": " << ecb2TosChordFreqHz(m, kElectroChordParams.tosA4Hz, true)
            << (m < kEcbChordHighMidi ? "," : "") << "\n";
    }
    ofs << "  },\n  \"bass_divider_hz\": {\n";
    for (int m = kEcbBassLowMidi; m <= kEcbBassHighMidi; ++m)
    {
        ofs << "    \"" << m << "\": " << ecb2BassFreqHz(m, kElectroChordParams.tosA4Hz, true)
            << (m < kEcbBassHighMidi ? "," : "") << "\n";
    }
    ofs << "  }\n}\n";
    return 0;
}

int runProbeFilters(double sr, const std::string& kind, const std::string& inPath,
                    const std::string& outPath, const std::string& coeffsPath)
{
    auto x = readF64(inPath);
    std::vector<double> y(x.size(), 0.0);
    ElectroChordEngine eng;
    eng.prepare(sr);

    auto dumpCoeffs = [&](const auto& casc, std::size_t nSec, double gainLin) {
        if (coeffsPath.empty())
        {
            return;
        }
        std::ofstream cf(coeffsPath);
        cf << std::setprecision(17);
        cf << "{\n  \"gain_lin\": " << gainLin << ",\n  \"sections\": [\n";
        for (std::size_t i = 0; i < nSec; ++i)
        {
            const auto& c = casc.section(i);
            cf << "    {\"b0\": " << c.b0 << ", \"b1\": " << c.b1 << ", \"b2\": " << c.b2
               << ", \"a1\": " << c.a1 << ", \"a2\": " << c.a2 << "}"
               << (i + 1 < nSec ? "," : "") << "\n";
        }
        cf << "  ]\n}\n";
    };

    const auto& p = kElectroChordParams;
    if (kind == "piano")
    {
        BiquadCascade<kMaxFilterSections> f;
        f.designMatched48k(p.piano.sections, p.piano.numSections, p.piano.gainDb + p.fourierRmsCorrectionDb, sr);
        for (std::size_t i = 0; i < x.size(); ++i) y[i] = f.processSample(x[i]);
        dumpCoeffs(f, p.piano.numSections, std::pow(10.0, (p.piano.gainDb + p.fourierRmsCorrectionDb) / 20.0));
    }
    else if (kind == "banjo")
    {
        BiquadCascade<kMaxFilterSections> f;
        f.designMatched48k(p.banjo.sections, p.banjo.numSections, p.banjo.gainDb + p.fourierRmsCorrectionDb, sr);
        for (std::size_t i = 0; i < x.size(); ++i) y[i] = f.processSample(x[i]);
        dumpCoeffs(f, p.banjo.numSections, std::pow(10.0, (p.banjo.gainDb + p.fourierRmsCorrectionDb) / 20.0));
    }
    else if (kind == "mf8")
    {
        const auto& bv = p.bassVoice;
        const auto& bd = p.bassDivider;
        BiquadCascade<kMaxFilterSections> f;
        f.designMatched48k(bv.sections, bv.numSections, bv.gainDb + bd.peakDiffVsPedalDb, sr);
        for (std::size_t i = 0; i < x.size(); ++i) y[i] = f.processSample(x[i]);
        dumpCoeffs(f, bv.numSections, std::pow(10.0, (bv.gainDb + bd.peakDiffVsPedalDb) / 20.0));
    }
    else if (kind == "bleed16")
    {
        const auto& bv = p.bassVoice;
        BiquadCascade<1> f;
        const FilterSectionSpec lp1{FilterType::LP1, bv.bleed16LpfFcHz, 0.70710678, 0.0};
        f.designMatched48k(&lp1, 1u, 0.0, sr);
        for (std::size_t i = 0; i < x.size(); ++i) y[i] = f.processSample(x[i]);
        dumpCoeffs(f, 1u, 1.0);
    }
    else
    {
        std::cerr << "Unknown filter kind: " << kind << "\n";
        return 2;
    }

    writeF64(outPath, y);
    return 0;
}

int runProbeEnv(double sr, const std::string& kind, const std::string& voiceStr,
                int nSamples, const std::string& trigsStr, const std::string& outPath)
{
    auto trigs = parseIntList(trigsStr);
    std::sort(trigs.begin(), trigs.end());
    std::vector<double> out(static_cast<std::size_t>(std::max(0, nSamples)), 0.0);
    const auto& p = kElectroChordParams;

    std::size_t ti = 0;
    if (kind == "sat_rc")
    {
        const EcbSatRcGateSpec* spec = &p.satRcPiano;
        double fb = -p.piano.constMinusSfPeakDb;
        if (voiceStr == "banjo") { spec = &p.satRcBanjo; fb = -p.banjo.constMinusSfPeakDb; }
        else if (voiceStr == "piano+banjo") { spec = &p.satRcPianoBanjo; fb = -p.pianoBanjoConstMinusSfPeakDb; }
        EcbSatRcGateEnv env;
        env.prepare(sr, *spec, fb);
        for (int n = 0; n < nSamples; ++n)
        {
            while (ti < trigs.size() && trigs[ti] == n) { env.trigger(); ++ti; }
            out[static_cast<std::size_t>(n)] = env.processSample();
        }
    }
    else if (kind == "exp")
    {
        double tauD = p.piano.tauDecayMs;
        double fb = -p.piano.constMinusSfPeakDb;
        if (voiceStr == "banjo") { tauD = p.banjo.tauDecayMs; fb = -p.banjo.constMinusSfPeakDb; }
        else if (voiceStr == "piano+banjo") { tauD = p.pianoBanjoTauDecayMs; fb = -p.pianoBanjoConstMinusSfPeakDb; }
        EcbExpPercEnv env;
        env.prepare(sr, p.sharedAttack10_90Ms, tauD, std::pow(10.0, fb / 20.0));
        for (int n = 0; n < nSamples; ++n)
        {
            while (ti < trigs.size() && trigs[ti] == n) { env.trigger(); ++ti; }
            out[static_cast<std::size_t>(n)] = env.processSample();
        }
    }
    else if (kind == "bass")
    {
        EcbBassSustainEnv env;
        env.prepare(sr, p.bassVoice.tauAttackMs, p.bassDivider.sustainTauMs);
        for (int n = 0; n < nSamples; ++n)
        {
            while (ti < trigs.size() && trigs[ti] == n) { env.trigger(); ++ti; }
            out[static_cast<std::size_t>(n)] = env.processSample();
        }
    }
    else
    {
        std::cerr << "Unknown env kind: " << kind << "\n";
        return 2;
    }

    writeF64(outPath, out);
    return 0;
}

int runProbeVoicing(const std::string& outPath)
{
    static constexpr std::array<const char*, 7> kQualNames = {"maj", "min", "7", "m7", "maj7", "dim", "aug"};
    std::ofstream ofs(outPath);
    if (!ofs)
    {
        return 2;
    }
    ofs << "{\n  \"chords\": {\n";
    bool first = true;
    for (int rpc = 0; rpc < 12; ++rpc)
    {
        for (int qi = 0; qi < 7; ++qi)
        {
            const auto v = chordToMidiNotes(rpc, static_cast<EcbChordQuality>(qi));
            if (!first) ofs << ",\n";
            first = false;
            ofs << "    \"" << rpc << ":" << kQualNames[static_cast<std::size_t>(qi)] << "\": [";
            for (std::size_t i = 0; i < v.count; ++i)
            {
                if (i > 0) ofs << ", ";
                ofs << v.notes[i];
            }
            ofs << "]";
        }
    }
    ofs << "\n  },\n  \"patterns\": {\n";
    for (std::size_t pi = 0; pi < kNumEcbPatterns; ++pi)
    {
        const auto& pat = kEcbPatterns[pi];
        ofs << "    \"" << pat.name << "\": {\n";
        ofs << "      \"total_steps\": " << pat.totalSteps << ",\n";
        ofs << "      \"chord_mask\": \"" << std::hex << std::setfill('0') << std::setw(16) << pat.chordMask << std::dec << "\",\n";
        ofs << "      \"bass_1_5\": {";
        for (int qi = 0; qi < 7; ++qi)
        {
            if (qi > 0) ofs << ", ";
            ofs << "\"" << kQualNames[static_cast<std::size_t>(qi)] << "\": [";
            for (int s = 0; s < pat.totalSteps; ++s)
            {
                if (s > 0) ofs << ", ";
                ofs << resolveBassDegree(0, static_cast<EcbChordQuality>(qi), pat.bass15Degrees[static_cast<std::size_t>(s)]);
            }
            ofs << "]";
        }
        ofs << "},\n      \"bass_pattern\": {";
        for (int qi = 0; qi < 7; ++qi)
        {
            if (qi > 0) ofs << ", ";
            ofs << "\"" << kQualNames[static_cast<std::size_t>(qi)] << "\": [";
            for (int s = 0; s < pat.totalSteps; ++s)
            {
                if (s > 0) ofs << ", ";
                ofs << resolveBassDegree(0, static_cast<EcbChordQuality>(qi), pat.bassPatternDegrees[static_cast<std::size_t>(s)]);
            }
            ofs << "]";
        }
        ofs << "}\n    }" << (pi + 1 < kNumEcbPatterns ? "," : "") << "\n";
    }
    // Single-Finger (KE-310 Manual P.11: 36..47 Maj, 48..59 Min, leftmost priority, >=60 invalid) & NORMAL chord-detector parity matrix
    const std::vector<std::vector<int>> sfCases = {
        {36}, {41}, {43}, {47},                // C2, F2, G2, B2 major
        {48}, {53}, {55}, {59},                // C3, F3, G3, B3 minor
        {48, 43}, {55, 36}, {45, 48},          // Leftmost key wins
        {60}, {72}, {60, 64, 67},              // Outside 36..59 -> invalid
    };
    const std::vector<std::vector<int>> sf7Cases = {
        {36}, {43}, {48}, {57}, {55, 43},      // 7th bar held -> Dom7 / Min7
    };
    const std::vector<std::vector<int>> fgCases = {
        {48}, {48, 52, 55}, {52, 55, 60}, {55, 60, 64},     // C major & inversions
        {48, 51, 55}, {45, 48, 52}, {48, 52, 55, 58},       // Cm, Am, C7
        {43, 47, 50, 53}, {45, 48, 52, 55},                 // G7, Am7
        {48, 52, 55, 59}, {41, 45, 48, 52},                 // Cmaj7, Fmaj7
        {47, 50, 53}, {48, 51, 54}, {48, 52, 56},           // Bdim, Cdim, Caug
        {50, 53, 57, 60}, {46, 50, 53}, {49, 52, 56},       // Dm7, Bb, C#m
    };
    auto dumpCases = [&](const char* key, const std::vector<std::vector<int>>& cases, int modeKind, bool leadingComma) {
        ofs << (leadingComma ? "  ],\n" : "") << "  \"" << key << "\": [\n";
        for (std::size_t i = 0; i < cases.size(); ++i)
        {
            const auto& cs = cases[i];
            const EcbChord ch = (modeKind == 0)
                ? detectSingleFingerChord(cs.data(), cs.size(), false)
                : (modeKind == 1)
                    ? detectSingleFingerChord(cs.data(), cs.size(), true)
                    : detectFingeredChord(cs.data(), cs.size());
            ofs << "    {\"notes\": [";
            for (std::size_t k = 0; k < cs.size(); ++k)
            {
                if (k > 0) ofs << ", ";
                ofs << cs[k];
            }
            ofs << "], \"root_pc\": " << ch.rootPc
                << ", \"quality\": \"" << kQualNames[static_cast<std::size_t>(ch.quality)]
                << "\", \"valid\": " << (ch.valid ? "true" : "false") << "}"
                << (i + 1 < cases.size() ? "," : "") << "\n";
        }
    };
    ofs << "  }\n";
    ofs.seekp(-1, std::ios_base::cur);
    ofs << ",\n";
    dumpCases("single_finger_cases", sfCases, 0, false);
    dumpCases("single_finger_7th_cases", sf7Cases, 1, true);
    dumpCases("fingered_cases", fgCases, 2, true);
    ofs << "  ]\n}\n";
    return 0;
}

int runProbeDirect(double sr, double durSec, const std::string& voiceStr, const std::string& modeStr,
                   const std::string& bassStr, const std::string& envStr,
                   const std::string& chordSchedStr, const std::string& chordTrigsStr,
                   const std::string& bassEventsStr,
                   const std::string& outChord, const std::string& outBass, const std::string& outMix)
{
    const int nSamples = static_cast<int>(std::llround(durSec * sr));
    struct ChordEv { int samp; EcbChord chord; };
    struct BassEv { int samp; int midi; };
    std::vector<ChordEv> chordSched;
    for (const auto& item : splitStr(chordSchedStr, ','))
    {
        const auto colon = item.find(':');
        if (colon == std::string::npos) continue;
        chordSched.push_back(ChordEv{std::stoi(item.substr(0, colon)), parseChordSymbol(item.substr(colon + 1))});
    }
    std::stable_sort(chordSched.begin(), chordSched.end(), [](const ChordEv& a, const ChordEv& b) { return a.samp < b.samp; });

    auto chordTrigs = parseIntList(chordTrigsStr);
    std::sort(chordTrigs.begin(), chordTrigs.end());

    std::vector<BassEv> bassEvents;
    for (const auto& item : splitStr(bassEventsStr, ','))
    {
        const auto colon = item.find(':');
        if (colon == std::string::npos) continue;
        bassEvents.push_back(BassEv{std::stoi(item.substr(0, colon)), std::stoi(item.substr(colon + 1))});
    }
    std::stable_sort(bassEvents.begin(), bassEvents.end(), [](const BassEv& a, const BassEv& b) { return a.samp < b.samp; });

    ElectroChordEngine eng;
    eng.prepare(sr);
    ElectroChordState st;
    st.enabled = true;
    const auto dv = parseVoice(voiceStr);
    st.chordPiano = (dv == EcbChordVoice::Piano || dv == EcbChordVoice::PianoAndBanjo);
    st.chordBanjo = (dv == EcbChordVoice::Banjo || dv == EcbChordVoice::PianoAndBanjo);
    st.chordMode = parseChordMode(modeStr);
    const auto db = parseBass(bassStr);
    st.bass15 = (db == EcbBassMode::OneFive);
    st.bassPattern = (db == EcbBassMode::Pattern);
    st.enableBassMajorFlute8 = true;
    st.envelopeModel = parseEnvModel(envStr);
    eng.applyState(st);

    std::vector<double> cOut(static_cast<std::size_t>(nSamples), 0.0);
    std::vector<double> bOut(static_cast<std::size_t>(nSamples), 0.0);
    std::vector<double> mOut(static_cast<std::size_t>(nSamples), 0.0);

    std::size_t csI = 0, ctI = 0, beI = 0;
    int pos = 0;
    while (pos < nSamples)
    {
        while (csI < chordSched.size() && chordSched[csI].samp == pos)
        {
            eng.setChordOverride(chordSched[csI].chord);
            ++csI;
        }
        while (ctI < chordTrigs.size() && chordTrigs[ctI] == pos)
        {
            eng.triggerChordHit();
            ++ctI;
        }
        while (beI < bassEvents.size() && bassEvents[beI].samp == pos)
        {
            eng.triggerBassNote(bassEvents[beI].midi);
            ++beI;
        }
        int nextEv = nSamples;
        if (csI < chordSched.size()) nextEv = std::min(nextEv, chordSched[csI].samp);
        if (ctI < chordTrigs.size()) nextEv = std::min(nextEv, chordTrigs[ctI]);
        if (beI < bassEvents.size()) nextEv = std::min(nextEv, bassEvents[beI].samp);
        const int chunk = std::max(1, nextEv - pos);
        eng.processDirect(chunk, cOut.data() + pos, bOut.data() + pos);
        pos += chunk;
    }

    for (std::size_t i = 0; i < mOut.size(); ++i) mOut[i] = cOut[i] + bOut[i];
    if (!outChord.empty()) writeF64(outChord, cOut);
    if (!outBass.empty()) writeF64(outBass, bOut);
    if (!outMix.empty()) writeF64(outMix, mOut);
    return 0;
}

int runProbeClock(double sr, double durSec, int blockSize, int patIdx, double bpm,
                  const std::string& voiceStr, const std::string& modeStr, const std::string& bassStr,
                  const std::string& chordBarsStr, const std::string& outPath, bool withRhythm)
{
    const auto chordsRaw = splitStr(chordBarsStr, ',');
    std::vector<EcbChord> chords;
    for (const auto& s : chordsRaw) chords.push_back(parseChordSymbol(s));
    if (chords.empty()) chords.push_back(parseChordSymbol("C"));

    const int nSamples = static_cast<int>(std::llround(durSec * sr));
    const double beatsPerSample = bpm / (60.0 * sr);
    const double beatsPerBar = static_cast<double>(kEcbPatterns[static_cast<std::size_t>(std::clamp(patIdx, 0, 15))].beatsPerBar);

    KE310Engine org;
    org.prepare(sr);
    KE310State st;
    st.upperTibia8 = false;
    st.pedalMajorFlute8 = true;
    st.pedalVolume = 1.0;
    st.rawCalibrationGain = true;
    st.totalVolume = 1.0;
    st.expression = 1.0;
    st.reverb = 0.0;
    st.ensemble = false;
    st.freeRunPhase = false;
    st.ecb.enabled = true;
    st.ecb.patternIndex = static_cast<std::size_t>(std::clamp(patIdx, 0, 15));
    st.ecb.clockMode = ClockMode::HostSync;
    st.ecb.clockRunning = true;
    st.ecb.bpm = bpm;
    const auto cv = parseVoice(voiceStr);
    st.ecb.chordPiano = (cv == EcbChordVoice::Piano || cv == EcbChordVoice::PianoAndBanjo);
    st.ecb.chordBanjo = (cv == EcbChordVoice::Banjo || cv == EcbChordVoice::PianoAndBanjo);
    st.ecb.chordMode = parseChordMode(modeStr);
    const auto cb = parseBass(bassStr);
    st.ecb.bass15 = (cb == EcbBassMode::OneFive);
    st.ecb.bassPattern = (cb == EcbBassMode::Pattern);
    st.ecb.envelopeModel = EcbEnvelopeModel::SaturatedRc;
    org.applyState(st);

    RhythmboxEngine rb;
    if (withRhythm)
    {
        rb.prepare(sr);
        RhythmboxState rs;
        rs.enabled = true;
        rs.patternMask = static_cast<std::uint16_t>(1u << static_cast<std::size_t>(std::clamp(patIdx, 0, 15)));
        rs.clockMode = ClockMode::HostSync;
        rs.bpm = bpm;
        rs.volume = 0.85;
        rs.analogVariation = 0.0;
        rb.applyState(rs);
    }

    std::vector<double> mix(static_cast<std::size_t>(nSamples), 0.0);
    std::vector<double> rot(static_cast<std::size_t>(nSamples), 0.0);
    std::vector<double> stat(static_cast<std::size_t>(nSamples), 0.0);
    std::vector<double> rbTmp(static_cast<std::size_t>(blockSize), 0.0);

    int pos = 0;
    std::size_t lastBar = static_cast<std::size_t>(-1);
    while (pos < nSamples)
    {
        const double curPpq = static_cast<double>(pos) * beatsPerSample;
        const std::size_t curBar = static_cast<std::size_t>(std::floor((curPpq + 1e-9) / beatsPerBar));
        if (curBar != lastBar)
        {
            org.electroChordEngine().setChordOverride(chords[curBar % chords.size()]);
            lastBar = curBar;
        }
        const double nextBarPpq = static_cast<double>(curBar + 1) * beatsPerBar;
        const int sampsToNextBar = std::max(1, static_cast<int>(std::ceil((nextBarPpq - curPpq) / beatsPerSample)));
        const int blk = std::min({blockSize, nSamples - pos, sampsToNextBar});

        HostTransportInfo host{};
        host.hasTransport = true;
        host.isPlaying = true;
        host.hasBpm = true;
        host.bpm = bpm;
        host.hasPpqPosition = true;
        host.ppqPosition = curPpq;

        org.processBlock(blk, mix.data() + pos, rot.data() + pos, stat.data() + pos, host);
        if (withRhythm)
        {
            rb.processBlock(rbTmp.data(), blk, host);
            const double rbTrim = kVolumeBalanceParams.rhythmToOrganTrimLin;
            for (int i = 0; i < blk; ++i)
            {
                mix[static_cast<std::size_t>(pos + i)] += rbTmp[static_cast<std::size_t>(i)] * rbTrim;
            }
        }
        pos += blk;
    }

    writeF64(outPath, mix);
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    std::string probe, kind, voice = "piano", mode = "sf", bass = "pattern", env = "sat_rc";
    std::string inPath, outPath, outChord, outBass, outMix, coeffsPath;
    std::string trigsStr, chordSchedStr, chordTrigsStr, bassEventsStr, chordBarsStr = "C,F,G7,C";
    double sr = 48000.0, dur = 2.0, bpm = 106.8;
    int nSamples = 0, blockSize = 128, patIdx = 4;
    bool withRhythm = false;

    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto needVal = [&]() -> std::string {
            if (i + 1 >= argc)
            {
                std::cerr << "Missing value for " << a << "\n";
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--probe") probe = needVal();
        else if (a == "--kind") kind = needVal();
        else if (a == "--voice") voice = needVal();
        else if (a == "--mode") mode = needVal();
        else if (a == "--bass") bass = needVal();
        else if (a == "--env") env = needVal();
        else if (a == "--sr") sr = std::stod(needVal());
        else if (a == "--dur") dur = std::stod(needVal());
        else if (a == "--bpm") bpm = std::stod(needVal());
        else if (a == "--n") nSamples = std::stoi(needVal());
        else if (a == "--block") blockSize = std::stoi(needVal());
        else if (a == "--pattern") patIdx = std::stoi(needVal());
        else if (a == "--in") inPath = needVal();
        else if (a == "--out") outPath = needVal();
        else if (a == "--out-chord") outChord = needVal();
        else if (a == "--out-bass") outBass = needVal();
        else if (a == "--out-mix") outMix = needVal();
        else if (a == "--coeffs") coeffsPath = needVal();
        else if (a == "--trigs") trigsStr = needVal();
        else if (a == "--chord-sched") chordSchedStr = needVal();
        else if (a == "--chord-trigs") chordTrigsStr = needVal();
        else if (a == "--bass-events") bassEventsStr = needVal();
        else if (a == "--chord-bars") chordBarsStr = needVal();
        else if (a == "--with-rhythm") withRhythm = true;
        else
        {
            std::cerr << "Unknown argument: " << a << "\n";
            return 2;
        }
    }

    if (probe == "freqs") return runProbeFreqs(outPath);
    if (probe == "filters") return runProbeFilters(sr, kind, inPath, outPath, coeffsPath);
    if (probe == "env") return runProbeEnv(sr, kind, voice, nSamples, trigsStr, outPath);
    if (probe == "voicing") return runProbeVoicing(outPath);
    if (probe == "direct") return runProbeDirect(sr, dur, voice, mode, bass, env, chordSchedStr, chordTrigsStr, bassEventsStr, outChord, outBass, outMix);
    if (probe == "clock") return runProbeClock(sr, dur, blockSize, patIdx, bpm, voice, mode, bass, chordBarsStr, outPath, withRhythm);

    std::cerr << "Invalid or missing --probe\n";
    return 2;
}
