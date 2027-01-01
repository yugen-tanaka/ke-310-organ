#include "plugin/FactoryPresets.hpp"
#include "plugin/PluginEditor.hpp"
#include "plugin/PluginParams.hpp"
#include "plugin/PluginProcessor.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <memory>

namespace
{

using namespace ke310::plugin;

void setParamUnnorm(juce::AudioProcessorValueTreeState& apvts, const char* id, float unnormalizedValue)
{
    auto* p = apvts.getParameter(id);
    REQUIRE(p != nullptr);
    p->setValueNotifyingHost(p->convertTo0to1(unnormalizedValue));
}

float busRms(const juce::AudioProcessor& proc, const juce::AudioBuffer<float>& buf, int busIdx)
{
    const auto busBuf = proc.getBusBuffer(const_cast<juce::AudioBuffer<float>&>(buf), false, busIdx);
    return (busBuf.getNumChannels() > 0) ? busBuf.getRMSLevel(0, 0, buf.getNumSamples()) : 0.0f;
}

class MockOrganPlayHead final : public juce::AudioPlayHead
{
public:
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying(playing);
        info.setBpm(bpm);
        info.setPpqPosition(ppq);
        return info;
    }

    bool playing = false;
    double bpm = 120.0;
    double ppq = 0.0;
};

struct EditorDeleter
{
    juce::AudioProcessor* processor = nullptr;
    void operator()(juce::AudioProcessorEditor* ed) const noexcept
    {
        if (ed != nullptr)
        {
            if (processor != nullptr)
            {
                processor->editorBeingDeleted(ed);
            }
            delete ed;
        }
    }
};

using ScopedEditor = std::unique_ptr<juce::AudioProcessorEditor, EditorDeleter>;

ScopedEditor makeScopedEditor(juce::AudioProcessor& proc)
{
    return ScopedEditor(proc.createEditorAndMakeActive(), EditorDeleter{&proc});
}

} // namespace

TEST_CASE("Plugin 1. 3-stereo-bus multi-out separation and ENSEMBLE routing", "[plugin][buses]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    KE310AudioProcessor proc;

    REQUIRE(proc.getBusCount(false) == 4);
    REQUIRE(proc.getChannelCountOfBus(false, 0) == 2);
    REQUIRE(proc.getChannelCountOfBus(false, 1) == 2);
    REQUIRE(proc.getChannelCountOfBus(false, 2) == 2);
    REQUIRE(proc.getChannelCountOfBus(false, 3) == 2);

    proc.prepareToPlay(48000.0, 512);
    auto& apvts = proc.apvts();

    // Activate Rotor voice (UPPER TIBIA 8') + Stationary voice (UPPER CLARINET 8'), ENSEMBLE OFF
    setParamUnnorm(apvts, param_ids::upperTibia8, 1.0f);
    setParamUnnorm(apvts, param_ids::upperClarinet8, 0.0f);
    setParamUnnorm(apvts, param_ids::ensemble, 0.0f);

    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
    juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
    proc.processBlock(buf, midi);
    midi.clear();
    proc.processBlock(buf, midi);

    // Pure TIBIA 8': present on Main (Bus 0) & Rotor (Bus 1), silent on Stationary (Bus 2)
    REQUIRE(busRms(proc, buf, 0) > 0.005f);
    REQUIRE(busRms(proc, buf, 1) > 0.005f);
    REQUIRE(busRms(proc, buf, 2) < 1e-6f);

    // Now switch to Stationary voice (CLARINET 8' only) with ENSEMBLE OFF
    setParamUnnorm(apvts, param_ids::upperTibia8, 0.0f);
    setParamUnnorm(apvts, param_ids::upperClarinet8, 1.0f);
    for (int i = 0; i < 4; ++i)
    {
        proc.processBlock(buf, midi);
    }
    REQUIRE(busRms(proc, buf, 1) < 1e-5f);
    REQUIRE(busRms(proc, buf, 2) > 0.002f);

    // Toggle ENSEMBLE ON: Stationary folds into Rotor, Bus 2 goes silent!
    setParamUnnorm(apvts, param_ids::ensemble, 1.0f);
    proc.processBlock(buf, midi);
    REQUIRE(busRms(proc, buf, 1) > 0.002f);
    REQUIRE(busRms(proc, buf, 2) < 1e-6f);
    REQUIRE(busRms(proc, buf, 0) == Catch::Approx(busRms(proc, buf, 1)).margin(0.01f));
}

TEST_CASE("Plugin 2. User-selectable Upper/Lower/Pedal MIDI channels & stuck-note protection", "[plugin][midi]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    KE310AudioProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    auto& apvts = proc.apvts();

    // Assign custom channels: Upper=Ch 4, Lower=Ch 9, Pedal=Ch 15
    setParamUnnorm(apvts, param_ids::upperMidiCh, 4.0f);
    setParamUnnorm(apvts, param_ids::lowerMidiCh, 9.0f);
    setParamUnnorm(apvts, param_ids::pedalMidiCh, 15.0f);
    REQUIRE(apvts.getParameter(param_ids::upperMidiCh)->getCurrentValueAsText() == "Ch 4");
    REQUIRE(apvts.getParameter(param_ids::lowerMidiCh)->getCurrentValueAsText() == "Ch 9");
    REQUIRE(apvts.getParameter(param_ids::pedalMidiCh)->getCurrentValueAsText() == "Ch 15");

    // Configure distinct audible voices on Lower (DIAPASON -> Stationary) and Pedal (BOURDON -> Stationary)
    setParamUnnorm(apvts, param_ids::upperTibia8, 1.0f);
    setParamUnnorm(apvts, param_ids::lowerDiapason8, 1.0f);
    setParamUnnorm(apvts, param_ids::pedalBourdon16, 1.0f);

    juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);

    // 1) Unassigned channel (Ch 12, neither organ nor Ch 10 GM drums) must be ignored cleanly
    {
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(12, 60, 1.0f), 0);
        proc.processBlock(buf, midi);
        REQUIRE(busRms(proc, buf, 0) < 1e-6f);
    }

    // 2) Ch 9 triggers Lower Diapason (Stationary only)
    {
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(9, 48, 1.0f), 0);
        proc.processBlock(buf, midi);
        REQUIRE(proc.activeLowerNotes() == 1);
        REQUIRE(proc.activeUpperNotes() == 0);
        REQUIRE(busRms(proc, buf, 1) < 1e-6f);
        REQUIRE(busRms(proc, buf, 2) > 0.002f);

        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(9, 48), 0);
        for (int b = 0; b < 10; ++b)
        {
            proc.processBlock(buf, midi);
            midi.clear();
        }
    }

    // 3) Ch 15 triggers Pedal Bourdon (low-note monophonic)
    {
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(15, 36, 1.0f), 0);
        proc.processBlock(buf, midi);
        REQUIRE(proc.activePedalMidi() == 36);
        REQUIRE(busRms(proc, buf, 2) > 0.002f);

        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(15, 36), 0);
        for (int b = 0; b < 30; ++b)
        {
            proc.processBlock(buf, midi);
            midi.clear();
        }
    }

    // 4) Hold Upper C4 on Ch 4, then switch upper_midi_ch -> Ch 11 while key is still held: must NOT stick!
    {
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(4, 60, 1.0f), 0);
        proc.processBlock(buf, midi);
        REQUIRE(proc.activeUpperNotes() == 1);
        REQUIRE(busRms(proc, buf, 1) > 0.005f);

        setParamUnnorm(apvts, param_ids::upperMidiCh, 11.0f);
        midi.clear();
        for (int b = 0; b < 25; ++b)
        {
            proc.processBlock(buf, midi);
        }
        REQUIRE(proc.activeUpperNotes() == 0);
        REQUIRE(busRms(proc, buf, 1) < 1e-4f);
    }
}

TEST_CASE("Plugin 3. Sample-accurate MIDI CC#11 Expression & CC#64 Knee Sustainer", "[plugin][midi][cc]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    KE310AudioProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    auto& apvts = proc.apvts();

    setParamUnnorm(apvts, param_ids::upperTibia8, 1.0f);
    setParamUnnorm(apvts, param_ids::upperSustainTime, 0.55f);

    juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);

    // Trigger note + hold sustain pedal (CC#64 = 127) on Ch 1
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 10);
    proc.processBlock(buf, midi);

    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    for (int b = 0; b < 20; ++b) // ~213 ms after Note-Off -> should still ring because CC#64 is down!
    {
        proc.processBlock(buf, midi);
        midi.clear();
    }
    const float sustainedRms = busRms(proc, buf, 0);
    REQUIRE(sustainedRms > 0.002f);

    // Apply Expression CC#11 = 32 (~0.25) -> output attenuates smoothly
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 11, 32), 0);
    for (int b = 0; b < 4; ++b)
    {
        proc.processBlock(buf, midi);
        midi.clear();
    }
    REQUIRE(busRms(proc, buf, 0) < sustainedRms * 0.45f);
}

TEST_CASE("Plugin 4. 28 Official Manual Registration Presets & XML state save/restore", "[plugin][state]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    KE310AudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    auto& apvts = proc.apvts();

    REQUIRE(proc.getNumPrograms() == 28);
    REQUIRE(proc.getProgramName(0) == "01. Jazz No.1 (Slow Tempo)");
    REQUIRE(proc.getProgramName(27) == "28. Surf");

    // Verify REPEAT RATE parameter range matches exp58 [0.0, 1.0]
    const auto* repParam = apvts.getParameter(param_ids::repeatRate);
    REQUIRE(repParam != nullptr);
    const auto& repRange = repParam->getNormalisableRange();
    REQUIRE(repRange.start == Catch::Approx(0.0f).margin(1e-5f));
    REQUIRE(repRange.end == Catch::Approx(1.0f).margin(1e-5f));

    // Customize user MIDI channels BEFORE cycling factory presets
    setParamUnnorm(apvts, param_ids::upperMidiCh, 6.0f);
    setParamUnnorm(apvts, param_ids::lowerMidiCh, 7.0f);
    setParamUnnorm(apvts, param_ids::pedalMidiCh, 8.0f);

    juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 256);
    for (int p = 0; p < proc.getNumPrograms(); ++p)
    {
        proc.setCurrentProgram(p);
        REQUIRE(proc.getCurrentProgram() == p);
        REQUIRE(proc.getProgramName(p).isNotEmpty());
        // Verify MIDI channels were NOT clobbered by factory preset changes!
        REQUIRE(apvts.getParameter(param_ids::upperMidiCh)->getCurrentValueAsText() == "Ch 6");
        REQUIRE(apvts.getParameter(param_ids::lowerMidiCh)->getCurrentValueAsText() == "Ch 7");
        REQUIRE(apvts.getParameter(param_ids::pedalMidiCh)->getCurrentValueAsText() == "Ch 8");

        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(6, 60, 1.0f), 0);
        proc.processBlock(buf, midi);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(6, 60), 0);
        proc.processBlock(buf, midi);
    }

    // Save preset 27 ("28. Surf") + custom MIDI channels, mutate state, then restore!
    proc.setCurrentProgram(27);
    REQUIRE(apvts.getParameter(param_ids::presetMarimba)->getValue() > 0.5f);
    REQUIRE(apvts.getParameter(param_ids::upperSustain)->getValue() > 0.5f);

    juce::MemoryBlock stateBlob;
    proc.getStateInformation(stateBlob);
    REQUIRE(stateBlob.getSize() > 100);

    proc.setCurrentProgram(0);
    setParamUnnorm(apvts, param_ids::upperMidiCh, 1.0f);
    REQUIRE(apvts.getParameter(param_ids::presetMarimba)->getValue() < 0.5f);
    REQUIRE(apvts.getParameter(param_ids::upperSustain)->getValue() < 0.5f);

    proc.setStateInformation(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
    REQUIRE(proc.getCurrentProgram() == 27);
    REQUIRE(apvts.getParameter(param_ids::presetMarimba)->getValue() > 0.5f);
    REQUIRE(apvts.getParameter(param_ids::upperSustain)->getValue() > 0.5f);
    REQUIRE(apvts.getParameter(param_ids::upperMidiCh)->getCurrentValueAsText() == "Ch 6");
    REQUIRE(apvts.getParameter(param_ids::lowerMidiCh)->getCurrentValueAsText() == "Ch 7");
    REQUIRE(apvts.getParameter(param_ids::pedalMidiCh)->getCurrentValueAsText() == "Ch 8");
}

TEST_CASE("Plugin 5. Custom KE-310 Retro GUI Editor instantiation, APVTS sync & screenshot export", "[plugin][gui]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    KE310AudioProcessor proc;
    proc.prepareToPlay(48000.0, 512);

    // Load 20. Theatre Organ and play a 3-manual chord so all buses & meters light up
    proc.setCurrentProgram(19);
    REQUIRE(proc.getProgramName(19) == "20. Theatre Organ");

    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 64, 1.0f), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 67, 1.0f), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 72, 1.0f), 0);
    midi.addEvent(juce::MidiMessage::noteOn(2, 48, 1.0f), 0);
    midi.addEvent(juce::MidiMessage::noteOn(2, 52, 1.0f), 0);
    midi.addEvent(juce::MidiMessage::noteOn(3, 36, 1.0f), 0);

    juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
    for (int i = 0; i < 4; ++i)
    {
        proc.processBlock(buf, midi);
        midi.clear();
    }

    REQUIRE(proc.activeUpperNotes() == 4);
    REQUIRE(proc.activeLowerNotes() == 2);
    REQUIRE(proc.activePedalMidi() == 36);
    REQUIRE(proc.mainBusRms() > 0.002f);
    REQUIRE(proc.rotorBusRms() > 0.002f);
    REQUIRE(proc.stationaryBusRms() > 0.002f);

    auto editor = makeScopedEditor(proc);
    REQUIRE(editor != nullptr);
    auto* organEditor = dynamic_cast<KE310AudioProcessorEditor*>(editor.get());
    REQUIRE(organEditor != nullptr);
    REQUIRE(organEditor->getWidth() == 1200);
    REQUIRE(organEditor->getHeight() == 760);
    REQUIRE(organEditor->getNumChildComponents() > 50);
    REQUIRE(!organEditor->isSettingsVisible());
    REQUIRE(organEditor->rhythmPanel().isVisible());
    REQUIRE(organEditor->rhythmPanel().rhythmStartButton().isVisible());
    REQUIRE(organEditor->rhythmPanel().rhythmStopButton().isVisible());
    REQUIRE(organEditor->rhythmPanel().rhythmStartButton().getWidth() >= 26);
    REQUIRE(organEditor->rhythmPanel().rhythmStopButton().getWidth() >= 26);
    REQUIRE(organEditor->rhythmPanel().getLocalBounds().contains(organEditor->rhythmPanel().rhythmStartButton().getBounds()));
    REQUIRE(organEditor->rhythmPanel().getLocalBounds().contains(organEditor->rhythmPanel().rhythmStopButton().getBounds()));
    auto checkEmbeddedControlsLayout = [&](const char* label)
    {
        INFO("Layout check at " << label);
        auto& rp = organEditor->rhythmPanel();
        const auto rpBounds = rp.getLocalBounds();
        std::vector<juce::Component*> controls = {
            &rp.ecbVolumeSlider(),
            &rp.ecbPianoButton(),
            &rp.ecbBanjoButton(),
            &rp.ecbBass15Button(),
            &rp.ecbBassPatternButton(),
            &rp.ecbConstantButton(),
            &rp.ecbMemoryButton(),
            &rp.ecbModeButton(),
            &rp.ecbEnableButton(),
            &rp.ecbSeventhBarButton(),
            &rp.breakButton(),
            &rp.variationSquareButton(),
            &rp.rhythmButton(),
            &rp.rhythmStartButton(),
            &rp.rhythmStopButton(),
            &rp.multiPatternButton()
        };
        for (std::size_t i = 0; i < controls.size(); ++i)
        {
            REQUIRE(controls[i]->isVisible());
            REQUIRE(!controls[i]->getBounds().isEmpty());
            REQUIRE(rpBounds.contains(controls[i]->getBounds()));
            for (std::size_t j = i + 1; j < controls.size(); ++j)
            {
                REQUIRE_FALSE(controls[i]->getBounds().intersects(controls[j]->getBounds()));
            }
        }
        REQUIRE(rp.ecbPianoButton().getWidth() >= 28);
        REQUIRE(rp.ecbEnableButton().getWidth() >= 28);
        REQUIRE(rp.ecbSeventhBarButton().getWidth() >= 90);
        REQUIRE(rp.ecbSeventhBarButton().getHeight() >= 30);
    };
    checkEmbeddedControlsLayout("1200x760");
    {
        auto& rp = organEditor->rhythmPanel();
        const std::array<ke310::ui::PatternPushButton*, 8> ecbBtnsBefore = {
            &rp.ecbPianoButton(),
            &rp.ecbBanjoButton(),
            &rp.ecbBass15Button(),
            &rp.ecbBassPatternButton(),
            &rp.ecbConstantButton(),
            &rp.ecbMemoryButton(),
            &rp.ecbModeButton(),
            &rp.ecbEnableButton()
        };
        std::array<juce::Rectangle<int>, 8> ecbBoundsBefore{};
        for (std::size_t i = 0; i < ecbBtnsBefore.size(); ++i)
        {
            ecbBoundsBefore[i] = ecbBtnsBefore[i]->getBounds();
        }
        for (int tick = 0; tick < 5; ++tick)
        {
            rp.tickTimerForTest();
        }
        const std::array<ke310::ui::PatternPushButton*, 8> ecbBtnsAfter = {
            &rp.ecbPianoButton(),
            &rp.ecbBanjoButton(),
            &rp.ecbBass15Button(),
            &rp.ecbBassPatternButton(),
            &rp.ecbConstantButton(),
            &rp.ecbMemoryButton(),
            &rp.ecbModeButton(),
            &rp.ecbEnableButton()
        };
        for (std::size_t i = 0; i < ecbBtnsAfter.size(); ++i)
        {
            REQUIRE(ecbBtnsAfter[i] == ecbBtnsBefore[i]);
            REQUIRE(ecbBtnsAfter[i]->getBounds() == ecbBoundsBefore[i]);
        }
        checkEmbeddedControlsLayout("1200x760 after timer ticks");
        REQUIRE(rp.ecbVolumeSlider().getTextFromValue(0.85) == "85%");
    }
    REQUIRE(TelemetryDisplay::formatVoiceText(0, 0, -1) == "UP:0   LO:0   PED:--");
    REQUIRE(TelemetryDisplay::formatVoiceText(4, 2, 36) == "UP:4   LO:2   PED:C2");

    // Render Main Organ + Embedded Rhythmbox view offscreen at default resolution
    juce::Image img(juce::Image::ARGB, organEditor->getWidth(), organEditor->getHeight(), true);
    {
        juce::Graphics g(img);
        organEditor->paintEntireComponent(g, true);
    }
    REQUIRE(!img.isNull());
    REQUIRE(img.getPixelAt(20, 20) != img.getPixelAt(20, 110));
    REQUIRE(img.getPixelAt(20, 110) != img.getPixelAt(200, 250));
    REQUIRE(img.getPixelAt(20, 110) != img.getPixelAt(200, 420));

    // Export main & Settings screenshots when KE310_SCREENSHOT_DIR is set or research/reports exists
    juce::File screenshotDir;
    if (const auto envDir = juce::SystemStats::getEnvironmentVariable("KE310_SCREENSHOT_DIR", {}); envDir.isNotEmpty())
    {
        screenshotDir = juce::File(envDir);
    }
    else
    {
        juce::File probeDir = juce::File::getCurrentWorkingDirectory();
        for (int depth = 0; depth < 4; ++depth)
        {
            auto candidate = probeDir.getChildFile("research/reports/figures");
            if (candidate.getParentDirectory().isDirectory())
            {
                screenshotDir = candidate;
                break;
            }
            probeDir = probeDir.getParentDirectory();
        }
    }

    auto exportPng = [&](const juce::String& fileName, const juce::Image& srcImg)
    {
        if (screenshotDir == juce::File())
        {
            return;
        }
        screenshotDir.createDirectory();
        auto outPng = screenshotDir.getChildFile(fileName);
        outPng.deleteFile();
        juce::FileOutputStream stream(outPng);
        REQUIRE(stream.openedOk());
        juce::PNGImageFormat pngFormat;
        REQUIRE(pngFormat.writeImageToStream(srcImg, stream));
        stream.flush();
        REQUIRE(outPng.existsAsFile());
        REQUIRE(outPng.getSize() > 20000);
    };

    exportPng("08_ke310_plugin_gui.png", img);

    // Toggle Settings view ON via Gear button state, keep upper knobs & tone levers visible
    organEditor->setSettingsVisible(true);
    REQUIRE(organEditor->isSettingsVisible());
    REQUIRE(!organEditor->rhythmPanel().isVisible());
    juce::Image settingsImg(juce::Image::ARGB, organEditor->getWidth(), organEditor->getHeight(), true);
    {
        juce::Graphics sg(settingsImg);
        organEditor->paintEntireComponent(sg, true);
    }
    REQUIRE(!settingsImg.isNull());
    exportPng("09_ke310_plugin_settings_gui.png", settingsImg);

    // Verify dynamic resizing down to 1000x640 minimum in both Main and Settings views
    organEditor->setSettingsVisible(false);
    organEditor->setSize(1000, 640);
    REQUIRE(organEditor->getWidth() == 1000);
    REQUIRE(organEditor->getHeight() == 640);
    REQUIRE(organEditor->rhythmPanel().rhythmStartButton().getWidth() >= 26);
    REQUIRE(organEditor->rhythmPanel().rhythmStopButton().getWidth() >= 26);
    REQUIRE(organEditor->rhythmPanel().getLocalBounds().contains(organEditor->rhythmPanel().rhythmStartButton().getBounds()));
    REQUIRE(organEditor->rhythmPanel().getLocalBounds().contains(organEditor->rhythmPanel().rhythmStopButton().getBounds()));
    checkEmbeddedControlsLayout("1000x640");
    juce::Image resizedMainImg(juce::Image::ARGB, organEditor->getWidth(), organEditor->getHeight(), true);
    {
        juce::Graphics rg(resizedMainImg);
        organEditor->paintEntireComponent(rg, true);
    }
    REQUIRE(!resizedMainImg.isNull());
    exportPng("08b_ke310_plugin_gui_1000x640.png", resizedMainImg);

    organEditor->setSettingsVisible(true);
    juce::Image resizedSettingsImg(juce::Image::ARGB, organEditor->getWidth(), organEditor->getHeight(), true);
    {
        juce::Graphics rsg(resizedSettingsImg);
        organEditor->paintEntireComponent(rsg, true);
    }
    REQUIRE(!resizedSettingsImg.isNull());

    editor.reset();
}

TEST_CASE("Plugin 6. Built-in Hornless Rotary Speaker switches, stereo bus routing & custom speed persistence", "[plugin][rotary]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    KE310AudioProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    auto& apvts = proc.apvts();

    const auto* chorusParam = apvts.getParameter(param_ids::rotaryChorus);
    const auto* tremParam = apvts.getParameter(param_ids::rotaryTremolo);
    const auto* slowParam = apvts.getParameter(param_ids::rotarySlowHz);
    const auto* fastParam = apvts.getParameter(param_ids::rotaryFastHz);
    REQUIRE(chorusParam != nullptr);
    REQUIRE(tremParam != nullptr);
    REQUIRE(slowParam != nullptr);
    REQUIRE(fastParam != nullptr);

    REQUIRE(chorusParam->getValue() < 0.5f);
    REQUIRE(tremParam->getValue() < 0.5f);
    REQUIRE(slowParam->convertFrom0to1(slowParam->getValue()) == Catch::Approx(0.80f).margin(1e-3f));
    REQUIRE(fastParam->convertFrom0to1(fastParam->getValue()) == Catch::Approx(6.00f).margin(1e-3f));
    REQUIRE(slowParam->getNormalisableRange().start == Catch::Approx(0.30f).margin(1e-5f));
    REQUIRE(slowParam->getNormalisableRange().end == Catch::Approx(1.80f).margin(1e-5f));
    REQUIRE(fastParam->getNormalisableRange().start == Catch::Approx(3.50f).margin(1e-5f));
    REQUIRE(fastParam->getNormalisableRange().end == Catch::Approx(8.50f).margin(1e-5f));

    auto busStereoDiff = [&](const juce::AudioBuffer<float>& buf, int busIdx) -> std::pair<float, float>
    {
        const auto b = proc.getBusBuffer(const_cast<juce::AudioBuffer<float>&>(buf), false, busIdx);
        const int n = buf.getNumSamples();
        const float* l = b.getReadPointer(0);
        const float* r = b.getReadPointer(1);
        double sq = 0.0;
        float maxDiff = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float d = std::abs(l[i] - r[i]);
            maxDiff = std::max(maxDiff, d);
            sq += static_cast<double>(d) * static_cast<double>(d);
        }
        return {maxDiff, static_cast<float>(std::sqrt(sq / static_cast<double>(n)))};
    };

    // 1) Play Rotor (TIBIA 8') + Stationary (CLARINET 8') with CHORUS/TREMOLO OFF -> dry mono L == R
    setParamUnnorm(apvts, param_ids::upperTibia8, 1.0f);
    setParamUnnorm(apvts, param_ids::upperClarinet8, 1.0f);
    setParamUnnorm(apvts, param_ids::ensemble, 0.0f);

    juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
    proc.processBlock(buf, midi);
    midi.clear();
    proc.processBlock(buf, midi);

    REQUIRE(busRms(proc, buf, 1) > 0.005f);
    REQUIRE(busRms(proc, buf, 2) > 0.002f);
    REQUIRE(busStereoDiff(buf, 1).first == 0.0f);
    REQUIRE(busStereoDiff(buf, 2).first == 0.0f);
    REQUIRE(proc.rotarySpeedHz() == 0.0f);

    // 2) Engage TREMOLO=ON for ~2.0 s -> speed climbs > 4.5 Hz, Main & Rotor become true stereo, Stationary stays dry
    setParamUnnorm(apvts, param_ids::rotaryTremolo, 1.0f);
    for (int b = 0; b < 188; ++b)
    {
        proc.processBlock(buf, midi);
    }
    REQUIRE(proc.rotarySpeedHz() > 4.5f);
    REQUIRE(busStereoDiff(buf, 0).second > 1.0e-3f);
    REQUIRE(busStereoDiff(buf, 1).second > 1.0e-3f);
    REQUIRE(busStereoDiff(buf, 2).first < 1.0e-6f);

    // 3) User Slow/Fast speed calibration persists across Official Manual P.22 preset switches
    setParamUnnorm(apvts, param_ids::rotarySlowHz, 1.25f);
    setParamUnnorm(apvts, param_ids::rotaryFastHz, 7.20f);

    proc.setCurrentProgram(0); // 01. Jazz No.1 -> TREMOLO
    REQUIRE(chorusParam->getValue() < 0.5f);
    REQUIRE(tremParam->getValue() > 0.5f);

    proc.setCurrentProgram(1); // 02. Jazz No.2 -> CHORUS
    REQUIRE(chorusParam->getValue() > 0.5f);
    REQUIRE(tremParam->getValue() < 0.5f);

    proc.setCurrentProgram(7); // 08. Mambo -> Brake (both OFF)
    REQUIRE(chorusParam->getValue() < 0.5f);
    REQUIRE(tremParam->getValue() < 0.5f);

    REQUIRE(slowParam->convertFrom0to1(slowParam->getValue()) == Catch::Approx(1.25f).margin(1e-2f));
    REQUIRE(fastParam->convertFrom0to1(fastParam->getValue()) == Catch::Approx(7.20f).margin(1e-2f));

    // 4) State save/restore preserves rotary switches and custom speeds
    setParamUnnorm(apvts, param_ids::rotaryChorus, 1.0f);
    setParamUnnorm(apvts, param_ids::rotaryTremolo, 1.0f);
    juce::MemoryBlock saved;
    proc.getStateInformation(saved);

    setParamUnnorm(apvts, param_ids::rotaryChorus, 0.0f);
    setParamUnnorm(apvts, param_ids::rotaryTremolo, 0.0f);
    setParamUnnorm(apvts, param_ids::rotarySlowHz, 0.55f);
    setParamUnnorm(apvts, param_ids::rotaryFastHz, 4.50f);

    proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    REQUIRE(chorusParam->getValue() > 0.5f);
    REQUIRE(tremParam->getValue() > 0.5f);
    REQUIRE(slowParam->convertFrom0to1(slowParam->getValue()) == Catch::Approx(1.25f).margin(1e-2f));
    REQUIRE(fastParam->convertFrom0to1(fastParam->getValue()) == Catch::Approx(7.20f).margin(1e-2f));
}

TEST_CASE("Plugin 7. Embedded KE Rhythmbox RHYTHM synchro-start, BREAK gate, ENSEMBLE bypass & GM MIDI", "[plugin][rhythmbox]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    KE310AudioProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    auto& apvts = proc.apvts();

    // Silence organ tone voices so we isolate Rhythmbox routing and gating behavior cleanly
    setParamUnnorm(apvts, param_ids::upperTibia8, 0.0f);
    setParamUnnorm(apvts, param_ids::organSilent, 1.0f);
    setParamUnnorm(apvts, param_ids::ensemble, 1.0f);

    REQUIRE(apvts.getParameter(ke310::rhythmbox_plugin::param_ids::rbMidiCh)->getCurrentValueAsText() == "Ch 10");

    juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
    juce::MidiBuffer midi;

    // 1) RHYTHM armed (ROCK I active), BREAK OFF: Upper C4 & Lower C6 (MIDI 84 > C5) must NOT trigger rhythm
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 1.0f);
    setParamUnnorm(apvts, param_ids::rbBreak, 0.0f);
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbSyncMode, 0.0f); // Internal 106.8 BPM

    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);  // Upper C4
    midi.addEvent(juce::MidiMessage::noteOn(2, 73, 1.0f), 5);  // Lower C#5 (just above C2..C5)
    midi.addEvent(juce::MidiMessage::noteOn(2, 84, 1.0f), 10); // Lower C6 (outside C2..C5)
    proc.processBlock(buf, midi);
    REQUIRE(!proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(busRms(proc, buf, 0) < 1e-6f);
    REQUIRE(busRms(proc, buf, 2) < 1e-6f);
    REQUIRE(busRms(proc, buf, 3) < 1e-6f);

    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    midi.addEvent(juce::MidiMessage::noteOff(2, 73), 0);
    midi.addEvent(juce::MidiMessage::noteOff(2, 84), 0);
    proc.processBlock(buf, midi);

    // 2) Lower C2 (MIDI 36, lower edge of C2..C5) triggers synchro-start and latches rhythm ON
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOn(2, 36, 1.0f), 0);
    proc.processBlock(buf, midi);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(busRms(proc, buf, 0) > 0.005f); // Main Mix receives Stationary post-ensemble rhythm
    REQUIRE(busRms(proc, buf, 1) < 1e-6f);  // ENSEMBLE ON, yet Rotor Out stays completely clean!
    REQUIRE(busRms(proc, buf, 2) > 0.005f); // Stationary Out carries rhythm in Mode 0
    REQUIRE(busRms(proc, buf, 3) < 1e-6f);  // Dedicated Rhythm Out stays silent in Mode 0

    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(2, 36), 0);
    proc.processBlock(buf, midi);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);

    // Turn RHYTHM OFF -> stops immediately
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 0.0f);
    midi.clear();
    proc.processBlock(buf, midi);
    REQUIRE(!proc.readRhythmTelemetry().lamp.isRunning);

    // Let percussion decay out before testing BREAK gate
    for (int i = 0; i < 60; ++i)
    {
        proc.processBlock(buf, midi);
    }

    // 3) BREAK ON + RHYTHM ON: plays ONLY while Pedal (C2..C3) or Lower (C2..C5) is held, restarting from Beat 1 (step 0)
    setParamUnnorm(apvts, param_ids::rbBreak, 1.0f);
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 1.0f);
    proc.processBlock(buf, midi);
    REQUIRE(!proc.readRhythmTelemetry().lamp.isRunning);

    midi.addEvent(juce::MidiMessage::noteOn(3, 36, 1.0f), 0); // Pedal C2
    proc.processBlock(buf, midi);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(proc.readRhythmTelemetry().lamp.currentStep == 0);
    midi.clear();
    for (int b = 0; b < 25; ++b)
    {
        proc.processBlock(buf, midi);
    }
    REQUIRE(proc.readRhythmTelemetry().lamp.currentStep > 0);

    // Release Pedal C2 -> stops immediately and resets back to Beat 1 on next press
    midi.addEvent(juce::MidiMessage::noteOff(3, 36), 0);
    proc.processBlock(buf, midi);
    REQUIRE(!proc.readRhythmTelemetry().lamp.isRunning);
    midi.clear();
    for (int b = 0; b < 40; ++b)
    {
        proc.processBlock(buf, midi);
    }

    midi.addEvent(juce::MidiMessage::noteOn(3, 48, 1.0f), 0); // Pedal C3 (upper edge of Pedal)
    proc.processBlock(buf, midi);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(proc.readRhythmTelemetry().lamp.currentStep == 0);
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(3, 48), 0);
    proc.processBlock(buf, midi);
    REQUIRE(!proc.readRhythmTelemetry().lamp.isRunning);
    midi.clear();
    for (int b = 0; b < 40; ++b)
    {
        proc.processBlock(buf, midi);
    }

    midi.addEvent(juce::MidiMessage::noteOn(2, 72, 1.0f), 0); // Lower C5 (upper edge of C2..C5)
    proc.processBlock(buf, midi);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(proc.readRhythmTelemetry().lamp.currentStep == 0);

    // 4) Output Routing Modes 1 (Rhythm Out + Main) and 2 (Rhythm Out Isolated)
    setParamUnnorm(apvts, param_ids::rbOutputBus, 1.0f);
    midi.clear();
    proc.processBlock(buf, midi);
    REQUIRE(busRms(proc, buf, 0) > 0.002f);
    REQUIRE(busRms(proc, buf, 2) < 1e-6f);
    REQUIRE(busRms(proc, buf, 3) > 0.002f);

    setParamUnnorm(apvts, param_ids::rbOutputBus, 2.0f);
    proc.processBlock(buf, midi);
    REQUIRE(busRms(proc, buf, 0) < 1e-6f);
    REQUIRE(busRms(proc, buf, 2) < 1e-6f);
    REQUIRE(busRms(proc, buf, 3) > 0.002f);

    // Release key and stop sequencer cleanly before GM MIDI & state persistence test
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(2, 72), 0);
    midi.addEvent(juce::MidiMessage::allNotesOff(2), 0);
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 0.0f);
    proc.processBlock(buf, midi);
    midi.clear();
    for (int b = 0; b < 80; ++b)
    {
        proc.processBlock(buf, midi);
    }

    // 5) GM MIDI direct drum trigger on Ch 10 vs Ch 12 vs Off (index 17)
    {
        juce::MidiBuffer gmMidi;
        gmMidi.addEvent(juce::MidiMessage::noteOn(10, 36, 1.0f), 0);
        proc.processBlock(buf, gmMidi);
        REQUIRE(busRms(proc, buf, 3) > 0.01f);

        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbMidiCh, 17.0f); // Off (Disabled)
        for (int b = 0; b < 80; ++b)
        {
            proc.processBlock(buf, midi);
        }
        proc.processBlock(buf, gmMidi);
        REQUIRE(busRms(proc, buf, 3) < 1e-5f);
    }

    // 6) XML state persistence & organ factory preset isolation
    setParamUnnorm(apvts, param_ids::rbBreak, 1.0f);
    setParamUnnorm(apvts, param_ids::rbOutputBus, 2.0f);
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbMidiCh, 11.0f); // Ch 11
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::kPatternParamIds[7], 1.0f); // BOSSANOVA

    juce::MemoryBlock stateBlob;
    proc.getStateInformation(stateBlob);

    proc.setCurrentProgram(5); // Switching organ preset must NOT reset rhythm config!
    REQUIRE(apvts.getParameter(param_ids::rbBreak)->getValue() > 0.5f);
    REQUIRE(apvts.getParameter(ke310::rhythmbox_plugin::param_ids::rbMidiCh)->getCurrentValueAsText() == "Ch 11");

    setParamUnnorm(apvts, param_ids::rbBreak, 0.0f);
    setParamUnnorm(apvts, param_ids::rbOutputBus, 0.0f);
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbMidiCh, 10.0f);
    proc.setStateInformation(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
    REQUIRE(apvts.getParameter(param_ids::rbBreak)->getValue() > 0.5f);
    REQUIRE(apvts.getParameter(param_ids::rbOutputBus)->getCurrentValueAsText() == "Rhythm Out (Isolated)");
    REQUIRE(apvts.getParameter(ke310::rhythmbox_plugin::param_ids::rbMidiCh)->getCurrentValueAsText() == "Ch 11");
    REQUIRE(apvts.getParameter(ke310::rhythmbox_plugin::param_ids::kPatternParamIds[7])->getValue() > 0.5f);
}

TEST_CASE("Plugin 8. Embedded KE Rhythmbox START/STOP buttons & DAW Host Sync consistency", "[plugin][rhythmbox][sync]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    KE310AudioProcessor proc;
    MockOrganPlayHead playHead;
    proc.setPlayHead(&playHead);
    proc.prepareToPlay(48000.0, 512);
    auto& apvts = proc.apvts();

    // Silence organ voices so rhythm state & output are isolated
    setParamUnnorm(apvts, param_ids::upperTibia8, 0.0f);
    setParamUnnorm(apvts, param_ids::organSilent, 1.0f);

    auto rawEditor = makeScopedEditor(proc);
    REQUIRE(rawEditor != nullptr);
    auto* organEditor = dynamic_cast<KE310AudioProcessorEditor*>(rawEditor.get());
    REQUIRE(organEditor != nullptr);
    auto& startBtn = organEditor->rhythmPanel().rhythmStartButton();
    auto& stopBtn = organEditor->rhythmPanel().rhythmStopButton();

    juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
    juce::MidiBuffer midi;

    auto pumpBlocks = [&](int n)
    {
        for (int i = 0; i < n; ++i)
        {
            proc.processBlock(buf, midi);
        }
    };

    // 1) RHYTHM OFF: pressing START must NOT start rhythm
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 0.0f);
    setParamUnnorm(apvts, param_ids::rbBreak, 0.0f);
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbSyncMode, 0.0f); // Internal
    startBtn.triggerHoldForTest(true);
    pumpBlocks(2);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
    startBtn.triggerHoldForTest(false);
    pumpBlocks(2);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);

    // 2) RHYTHM ON + BREAK OFF (Internal): START press+release latches running; STOP stops & resets to Beat 1 while RHYTHM remains ON
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 1.0f);
    pumpBlocks(2);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning); // RHYTHM ON alone does not auto-start

    startBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(busRms(proc, buf, 0) > 0.005f);
    startBtn.triggerHoldForTest(false);
    pumpBlocks(25);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning); // Latched after release
    REQUIRE(proc.readRhythmTelemetry().lamp.currentStep > 0);

    // Press & release STOP: stops immediately, resets to Beat 1, leaves RHYTHM ON
    stopBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(apvts.getParameter(ke310::rhythmbox_plugin::param_ids::rbEnabled)->getValue() > 0.5f);

    // Holding STOP inhibits both START button and Lower/Pedal triggers
    startBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
    startBtn.triggerHoldForTest(false);

    midi.addEvent(juce::MidiMessage::noteOn(2, 48, 1.0f), 0);
    proc.processBlock(buf, midi);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(2, 48), 0);
    proc.processBlock(buf, midi);
    midi.clear();

    stopBtn.triggerHoldForTest(false);
    pumpBlocks(60); // Let percussion decay

    // Pressing START again restarts from Beat 1 (step 0)
    startBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(proc.readRhythmTelemetry().lamp.currentStep == 0);
    startBtn.triggerHoldForTest(false);

    stopBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    stopBtn.triggerHoldForTest(false);
    pumpBlocks(60);

    // 3) RHYTHM ON + BREAK ON: START acts as momentary Beat-1 gate (plays only while held)
    setParamUnnorm(apvts, param_ids::rbBreak, 1.0f);
    startBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(proc.readRhythmTelemetry().lamp.currentStep == 0);
    pumpBlocks(25);
    REQUIRE(proc.readRhythmTelemetry().lamp.currentStep > 0);
    startBtn.triggerHoldForTest(false);
    pumpBlocks(1);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
    pumpBlocks(40);
    startBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(proc.readRhythmTelemetry().lamp.currentStep == 0);
    startBtn.triggerHoldForTest(false);
    pumpBlocks(60);

    // 4) Host Sync (ClockMode::HostSync) consistency with DAW Play/Stop and START/STOP buttons
    setParamUnnorm(apvts, param_ids::rbBreak, 0.0f);
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbSyncMode, 2.0f); // Host Sync
    playHead.playing = false;
    playHead.bpm = 138.0;
    playHead.ppq = 0.0;
    pumpBlocks(2);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);

    // 4a) DAW STOPPED in Host Sync: START allows manual preview at DAW BPM; STOP stops it
    startBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(proc.readRhythmTelemetry().lamp.effectiveBpm == Catch::Approx(138.0).margin(0.05));
    startBtn.triggerHoldForTest(false);
    pumpBlocks(2);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);

    stopBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
    stopBtn.triggerHoldForTest(false);
    pumpBlocks(2);

    // 4b) DAW Play transition (false -> true) with RHYTHM ON auto-starts locked to DAW PPQ
    playHead.playing = true;
    playHead.bpm = 144.0;
    playHead.ppq = 0.0;
    pumpBlocks(1);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(proc.readRhythmTelemetry().lamp.effectiveBpm == Catch::Approx(144.0).margin(0.05));

    // 4c) Pressing STOP while DAW is playing stops rhythm and keeps it stopped after STOP release
    stopBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
    stopBtn.triggerHoldForTest(false);
    pumpBlocks(3);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);

    // Pressing START while DAW is playing resumes locked to DAW PPQ
    playHead.ppq = 4.0;
    startBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(proc.readRhythmTelemetry().lamp.currentStep == 16); // ROCK I has 4 bars (64 steps); PPQ 4.0 = Bar 2 Beat 1 (step 16)
    startBtn.triggerHoldForTest(false);

    // 4d) DAW Stop transition (true -> false) stops rhythm
    playHead.playing = false;
    pumpBlocks(1);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);

    // 5) Standalone mode ignores stopped host playhead in Host Sync
    proc.setForceStandaloneForTest(true);
    startBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    startBtn.triggerHoldForTest(false);
    stopBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
    stopBtn.triggerHoldForTest(false);
    proc.setForceStandaloneForTest(false);

    // 6) Host Tempo follows DAW BPM without auto-starting on DAW Play/Stop
    setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbSyncMode, 1.0f); // Host Tempo
    playHead.playing = false;
    playHead.bpm = 152.0;
    pumpBlocks(2);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
    playHead.playing = true;
    pumpBlocks(2);
    REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning); // Host Tempo does not auto-start
    startBtn.triggerHoldForTest(true);
    pumpBlocks(1);
    REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
    REQUIRE(proc.readRhythmTelemetry().lamp.effectiveBpm == Catch::Approx(152.0).margin(0.05));
    startBtn.triggerHoldForTest(false);

    rawEditor.reset();
}

TEST_CASE("Plugin 9. Embedded Rhythmbox follows Total Volume on Main and Para-out Bus 3", "[plugin][rhythmbox][volume]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    auto measureKickRms = [&](float outBusMode, float totalVol, int targetBus) -> float
    {
        KE310AudioProcessor proc;
        proc.prepareToPlay(48000.0, 512);
        auto& apvts = proc.apvts();

        setParamUnnorm(apvts, param_ids::upperTibia8, 0.0f);
        setParamUnnorm(apvts, param_ids::organSilent, 1.0f);
        setParamUnnorm(apvts, param_ids::rbOutputBus, outBusMode);
        setParamUnnorm(apvts, param_ids::totalVolume, totalVol);

        juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(10, 36, 1.0f), 0);
        proc.processBlock(buf, midi);
        return busRms(proc, buf, targetBus);
    };

    // Mode 0: Main Mix (Bus 0) and Stationary Out (Bus 2) scale linearly with Total Volume
    const float m0_full = measureKickRms(0.0f, 1.0f, 0);
    const float m0_half = measureKickRms(0.0f, 0.5f, 0);
    const float m0_zero = measureKickRms(0.0f, 0.0f, 0);
    REQUIRE(m0_full > 0.01f);
    REQUIRE(m0_half == Catch::Approx(0.5f * m0_full).margin(1e-3f));
    REQUIRE(m0_zero < 1e-6f);

    const float s0_full = measureKickRms(0.0f, 1.0f, 2);
    const float s0_half = measureKickRms(0.0f, 0.5f, 2);
    REQUIRE(s0_half == Catch::Approx(0.5f * s0_full).margin(1e-3f));

    // Mode 2: Para-out Rhythm Out (Bus 3) isolated from Main/Stationary, still follows Total Volume
    const float p2_full = measureKickRms(2.0f, 1.0f, 3);
    const float p2_half = measureKickRms(2.0f, 0.5f, 3);
    const float p2_zero = measureKickRms(2.0f, 0.0f, 3);
    REQUIRE(p2_full > 0.01f);
    REQUIRE(p2_full == Catch::Approx(m0_full).margin(1e-4f));
    REQUIRE(p2_half == Catch::Approx(0.5f * p2_full).margin(1e-3f));
    REQUIRE(p2_zero < 1e-6f);
    REQUIRE(measureKickRms(2.0f, 1.0f, 0) < 1e-6f);
    REQUIRE(measureKickRms(2.0f, 1.0f, 2) < 1e-6f);
}

TEST_CASE("Plugin 10. Electro Chord Bass II APVTS integration, routing, modes, bass & state", "[plugin][ecb2]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    auto pump = [](KE310AudioProcessor& proc, juce::AudioBuffer<float>& buf, int blocks,
                   juce::MidiBuffer midi = {})
    {
        for (int i = 0; i < blocks; ++i)
        {
            proc.processBlock(buf, midi);
            midi.clear();
        }
    };

    // 1) XML state round-trip & factory preset isolation for all 9 ECB2 params
    {
        KE310AudioProcessor proc;
        proc.prepareToPlay(48000.0, 512);
        auto& apvts = proc.apvts();

        setParamUnnorm(apvts, param_ids::ecbEnabled,     1.0f);
        setParamUnnorm(apvts, param_ids::ecbSingle,      1.0f);
        setParamUnnorm(apvts, param_ids::ecbPiano,       0.0f);
        setParamUnnorm(apvts, param_ids::ecbBanjo,       1.0f);
        setParamUnnorm(apvts, param_ids::ecbBass15,      1.0f);
        setParamUnnorm(apvts, param_ids::ecbBassPattern, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbMemory,      1.0f);
        setParamUnnorm(apvts, param_ids::ecbConstant,    1.0f);
        setParamUnnorm(apvts, param_ids::ecbVolume,      0.42f);

        juce::MemoryBlock blob;
        proc.getStateInformation(blob);

        // Switching organ registration preset must NOT clobber ECB2 settings
        proc.setCurrentProgram(10);
        REQUIRE(apvts.getParameter(param_ids::ecbEnabled)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbSingle)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbBanjo)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbBassPattern)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbMemory)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbConstant)->getValue() > 0.5f);
        auto* volP = apvts.getParameter(param_ids::ecbVolume);
        REQUIRE(volP->convertFrom0to1(volP->getValue()) == Catch::Approx(0.42f).margin(1e-2f));

        // Mutate and restore via XML blob
        setParamUnnorm(apvts, param_ids::ecbEnabled, 0.0f);
        setParamUnnorm(apvts, param_ids::ecbSingle,  0.0f);
        setParamUnnorm(apvts, param_ids::ecbPiano,   1.0f);
        setParamUnnorm(apvts, param_ids::ecbBanjo,   0.0f);
        setParamUnnorm(apvts, param_ids::ecbVolume,  0.90f);

        proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
        REQUIRE(apvts.getParameter(param_ids::ecbEnabled)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbSingle)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbPiano)->getValue() < 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbBanjo)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbBass15)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbBassPattern)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbMemory)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecbConstant)->getValue() > 0.5f);
        REQUIRE(volP->convertFrom0to1(volP->getValue()) == Catch::Approx(0.42f).margin(1e-2f));
    }

    // 2) SINGLE mode mutes Lower organ on Rotor Bus 1, outputs ECB2 on Stationary Bus 2;
    //    NORMAL mode layers Lower organ (Rotor Bus 1) + ECB2 (Stationary Bus 2)
    {
        KE310AudioProcessor proc;
        proc.prepareToPlay(48000.0, 512);
        auto& apvts = proc.apvts();

        setParamUnnorm(apvts, param_ids::upperTibia8, 0.0f);
        setParamUnnorm(apvts, param_ids::lowerTibia8, 1.0f); // Lower Tibia 8' -> Rotor Bus 1
        setParamUnnorm(apvts, param_ids::ensemble, 0.0f);
        setParamUnnorm(apvts, param_ids::ecbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbConstant, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbPiano, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbBanjo, 0.0f);
        setParamUnnorm(apvts, param_ids::ecbVolume, 1.0f);
        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 0.0f); // Drumless ECB2
        setParamUnnorm(apvts, param_ids::rbOutputBus, 2.0f); // Isolate drums on Bus 3

        juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);

        // SINGLE mode: Lower C2 (36) -> Major chord on Stationary Bus 2, Rotor Bus 1 muted
        setParamUnnorm(apvts, param_ids::ecbSingle, 1.0f);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(2, 36, 1.0f), 0);
        pump(proc, buf, 4, midi);
        REQUIRE(busRms(proc, buf, 1) < 1e-5f); // Lower organ muted in SINGLE
        REQUIRE(busRms(proc, buf, 2) > 0.002f); // ECB2 chord on Stationary
        REQUIRE(busRms(proc, buf, 3) < 1e-6f); // Drums OFF

        // Volume scaling: ecb_volume = 0.0 silences chord bus
        const float fullChordRms = busRms(proc, buf, 2);
        setParamUnnorm(apvts, param_ids::ecbVolume, 0.0f);
        pump(proc, buf, 3);
        REQUIRE(busRms(proc, buf, 2) < fullChordRms * 0.05f);
        setParamUnnorm(apvts, param_ids::ecbVolume, 1.0f);

        // Release C2 with SINGLE-MEMO OFF -> decays to silent
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(2, 36), 0);
        pump(proc, buf, 40, midi);
        REQUIRE(busRms(proc, buf, 2) < 1e-3f);

        // SINGLE-MEMO ON + BREAK OFF -> keeps sounding after release
        setParamUnnorm(apvts, param_ids::ecbMemory, 1.0f);
        setParamUnnorm(apvts, param_ids::rbBreak, 0.0f);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(2, 36, 1.0f), 0);
        pump(proc, buf, 4, midi);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(2, 36), 0);
        pump(proc, buf, 40, midi);
        REQUIRE(busRms(proc, buf, 2) > 0.002f);

        // BREAK ON disables SINGLE-MEMO -> stops on release
        setParamUnnorm(apvts, param_ids::rbBreak, 1.0f);
        pump(proc, buf, 40);
        REQUIRE(busRms(proc, buf, 2) < 1e-3f);
        setParamUnnorm(apvts, param_ids::rbBreak, 0.0f);

        // NORMAL mode: Lower C4-E4-G4 chord layers Lower organ (Rotor Bus 1) + ECB2 (Stationary Bus 2)
        setParamUnnorm(apvts, param_ids::ecbSingle, 0.0f);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(2, 48, 1.0f), 0);
        midi.addEvent(juce::MidiMessage::noteOn(2, 52, 1.0f), 0);
        midi.addEvent(juce::MidiMessage::noteOn(2, 55, 1.0f), 0);
        pump(proc, buf, 4, midi);
        REQUIRE(busRms(proc, buf, 1) > 0.002f); // Lower organ active in NORMAL
        REQUIRE(busRms(proc, buf, 2) > 0.002f); // ECB2 active on Stationary

        // Memory is ignored in NORMAL mode -> release silences ECB2
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(2, 48), 0);
        midi.addEvent(juce::MidiMessage::noteOff(2, 52), 0);
        midi.addEvent(juce::MidiMessage::noteOff(2, 55), 0);
        pump(proc, buf, 40, midi);
        REQUIRE(busRms(proc, buf, 2) < 1e-3f);
    }

    // 3) ELECTRO-BASS requires Pedal tone lever ON; drumless AutoRhythm runs without RHYTHM ON
    {
        KE310AudioProcessor proc;
        proc.prepareToPlay(48000.0, 512);
        auto& apvts = proc.apvts();

        setParamUnnorm(apvts, param_ids::upperTibia8, 0.0f);
        setParamUnnorm(apvts, param_ids::organSilent, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbSingle, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbPiano, 0.0f);
        setParamUnnorm(apvts, param_ids::ecbBanjo, 0.0f);
        setParamUnnorm(apvts, param_ids::ecbConstant, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbBass15, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbBassPattern, 1.0f); // PATTERN priority
        setParamUnnorm(apvts, param_ids::pedalBourdon16, 0.0f);
        setParamUnnorm(apvts, param_ids::pedalMajorFlute8, 0.0f);
        setParamUnnorm(apvts, param_ids::pedalStringBass, 0.0f);
        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 0.0f);

        juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(2, 36, 1.0f), 0); // C2 Maj
        pump(proc, buf, 4, midi);
        REQUIRE(busRms(proc, buf, 2) < 1e-5f); // All Pedal tone levers OFF -> auto-bass silent

        // Enable Bourdon 16' -> auto-bass sounds
        setParamUnnorm(apvts, param_ids::pedalBourdon16, 1.0f);
        pump(proc, buf, 4);
        REQUIRE(busRms(proc, buf, 2) > 0.002f);

        // Drumless AutoRhythm: fresh processor with RHYTHM OFF, ECB ON, CONSTANT OFF triggers chord hits on beat 1+
        KE310AudioProcessor autoProc;
        autoProc.prepareToPlay(48000.0, 512);
        auto& autoApvts = autoProc.apvts();
        setParamUnnorm(autoApvts, param_ids::upperTibia8, 0.0f);
        setParamUnnorm(autoApvts, param_ids::organSilent, 1.0f);
        setParamUnnorm(autoApvts, param_ids::ecbEnabled, 1.0f);
        setParamUnnorm(autoApvts, param_ids::ecbSingle, 1.0f);
        setParamUnnorm(autoApvts, param_ids::ecbPiano, 1.0f);
        setParamUnnorm(autoApvts, param_ids::ecbBanjo, 0.0f);
        setParamUnnorm(autoApvts, param_ids::ecbConstant, 0.0f);
        setParamUnnorm(autoApvts, param_ids::ecbVolume, 1.0f);
        setParamUnnorm(autoApvts, param_ids::rbOutputBus, 2.0f);
        setParamUnnorm(autoApvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 0.0f);
        setParamUnnorm(autoApvts, ke310::rhythmbox_plugin::param_ids::rbSyncMode, 0.0f);

        juce::AudioBuffer<float> autoBuf(autoProc.getTotalNumOutputChannels(), 512);
        juce::MidiBuffer autoMidi;
        autoMidi.addEvent(juce::MidiMessage::noteOn(2, 36, 1.0f), 0);
        autoProc.processBlock(autoBuf, autoMidi);
        float maxStat = busRms(autoProc, autoBuf, 2);
        float maxDrum = busRms(autoProc, autoBuf, 3);
        autoMidi.clear();
        for (int b = 0; b < 90; ++b) // ~0.96 s (> 1.7 beats @ 106.8 BPM)
        {
            autoProc.processBlock(autoBuf, autoMidi);
            maxStat = std::max(maxStat, busRms(autoProc, autoBuf, 2));
            maxDrum = std::max(maxDrum, busRms(autoProc, autoBuf, 3));
        }
        REQUIRE(maxStat > 0.002f);
        REQUIRE(maxDrum < 1e-6f); // Drums remain completely silent
    }
}

TEST_CASE("Plugin 11. Electro Chord Bass II sample-locked phase sync across mid-stream toggles & HostSync STOP", "[plugin][ecb2][sync]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    auto pump = [](KE310AudioProcessor& proc, juce::AudioBuffer<float>& buf, int blocks,
                   juce::MidiBuffer midi = {})
    {
        for (int i = 0; i < blocks; ++i)
        {
            proc.processBlock(buf, midi);
            midi.clear();
        }
    };

    // 1) User reproduction: ECB ON + SINGLE + SINGLE-MEMO + RHYTHM ON -> run -> ECB OFF -> STOP -> START -> mid-beat ECB ON
    {
        KE310AudioProcessor proc;
        proc.prepareToPlay(48000.0, 512);
        auto& apvts = proc.apvts();

        setParamUnnorm(apvts, param_ids::upperTibia8, 0.0f);
        setParamUnnorm(apvts, param_ids::organSilent, 1.0f);
        setParamUnnorm(apvts, param_ids::rbOutputBus, 2.0f); // Isolate drums on Bus 3, ECB2 on Bus 2
        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbSyncMode, 0.0f); // Internal 106.8 BPM
        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbSingle, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbMemory, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbPiano, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbVolume, 1.0f);

        juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(2, 36, 1.0f), 0);
        pump(proc, buf, 4, midi);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(2, 36), 0);
        pump(proc, buf, 40, midi); // Both running together with SINGLE-MEMO

        REQUIRE(proc.rhythmBeatPositionForTest() == Catch::Approx(proc.ecbBeatPositionForTest()).margin(1e-9));

        // Turn ECB OFF, press STOP, release STOP
        setParamUnnorm(apvts, param_ids::ecbEnabled, 0.0f);
        pump(proc, buf, 4);
        proc.setRhythmStopHeldFromUi(true);
        pump(proc, buf, 2);
        proc.setRhythmStopHeldFromUi(false);
        pump(proc, buf, 2);

        // Start rhythm alone and advance ~0.75 s (~70 blocks) mid-beat
        proc.setRhythmStartHeldFromUi(true);
        pump(proc, buf, 1);
        proc.setRhythmStartHeldFromUi(false);
        pump(proc, buf, 70);
        REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
        REQUIRE(proc.rhythmBeatPositionForTest() > 1.0);

        // Turn ECB ON mid-beat: must phase-lock to Rhythmbox beatPos!
        setParamUnnorm(apvts, param_ids::ecbEnabled, 1.0f);
        pump(proc, buf, 2);
        REQUIRE(proc.rhythmBeatPositionForTest() == Catch::Approx(proc.ecbBeatPositionForTest()).margin(1e-9));

        float maxStat = 0.0f;
        for (int b = 0; b < 80; ++b)
        {
            proc.processBlock(buf, midi);
            maxStat = std::max(maxStat, busRms(proc, buf, 2));
        }
        REQUIRE(maxStat > 0.002f);
        REQUIRE(proc.rhythmBeatPositionForTest() == Catch::Approx(proc.ecbBeatPositionForTest()).margin(1e-9));
    }

    // 2) Mid-stream ECB OFF -> advance RHYTHM ~0.85 s -> ECB ON (no STOP)
    {
        KE310AudioProcessor proc;
        proc.prepareToPlay(48000.0, 512);
        auto& apvts = proc.apvts();

        setParamUnnorm(apvts, param_ids::upperTibia8, 0.0f);
        setParamUnnorm(apvts, param_ids::organSilent, 1.0f);
        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbSyncMode, 0.0f);
        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbSingle, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbMemory, 1.0f);

        juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(2, 36, 1.0f), 0);
        pump(proc, buf, 20, midi);
        REQUIRE(proc.rhythmBeatPositionForTest() == Catch::Approx(proc.ecbBeatPositionForTest()).margin(1e-9));

        setParamUnnorm(apvts, param_ids::ecbEnabled, 0.0f);
        pump(proc, buf, 80); // ~0.85 s while RHYTHM keeps advancing
        REQUIRE(proc.rhythmBeatPositionForTest() > proc.ecbBeatPositionForTest() + 0.5);

        setParamUnnorm(apvts, param_ids::ecbEnabled, 1.0f);
        pump(proc, buf, 2);
        REQUIRE(proc.rhythmBeatPositionForTest() == Catch::Approx(proc.ecbBeatPositionForTest()).margin(1e-9));
    }

    // 3) Reverse join: ECB ON + RHYTHM OFF -> advance ~0.75 s -> RHYTHM ON
    {
        KE310AudioProcessor proc;
        proc.prepareToPlay(48000.0, 512);
        auto& apvts = proc.apvts();

        setParamUnnorm(apvts, param_ids::upperTibia8, 0.0f);
        setParamUnnorm(apvts, param_ids::organSilent, 1.0f);
        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbSyncMode, 0.0f);
        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 0.0f);
        setParamUnnorm(apvts, param_ids::ecbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbSingle, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbMemory, 1.0f);

        juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(2, 36, 1.0f), 0);
        pump(proc, buf, 70, midi); // ~0.75 s drumless ECB2
        REQUIRE(proc.ecbBeatPositionForTest() > 1.0);

        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 1.0f);
        pump(proc, buf, 2);
        REQUIRE(proc.rhythmBeatPositionForTest() == Catch::Approx(proc.ecbBeatPositionForTest()).margin(1e-9));
    }

    // 4) HostSync + DAW playing + STOP stops BOTH Rhythmbox and ECB2
    {
        KE310AudioProcessor proc;
        MockOrganPlayHead playHead;
        playHead.playing = true;
        playHead.bpm = 120.0;
        playHead.ppq = 0.0;
        proc.setPlayHead(&playHead);
        proc.prepareToPlay(48000.0, 512);
        auto& apvts = proc.apvts();

        setParamUnnorm(apvts, param_ids::upperTibia8, 0.0f);
        setParamUnnorm(apvts, param_ids::organSilent, 1.0f);
        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbSyncMode, 2.0f); // HostSync
        setParamUnnorm(apvts, ke310::rhythmbox_plugin::param_ids::rbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbSingle, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbMemory, 1.0f);

        juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(2, 36, 1.0f), 0);
        pump(proc, buf, 4, midi);
        REQUIRE(proc.readRhythmTelemetry().lamp.isRunning);
        REQUIRE(proc.isEcbSequencerRunningForTest());

        // Holding STOP stops BOTH Rhythmbox and ECB2 even while C2 is held
        proc.setRhythmStopHeldFromUi(true);
        pump(proc, buf, 2);
        REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
        REQUIRE_FALSE(proc.isEcbSequencerRunningForTest());

        // Release C2, then release STOP: both stay stopped even though DAW is still playing
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(2, 36), 0);
        pump(proc, buf, 1, midi);
        proc.setRhythmStopHeldFromUi(false);
        pump(proc, buf, 2);
        REQUIRE_FALSE(proc.readRhythmTelemetry().lamp.isRunning);
        REQUIRE_FALSE(proc.isEcbSequencerRunningForTest());
    }
}

TEST_CASE("Plugin 12. Split 2-Zone (Lower/Upper) and 7th Bar (GUI, APVTS, assignable MIDI CC)", "[plugin][split2zone][7thbar]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    auto pump = [](KE310AudioProcessor& proc, juce::AudioBuffer<float>& buf, int blocks,
                   juce::MidiBuffer midi = {})
    {
        for (int i = 0; i < blocks; ++i)
        {
            proc.processBlock(buf, midi);
            midi.clear();
        }
    };

    // 1) Split (2-Zone: Lo/Up): C2..B2 -> Lower Maj (no Pedal trigger!), C3..B3 -> Lower Min, C4+ -> Upper
    {
        KE310AudioProcessor proc;
        proc.prepareToPlay(48000.0, 512);
        auto& apvts = proc.apvts();

        setParamUnnorm(apvts, param_ids::midiMode, 2.0f); // Split (2-Zone: Lo/Up)
        setParamUnnorm(apvts, param_ids::lowerSplitMax, 59.0f); // <= B3 Lower, >= C4 Upper
        setParamUnnorm(apvts, param_ids::upperTibia8, 1.0f);
        setParamUnnorm(apvts, param_ids::lowerTibia8, 0.0f);
        setParamUnnorm(apvts, param_ids::pedalBourdon16, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbSingle, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbConstant, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbBass15, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbPiano, 1.0f);

        juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
        juce::MidiBuffer midi;

        // C2 (36) -> Lower C Maj, NOT Pedal (auto-bass remains active!)
        midi.addEvent(juce::MidiMessage::noteOn(1, 36, 1.0f), 0);
        pump(proc, buf, 4, midi);
        REQUIRE(proc.activePedalMidi() == -1);
        REQUIRE(proc.activeUpperNotes() == 0);
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Maj, true});
        REQUIRE(busRms(proc, buf, 2) > 0.002f);

        // C3 (48) -> Lower C Min
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(1, 36), 0);
        midi.addEvent(juce::MidiMessage::noteOn(1, 48, 1.0f), 10);
        pump(proc, buf, 4, midi);
        REQUIRE(proc.activePedalMidi() == -1);
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Min, true});

        // C4 (60) -> Upper melody (does not disturb ECB2 chord)
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
        pump(proc, buf, 4, midi);
        REQUIRE(proc.activeUpperNotes() == 1);
        REQUIRE(proc.activePedalMidi() == -1);
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Min, true});
        REQUIRE(busRms(proc, buf, 1) > 0.002f); // Upper Tibia 8' on Rotor

        // Changing lowerSplitMax while notes are held safely releases held notes (no stuck notes)
        setParamUnnorm(apvts, param_ids::lowerSplitMax, 55.0f);
        pump(proc, buf, 2);
        REQUIRE(proc.activeUpperNotes() == 0);
    }

    // 2) 7th Bar: SINGLE-only, immediate upgrade + latch until next chord, 2.5x taller GUI bar, Pitch Bend & exclusive CC
    {
        KE310AudioProcessor proc;
        proc.prepareToPlay(48000.0, 512);
        auto& apvts = proc.apvts();

        auto* ccParam = apvts.getParameter(param_ids::ecb7thCc);
        REQUIRE(ccParam != nullptr);
        REQUIRE(ccParam->getCurrentValueAsText() == "Off (None)");

        auto editor = makeScopedEditor(proc);
        auto* organEditor = dynamic_cast<KE310AudioProcessorEditor*>(editor.get());
        REQUIRE(organEditor != nullptr);
        auto& ccBox = organEditor->ecb7thCcBoxForTest();
        auto& barBtn = organEditor->rhythmPanel().ecbSeventhBarButton();
        REQUIRE(ccBox.getItemText(0) == "Off (None)");
        REQUIRE(ccBox.getItemText(1) == "Pitch Bend");
        REQUIRE(ccBox.getItemText(2) == "Pitch Bend (Up)");
        REQUIRE(ccBox.getItemText(3) == "Pitch Bend (Down)");

        setParamUnnorm(apvts, param_ids::midiMode, 2.0f);
        setParamUnnorm(apvts, param_ids::ecbEnabled, 1.0f);
        setParamUnnorm(apvts, param_ids::ecbConstant, 1.0f);

        juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 512);
        juce::MidiBuffer midi;

        // 2a) NORMAL mode: 7th bar MUST have zero effect
        setParamUnnorm(apvts, param_ids::ecbSingle, 0.0f);
        midi.addEvent(juce::MidiMessage::noteOn(1, 36, 1.0f), 0);
        midi.addEvent(juce::MidiMessage::noteOn(1, 40, 1.0f), 1);
        midi.addEvent(juce::MidiMessage::noteOn(1, 43, 1.0f), 2);
        pump(proc, buf, 2, midi);
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Maj, true});
        barBtn.triggerHoldForTest(true);
        pump(proc, buf, 2);
        REQUIRE_FALSE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Maj, true});
        barBtn.triggerHoldForTest(false);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(1, 36), 0);
        midi.addEvent(juce::MidiMessage::noteOff(1, 40), 1);
        midi.addEvent(juce::MidiMessage::noteOff(1, 43), 2);
        pump(proc, buf, 2, midi);

        // 2b) SINGLE mode: Default Off ignores CC#1 & Pitch Bend
        setParamUnnorm(apvts, param_ids::ecbSingle, 1.0f);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(1, 36, 1.0f), 0); // C2 Maj
        pump(proc, buf, 2, midi);
        REQUIRE_FALSE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Maj, true});

        midi.clear();
        midi.addEvent(juce::MidiMessage::controllerEvent(1, 1, 127), 0);
        midi.addEvent(juce::MidiMessage::pitchWheel(1, 14000), 1);
        pump(proc, buf, 2, midi);
        REQUIRE_FALSE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Maj, true});

        // 2c) Immediate toggle on/off on current chord + latch until next chord (GUI tap & release while key held)
        barBtn.triggerHoldForTest(true);
        pump(proc, buf, 2);
        REQUIRE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Dom7, true});
        barBtn.triggerHoldForTest(false);
        pump(proc, buf, 2);
        REQUIRE(proc.isEcb7thBarActive()); // Stays latched after release!
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Dom7, true});

        // Tapping a 2nd time cancels 7th immediately back to Maj without stopping accompaniment!
        barBtn.triggerHoldForTest(true);
        pump(proc, buf, 2);
        barBtn.triggerHoldForTest(false);
        pump(proc, buf, 2);
        REQUIRE_FALSE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Maj, true});

        // Tap again to re-latch, then pressing next chord F2 (41) clears the previous 7th latch -> F Maj
        barBtn.triggerHoldForTest(true);
        pump(proc, buf, 2);
        barBtn.triggerHoldForTest(false);
        pump(proc, buf, 2);
        REQUIRE(proc.isEcb7thBarActive());
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(1, 36), 0);
        midi.addEvent(juce::MidiMessage::noteOn(1, 41, 1.0f), 5);
        pump(proc, buf, 2, midi);
        REQUIRE_FALSE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{5, ke310::dsp::EcbChordQuality::Maj, true});

        // 2d) SINGLE-MEMO: tap & release 7th bar with NO key held toggles memorized C3 Min -> Min7 -> Min!
        setParamUnnorm(apvts, param_ids::ecbMemory, 1.0f);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(1, 41), 0);
        midi.addEvent(juce::MidiMessage::noteOn(1, 48, 1.0f), 5); // C3 Min
        pump(proc, buf, 2, midi);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(1, 48), 0);
        pump(proc, buf, 2, midi);
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Min, true});

        barBtn.triggerHoldForTest(true);
        pump(proc, buf, 2);
        barBtn.triggerHoldForTest(false);
        pump(proc, buf, 2);
        REQUIRE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Min7, true});

        barBtn.triggerHoldForTest(true);
        pump(proc, buf, 2);
        barBtn.triggerHoldForTest(false);
        pump(proc, buf, 2);
        REQUIRE_FALSE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Min, true});

        // Re-enable 7th, then next chord G2 (43) clears latch -> G Maj
        barBtn.triggerHoldForTest(true);
        pump(proc, buf, 2);
        barBtn.triggerHoldForTest(false);
        pump(proc, buf, 2);
        REQUIRE(proc.isEcb7thBarActive());
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(1, 43, 1.0f), 0);
        pump(proc, buf, 2, midi);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(1, 43), 0);
        pump(proc, buf, 2, midi);
        REQUIRE_FALSE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{7, ke310::dsp::EcbChordQuality::Maj, true});

        // 2e) End-to-end ComboBox -> Pitch Bend (Any)
        ccBox.setSelectedItemIndex(1, juce::sendNotificationSync); // Pitch Bend
        REQUIRE(ccParam->getCurrentValueAsText() == "Pitch Bend");
        midi.clear();
        midi.addEvent(juce::MidiMessage::pitchWheel(1, 13000), 0); // Up triggers
        pump(proc, buf, 2, midi);
        REQUIRE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{7, ke310::dsp::EcbChordQuality::Dom7, true});
        midi.clear();
        midi.addEvent(juce::MidiMessage::pitchWheel(1, 8192), 0); // Return to center keeps latch until next chord
        pump(proc, buf, 2, midi);
        REQUIRE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{7, ke310::dsp::EcbChordQuality::Dom7, true});

        // Next chord C2 clears latch; Pitch Bend (Down) triggers only on down
        ccBox.setSelectedItemIndex(3, juce::sendNotificationSync); // Pitch Bend (Down)
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(1, 36, 1.0f), 0);
        pump(proc, buf, 2, midi);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(1, 36), 0);
        pump(proc, buf, 2, midi);
        REQUIRE_FALSE(proc.isEcb7thBarActive());
        midi.clear();
        midi.addEvent(juce::MidiMessage::pitchWheel(1, 13000), 0); // Up ignored in Down-only mode
        pump(proc, buf, 2, midi);
        REQUIRE_FALSE(proc.isEcb7thBarActive());
        midi.clear();
        midi.addEvent(juce::MidiMessage::pitchWheel(1, 3000), 0); // Down triggers
        pump(proc, buf, 2, midi);
        REQUIRE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{0, ke310::dsp::EcbChordQuality::Dom7, true});
        midi.clear();
        midi.addEvent(juce::MidiMessage::pitchWheel(1, 8192), 0);
        pump(proc, buf, 2, midi);

        // 2f) Exclusive CC: assigning CC 64 (Sustain) drives 7th bar and does NOT trigger Upper Knee Sustain
        setParamUnnorm(apvts, param_ids::upperTibia8, 1.0f);
        setParamUnnorm(apvts, param_ids::upperSustainTime, 0.7f);
        ccBox.setSelectedItemIndex(3 + 64, juce::sendNotificationSync); // CC 64 (Sustain)
        REQUIRE(ccParam->getCurrentValueAsText() == "CC 64 (Sustain)");
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(1, 41, 1.0f), 0); // Next chord F2 clears latch
        midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 5);
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 10); // Upper C4
        pump(proc, buf, 2, midi);
        REQUIRE(proc.isEcb7thBarActive());
        REQUIRE(proc.currentEcbChordForTest() == ke310::dsp::EcbChord{5, ke310::dsp::EcbChordQuality::Dom7, true});
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        pump(proc, buf, 20, midi); // Upper C4 must decay cleanly (CC#64 consumed exclusively by 7th bar!)
        REQUIRE(busRms(proc, buf, 1) < 1e-3f);

        // 2g) Assign CC 67 (Soft Pedal) via ComboBox + APVTS automation + XML round-trip
        ccBox.setSelectedItemIndex(3 + 67, juce::sendNotificationSync); // CC 67 (Soft Pedal)
        REQUIRE(ccParam->getCurrentValueAsText() == "CC 67 (Soft Pedal)");
        setParamUnnorm(apvts, param_ids::ecb7thBar, 1.0f);
        pump(proc, buf, 2);
        REQUIRE(proc.isEcb7thBarActive());

        juce::MemoryBlock blob;
        proc.getStateInformation(blob);

        setParamUnnorm(apvts, param_ids::midiMode, 0.0f);
        setParamUnnorm(apvts, param_ids::ecb7thBar, 0.0f);
        ccBox.setSelectedItemIndex(0, juce::sendNotificationSync);
        proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
        REQUIRE(apvts.getParameter(param_ids::midiMode)->getCurrentValueAsText() == "Split (2-Zone: Lo/Up)");
        REQUIRE(apvts.getParameter(param_ids::ecb7thBar)->getValue() > 0.5f);
        REQUIRE(apvts.getParameter(param_ids::ecb7thCc)->getCurrentValueAsText() == "CC 67 (Soft Pedal)");
        editor.reset();
    }
}
