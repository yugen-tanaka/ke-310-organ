// Offline C++20 KE310Engine renderer CLI for exact Python <-> C++20 parity verification.
#include "dsp/KE310Engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace
{

using namespace ke310::dsp;

struct TimedEvent
{
    double timeS;
    bool isOn;
    Manual manual;
    int midi;
};

bool parseBool(const std::string& val)
{
    return (val == "1" || val == "true" || val == "True");
}

bool applyKeyValue(KE310State& st, const std::string& key, const std::string& val)
{
    if (key == "upper_tibia_16") { st.upperTibia16 = parseBool(val); return true; }
    if (key == "upper_tibia_8") { st.upperTibia8 = parseBool(val); return true; }
    if (key == "upper_tibia_4") { st.upperTibia4 = parseBool(val); return true; }
    if (key == "upper_tibia_2_23") { st.upperTibia2_23 = parseBool(val); return true; }
    if (key == "upper_diapason_8") { st.upperDiapason8 = parseBool(val); return true; }
    if (key == "upper_string_16") { st.upperString16 = parseBool(val); return true; }
    if (key == "upper_string_8") { st.upperString8 = parseBool(val); return true; }
    if (key == "upper_string_4") { st.upperString4 = parseBool(val); return true; }
    if (key == "upper_oboe_8") { st.upperOboe8 = parseBool(val); return true; }
    if (key == "upper_clarinet_8") { st.upperClarinet8 = parseBool(val); return true; }

    if (key == "lower_tibia_8") { st.lowerTibia8 = parseBool(val); return true; }
    if (key == "lower_tibia_4") { st.lowerTibia4 = parseBool(val); return true; }
    if (key == "lower_diapason_8") { st.lowerDiapason8 = parseBool(val); return true; }
    if (key == "lower_string_8") { st.lowerString8 = parseBool(val); return true; }
    if (key == "lower_horn_8") { st.lowerHorn8 = parseBool(val); return true; }
    if (key == "lower_string_4") { st.lowerString4 = parseBool(val); return true; }

    if (key == "pedal_bourdon_16") { st.pedalBourdon16 = parseBool(val); return true; }
    if (key == "pedal_major_flute_8") { st.pedalMajorFlute8 = parseBool(val); return true; }
    if (key == "pedal_string_bass") { st.pedalStringBass = parseBool(val); return true; }

    if (key == "organ_silent") { st.organSilent = parseBool(val); return true; }
    if (key == "preset_perc_2_23") { st.presetPerc2_23 = parseBool(val); return true; }
    if (key == "preset_wow_trumpet") { st.presetWowTrumpet = parseBool(val); return true; }
    if (key == "preset_banjo") { st.presetBanjo = parseBool(val); return true; }
    if (key == "preset_mandolin") { st.presetMandolin = parseBool(val); return true; }
    if (key == "preset_marimba") { st.presetMarimba = parseBool(val); return true; }
    if (key == "preset_piano") { st.presetPiano = parseBool(val); return true; }
    if (key == "preset_harpsichord") { st.presetHarpsichord = parseBool(val); return true; }

    if (key == "upper_sustain") { st.upperSustain = parseBool(val); return true; }
    if (key == "pedal_sustain") { st.pedalSustain = parseBool(val); return true; }
    if (key == "knee_sustain") { st.kneeSustain = parseBool(val); return true; }
    if (key == "vibrato") { st.vibrato = parseBool(val); return true; }
    if (key == "vibrato_fast") { st.vibratoFast = parseBool(val); return true; }
    if (key == "delay_vibrato") { st.delayVibrato = parseBool(val); return true; }
    if (key == "ensemble") { st.ensemble = parseBool(val); return true; }

    if (key == "total_volume") { st.totalVolume = std::stod(val); return true; }
    if (key == "lower_volume") { st.lowerVolume = std::stod(val); return true; }
    if (key == "pedal_volume") { st.pedalVolume = std::stod(val); return true; }
    if (key == "preset_volume") { st.presetVolume = std::stod(val); return true; }
    if (key == "reverb") { st.reverb = std::stod(val); return true; }
    if (key == "upper_sustain_time") { st.upperSustainTime = std::stod(val); return true; }
    if (key == "pedal_sustain_time") { st.pedalSustainTime = std::stod(val); return true; }
    if (key == "percus_decay") { st.percusDecay = std::stod(val); return true; }
    if (key == "repeat_rate") { st.repeatRate = std::stod(val); return true; }
    if (key == "expression") { st.expression = std::stod(val); return true; }

    if (key == "vintage_tos") { st.vintageTos = parseBool(val); return true; }
    if (key == "vintage_pedal_vco") { st.vintagePedalVco = parseBool(val); return true; }
    if (key == "a4_hz") { st.a4Hz = std::stod(val); return true; }
    if (key == "enable_sub_oct_bleed") { st.enableSubOctBleed = parseBool(val); return true; }
    if (key == "enable_crosstalk") { st.enableCrosstalk = parseBool(val); return true; }
    if (key == "enable_keying_transients") { st.enableKeyingTransients = parseBool(val); return true; }
    if (key == "enable_key_click_noise") { st.enableKeyClickNoise = parseBool(val); return true; }
    if (key == "enable_idle_tos_leakage") { st.enableIdleTosLeakage = parseBool(val); return true; }
    if (key == "raw_calibration_gain") { st.rawCalibrationGain = parseBool(val); return true; }
    if (key == "free_run_phase") { st.freeRunPhase = parseBool(val); return true; }
    if (key == "tibia_bus_load_comp") { st.tibiaBusLoadComp = parseBool(val); return true; }
    if (key == "expression_loudness_comp") { st.expressionLoudnessComp = parseBool(val); return true; }
    if (key == "analog_noise_level") { st.analogNoiseLevel = std::stod(val); return true; }
    if (key == "repeat_rate_hz_override")
    {
        if (val == "none" || val == "None")
        {
            st.hasRepeatRateHzOverride = false;
            st.repeatRateHzOverride = 0.0;
        }
        else
        {
            st.hasRepeatRateHzOverride = true;
            st.repeatRateHzOverride = std::stod(val);
        }
        return true;
    }
    return false;
}

Manual parseManual(const std::string& m)
{
    if (m == "lower") return Manual::Lower;
    if (m == "pedal") return Manual::Pedal;
    return Manual::Upper;
}

std::vector<TimedEvent> parseEvents(const std::string& spec)
{
    std::vector<TimedEvent> events;
    std::stringstream ss(spec);
    std::string item;
    while (std::getline(ss, item, ','))
    {
        if (item.empty())
        {
            continue;
        }
        std::stringstream is(item);
        std::string tStr, kindStr, manStr, midiStr;
        if (!std::getline(is, tStr, ':') || !std::getline(is, kindStr, ':')
            || !std::getline(is, manStr, ':') || !std::getline(is, midiStr, ':'))
        {
            std::cerr << "Invalid event item: " << item << "\n";
            std::exit(2);
        }
        events.push_back(TimedEvent{std::stod(tStr), kindStr == "on", parseManual(manStr), std::stoi(midiStr)});
    }
    std::stable_sort(events.begin(), events.end(),
                     [](const TimedEvent& a, const TimedEvent& b) { return a.timeS < b.timeS; });
    return events;
}

int runProbeSos(const std::string& voiceName, int midi, double sr,
                const std::string& inPath, const std::string& outPath)
{
    if (inPath.empty() || outPath.empty())
    {
        std::cerr << "--probe sos requires --in and --out\n";
        return 2;
    }
    std::ifstream ifs(inPath, std::ios::binary | std::ios::ate);
    if (!ifs)
    {
        std::cerr << "Failed to open input file: " << inPath << "\n";
        return 1;
    }
    const std::streamsize byteLen = ifs.tellg();
    ifs.seekg(0, std::ios::beg);
    const std::size_t n = static_cast<std::size_t>(byteLen) / sizeof(double);
    std::vector<double> x(n), y(n);
    ifs.read(reinterpret_cast<char*>(x.data()), static_cast<std::streamsize>(n * sizeof(double)));

    KE310Engine eng;
    eng.prepare(sr);

    bool found = false;
    for (std::size_t v = 0; v < kNumUpperLowerVoices; ++v)
    {
        if (voiceName == kUpperLowerVoiceSpecs[v].name)
        {
            auto flt = eng.upperLowerBlockFilter(v, midi);
            flt.reset();
            for (std::size_t i = 0; i < n; ++i)
            {
                y[i] = flt.processSample(x[i]);
            }
            found = true;
            break;
        }
    }
    if (!found && voiceName == "PEDAL_BOURDON_16")
    {
        auto flt = eng.pedalBourdonFilter();
        flt.reset();
        for (std::size_t i = 0; i < n; ++i)
        {
            y[i] = flt.processSample(x[i]);
        }
        found = true;
    }
    if (!found && voiceName == "PEDAL_MAJORFLUTE_8")
    {
        auto flt = eng.pedalFluteFilter();
        flt.reset();
        for (std::size_t i = 0; i < n; ++i)
        {
            y[i] = flt.processSample(x[i]);
        }
        found = true;
    }
    if (!found && voiceName == "PEDAL_STRINGBASS")
    {
        BiquadCascade<kMaxFilterSections> flt;
        flt.designMatched48k(kPedalStringBassV2.toneSections, kPedalStringBassV2.numToneSections,
                             kPedalStringBassV2.gainDb, sr);
        flt.reset();
        for (std::size_t i = 0; i < n; ++i)
        {
            y[i] = flt.processSample(x[i]);
        }
        found = true;
    }
    if (!found)
    {
        std::cerr << "Unknown voice for --probe sos: " << voiceName << "\n";
        return 2;
    }

    std::ofstream ofs(outPath, std::ios::binary);
    if (!ofs)
    {
        std::cerr << "Failed to open output file: " << outPath << "\n";
        return 1;
    }
    ofs.write(reinterpret_cast<const char*>(y.data()), static_cast<std::streamsize>(n * sizeof(double)));
    return 0;
}

int runProbeEnv(double tauAMs, double tauRMs, int order,
                double onSec, double offSec, double durSec, double sr,
                const std::string& outPath)
{
    if (outPath.empty())
    {
        std::cerr << "--probe env requires --out\n";
        return 2;
    }
    const int n = static_cast<int>(std::llround(durSec * sr));
    const int sOn = static_cast<int>(std::llround(onSec * sr));
    const int sOff = static_cast<int>(std::llround(offSec * sr));
    GateEnvelopeV2 env;
    env.reset();
    std::vector<double> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
    {
        if (i == sOn)
        {
            env.triggerOn(order, true);
        }
        if (i == sOff)
        {
            env.triggerOff();
        }
        double duOn = 0.0, duOff = 0.0, duMOn = 0.0, duMOff = 0.0;
        out[static_cast<std::size_t>(i)] = env.step(sr, tauAMs, tauRMs, duOn, duOff, 0.6, duMOn, duMOff);
    }
    std::ofstream ofs(outPath, std::ios::binary);
    if (!ofs)
    {
        std::cerr << "Failed to open output file: " << outPath << "\n";
        return 1;
    }
    ofs.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size() * sizeof(double)));
    return 0;
}

int runProbePedalSustain(double knob, const std::string& eventsStr, double durSec, double sr,
                         const std::string& outPath)
{
    if (outPath.empty())
    {
        std::cerr << "--probe pedal_sustain requires --out\n";
        return 2;
    }
    const auto events = parseEvents(eventsStr);
    const int n = static_cast<int>(std::llround(durSec * sr));
    PedalVCO vco;
    vco.setConfig(kTuningParams.a4HzDefault, true);
    PedalSustainEnvV2 sust;
    sust.reset();
    double curF0 = events.empty() ? 0.0 : vco.noteFreq(events.front().midi, 0);

    std::vector<double> envOut(static_cast<std::size_t>(n));
    std::vector<double> f0Out(static_cast<std::size_t>(n));
    std::size_t evIdx = 0;
    for (int i = 0; i < n; ++i)
    {
        const double tCur = static_cast<double>(i) / sr;
        while (evIdx < events.size() && events[evIdx].timeS <= tCur + 1e-12)
        {
            const auto& e = events[evIdx++];
            const int active = e.isOn ? vco.noteOn(e.midi) : vco.noteOff(e.midi);
            if (active >= 0)
            {
                curF0 = vco.noteFreq(active, 0);
            }
        }
        const bool keyHeld = (vco.activeNote() >= 0);
        // Match Python render_monophonic_sustain_sequence: advance FIRST? Check step()!
        // In V2Components.hpp step() evaluates BEFORE advancing (sample-0 aligned: vc=0 at i=0).
        // Wait: in pedal.py, vc is updated BEFORE storing vc_arr[i] when keyHeld?
        // Output directly from PedalSustainEnvV2 so parity test catches any 1-sample offset.
        envOut[static_cast<std::size_t>(i)] = sust.step(keyHeld, true, knob, sr, kPedalSustainV2.tauAttackMs);
        f0Out[static_cast<std::size_t>(i)] = curF0;
    }
    std::ofstream ofs(outPath, std::ios::binary);
    if (!ofs)
    {
        std::cerr << "Failed to open output file: " << outPath << "\n";
        return 1;
    }
    ofs.write(reinterpret_cast<const char*>(envOut.data()), static_cast<std::streamsize>(envOut.size() * sizeof(double)));
    ofs.write(reinterpret_cast<const char*>(f0Out.data()), static_cast<std::streamsize>(f0Out.size() * sizeof(double)));
    return 0;
}

int runProbeStringBassOde(int midi, double onSec, double offSec, double durSec, double sr,
                          bool enableBleed16, bool enableKeying, const std::string& outPath)
{
    if (outPath.empty())
    {
        std::cerr << "--probe stringbass_ode requires --out\n";
        return 2;
    }
    const int n = static_cast<int>(std::llround(durSec * sr));
    const int sOn = static_cast<int>(std::llround(onSec * sr));
    const int sOff = static_cast<int>(std::llround(offSec * sr));
    PedalVCO vco;
    vco.setConfig(kTuningParams.a4HzDefault, true);
    const double f0 = vco.noteFreq(midi, 0);
    PedalStringBassVoiceV2 sb;
    sb.prepare(sr);
    std::vector<double> out(static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < n; ++i)
    {
        if (i == sOn)
        {
            sb.triggerOn(midi, f0, 0.0);
        }
        if (i == sOff)
        {
            sb.triggerOff();
        }
        out[static_cast<std::size_t>(i)] = sb.processSample(1.0, enableBleed16, enableKeying, false, 0.0);
    }
    std::ofstream ofs(outPath, std::ios::binary);
    if (!ofs)
    {
        std::cerr << "Failed to open output file: " << outPath << "\n";
        return 1;
    }
    ofs.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size() * sizeof(double)));
    return 0;
}

int runProbePedalBusStep(double onSec, double durSec, double sr, const std::string& outPath)
{
    if (outPath.empty())
    {
        std::cerr << "--probe pedal_bus_step requires --out\n";
        return 2;
    }
    const int nSamp = std::max(1, static_cast<int>(std::llround(durSec * sr)));
    const int sOn = std::max(0, static_cast<int>(std::llround(onSec * sr)));
    PedalBusSwitchStepV2 busStep;
    busStep.prepare(kPedalBusSwitchStepV2, sr);
    std::vector<double> out(static_cast<std::size_t>(nSamp), 0.0);
    for (int i = 0; i < nSamp; ++i)
    {
        if (i == sOn)
        {
            busStep.triggerOn();
        }
        out[static_cast<std::size_t>(i)] = busStep.processSample();
    }
    std::ofstream ofs(outPath, std::ios::binary);
    if (!ofs)
    {
        std::cerr << "Failed to open output file: " << outPath << "\n";
        return 1;
    }
    ofs.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size() * sizeof(double)));
    return 0;
}

int runProbePitch(double a4Hz, bool vintageTos, bool vintagePedalVco, const std::string& outPath)
{
    if (outPath.empty())
    {
        std::cerr << "--probe pitch requires --out\n";
        return 2;
    }
    TOSTuningTable tos;
    tos.prepare(a4Hz, vintageTos);
    PedalVCO vco;
    vco.setConfig(a4Hz, vintagePedalVco);

    std::ofstream ofs(outPath);
    if (!ofs)
    {
        std::cerr << "Failed to open output file: " << outPath << "\n";
        return 1;
    }
    ofs << std::setprecision(12);
    ofs << "{\n";
    ofs << "  \"a4_hz\": " << tos.a4Hz() << ",\n";

    auto emitArray = [&](const char* label, int startMidi, int endMidi, bool isPedal, int footageSt, bool trailingComma)
    {
        ofs << "  \"" << label << "\": [";
        for (int m = startMidi; m <= endMidi; ++m)
        {
            const double f = isPedal ? vco.noteFreq(m, footageSt) : tos.noteFreq(m + footageSt);
            if (m > startMidi) ofs << ", ";
            ofs << "{\"midi\": " << m << ", \"f0_hz\": " << f << "}";
        }
        ofs << "]" << (trailingComma ? ",\n" : "\n");
    };

    emitArray("upper_8", 48, 96, false, 0, true);
    emitArray("lower_8", 36, 84, false, 0, true);
    emitArray("upper_tibia_2_23", 48, 96, false, 19, true);
    emitArray("pedal_16", 36, 48, true, -12, true);
    emitArray("pedal_8", 36, 48, true, 0, false);
    ofs << "}\n";
    return 0;
}

} // namespace

int main(int argc, char* argv[])
{
    double sr = 48000.0;
    double dur = 2.0;
    int blockSize = 128;
    std::string outPath;
    std::string inPath;
    std::string eventsStr;
    std::string probeMode;
    std::string voiceName;
    int midi = 60;
    double tauAMs = 1.0;
    double tauRMs = 10.0;
    int envOrder = 1;
    double onSec = 0.0;
    double offSec = 0.5;
    double knob = 0.5;
    bool probeBleed = false;
    bool probeKeying = false;
    bool benchMode = false;
    KE310State st;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--sr" && i + 1 < argc) { sr = std::stod(argv[++i]); }
        else if (arg == "--dur" && i + 1 < argc) { dur = std::stod(argv[++i]); }
        else if (arg == "--block" && i + 1 < argc) { blockSize = std::stoi(argv[++i]); }
        else if (arg == "--out" && i + 1 < argc) { outPath = argv[++i]; }
        else if (arg == "--in" && i + 1 < argc) { inPath = argv[++i]; }
        else if (arg == "--events" && i + 1 < argc) { eventsStr = argv[++i]; }
        else if (arg == "--probe" && i + 1 < argc) { probeMode = argv[++i]; }
        else if (arg == "--voice" && i + 1 < argc) { voiceName = argv[++i]; }
        else if (arg == "--midi" && i + 1 < argc) { midi = std::stoi(argv[++i]); }
        else if (arg == "--tau-a" && i + 1 < argc) { tauAMs = std::stod(argv[++i]); }
        else if (arg == "--tau-r" && i + 1 < argc) { tauRMs = std::stod(argv[++i]); }
        else if (arg == "--order" && i + 1 < argc) { envOrder = std::stoi(argv[++i]); }
        else if (arg == "--on" && i + 1 < argc) { onSec = std::stod(argv[++i]); }
        else if (arg == "--off" && i + 1 < argc) { offSec = std::stod(argv[++i]); }
        else if (arg == "--knob" && i + 1 < argc) { knob = std::stod(argv[++i]); }
        else if (arg == "--bleed" && i + 1 < argc) { probeBleed = parseBool(argv[++i]); }
        else if (arg == "--keying" && i + 1 < argc) { probeKeying = parseBool(argv[++i]); }
        else if (arg == "--bench") { benchMode = true; }
        else if (arg == "--set" && i + 1 < argc)
        {
            const std::string kv = argv[++i];
            const auto eq = kv.find('=');
            if (eq == std::string::npos)
            {
                std::cerr << "Expected key=value for --set: " << kv << "\n";
                return 2;
            }
            const std::string k = kv.substr(0, eq);
            const std::string v = kv.substr(eq + 1);
            if (!applyKeyValue(st, k, v))
            {
                std::cerr << "Unknown KE310State field: " << k << "\n";
                return 2;
            }
        }
        else
        {
            std::cerr << "Unknown argument: " << arg << "\n";
            return 2;
        }
    }

    if (!probeMode.empty())
    {
        if (probeMode == "sos")
        {
            return runProbeSos(voiceName, midi, sr, inPath, outPath);
        }
        if (probeMode == "env")
        {
            return runProbeEnv(tauAMs, tauRMs, envOrder, onSec, offSec, dur, sr, outPath);
        }
        if (probeMode == "pedal_sustain")
        {
            return runProbePedalSustain(knob, eventsStr, dur, sr, outPath);
        }
        if (probeMode == "stringbass_ode")
        {
            return runProbeStringBassOde(midi, onSec, offSec, dur, sr, probeBleed, probeKeying, outPath);
        }
        if (probeMode == "pedal_bus_step")
        {
            return runProbePedalBusStep(onSec, dur, sr, outPath);
        }
        if (probeMode == "pitch")
        {
            return runProbePitch(st.a4Hz, st.vintageTos, st.vintagePedalVco, outPath);
        }
        std::cerr << "Unknown --probe mode: " << probeMode << "\n";
        return 2;
    }

    if (!benchMode && outPath.empty())
    {
        std::cerr << "--out <path.f64> is required\n";
        return 2;
    }

    const auto events = parseEvents(eventsStr);
    const int totalSamples = static_cast<int>(std::llround(dur * sr));

    KE310Engine eng;
    const auto tPrep0 = std::chrono::steady_clock::now();
    eng.prepare(sr);
    eng.applyState(st);
    const double prepareMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tPrep0).count();

    std::vector<double> mixOut(static_cast<std::size_t>(totalSamples));
    std::vector<double> rotorOut(static_cast<std::size_t>(totalSamples));
    std::vector<double> statOut(static_cast<std::size_t>(totalSamples));
    std::vector<double> blockTimesMs;
    if (benchMode)
    {
        blockTimesMs.reserve(static_cast<std::size_t>(totalSamples / std::max(1, blockSize) + events.size() + 16));
    }

    std::size_t evIdx = 0;
    int pos = 0;
    double wallMs = 0.0;
    const double budgetMs = (static_cast<double>(blockSize) / sr) * 1000.0;
    int xrunBlocks = 0;

    while (pos < totalSamples)
    {
        const double tCur = static_cast<double>(pos) / sr;
        const auto tBlk0 = benchMode ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        while (evIdx < events.size() && events[evIdx].timeS <= tCur + 1e-9)
        {
            const auto& e = events[evIdx++];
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
        if (evIdx < events.size())
        {
            nextEvSample = std::min(totalSamples,
                                    std::max(pos + 1, static_cast<int>(std::llround(events[evIdx].timeS * sr))));
        }
        const int nBlk = std::min({blockSize, nextEvSample - pos, totalSamples - pos});
        eng.processBlock(nBlk, mixOut.data() + pos, rotorOut.data() + pos, statOut.data() + pos);
        if (benchMode)
        {
            const double dtMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tBlk0).count();
            wallMs += dtMs;
            if (nBlk == blockSize)
            {
                blockTimesMs.push_back(dtMs);
                if (dtMs > budgetMs)
                {
                    ++xrunBlocks;
                }
            }
        }
        pos += nBlk;
    }

    if (benchMode)
    {
        std::sort(blockTimesMs.begin(), blockTimesMs.end());
        const auto pctAt = [&](double p) -> double
        {
            if (blockTimesMs.empty()) return 0.0;
            const std::size_t idx = std::min(blockTimesMs.size() - 1,
                static_cast<std::size_t>(std::floor(p * static_cast<double>(blockTimesMs.size() - 1))));
            return blockTimesMs[idx];
        };
        double sumMs = 0.0;
        for (double v : blockTimesMs) sumMs += v;
        const double meanMs = blockTimesMs.empty() ? 0.0 : (sumMs / static_cast<double>(blockTimesMs.size()));
        const double maxMs = blockTimesMs.empty() ? 0.0 : blockTimesMs.back();
        const double rtf = (wallMs * 1e-3) / std::max(1e-9, dur);
        std::cout << std::fixed << std::setprecision(4)
                  << "{"
                  << "\"sr\":" << sr << ","
                  << "\"block_size\":" << blockSize << ","
                  << "\"dur_s\":" << dur << ","
                  << "\"num_blocks\":" << blockTimesMs.size() << ","
                  << "\"block_budget_ms\":" << budgetMs << ","
                  << "\"prepare_ms\":" << prepareMs << ","
                  << "\"wall_ms\":" << wallMs << ","
                  << "\"rtf\":" << rtf << ","
                  << "\"realtime_headroom_x\":" << (rtf > 1e-9 ? (1.0 / rtf) : 0.0) << ","
                  << "\"block_mean_ms\":" << meanMs << ","
                  << "\"block_p95_ms\":" << pctAt(0.95) << ","
                  << "\"block_p99_ms\":" << pctAt(0.99) << ","
                  << "\"block_max_ms\":" << maxMs << ","
                  << "\"max_block_pct_budget\":" << (100.0 * maxMs / std::max(1e-9, budgetMs)) << ","
                  << "\"xrun_blocks\":" << xrunBlocks
                  << "}\n";
    }

    if (outPath.empty())
    {
        return 0;
    }

    std::ofstream ofs(outPath, std::ios::binary);
    if (!ofs)
    {
        std::cerr << "Failed to open output file: " << outPath << "\n";
        return 1;
    }
    ofs.write(reinterpret_cast<const char*>(mixOut.data()), static_cast<std::streamsize>(mixOut.size() * sizeof(double)));
    ofs.write(reinterpret_cast<const char*>(rotorOut.data()), static_cast<std::streamsize>(rotorOut.size() * sizeof(double)));
    ofs.write(reinterpret_cast<const char*>(statOut.data()), static_cast<std::streamsize>(statOut.size() * sizeof(double)));
    ofs.close();
    return 0;
}
