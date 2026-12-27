#include "AbCompare.h"
#include "Parameters.h"
#include "PluginProcessor.h"
#include "PresetBrowser.h"
#include "PresetLibrary.h"
#include "SuiteToolbar.h"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>

namespace {

template <typename Type>
Type* namedChild(juce::Component& parent, const juce::String& name) {
    const auto& children = parent.getChildren();
    const auto found = std::ranges::find_if(children, [&](juce::Component* child) { return child->getName() == name; });
    if (found == children.end()) return nullptr;
    return dynamic_cast<Type*>(*found);
}

juce::File emptyPresetFolder() {
    return juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("openhatter-presets-" + juce::Uuid().toString());
}

} // namespace

TEST_CASE("A/B slots keep independent copies", "[suite][ab]") {
    suite::AbCompare compare;
    juce::MemoryBlock first("alpha", 5);
    juce::MemoryBlock second("beta", 4);
    compare.prime(first);
    CHECK(compare.active() == 0);
    CHECK(compare.slot(0) == first);
    CHECK(compare.slot(1) == first);

    compare.storeActive(second);
    compare.copyActiveToInactive();
    CHECK(compare.slot(1) == second);
    compare.setActive(1);
    CHECK(compare.active() == 1);
    compare.storeActive(first);
    CHECK(compare.slot(0) == second);
    CHECK(compare.slot(1) == first);
}

TEST_CASE("User presets save, search, favorite, rename and delete without touching factory names", "[suite][presets]") {
    const auto root = emptyPresetFolder();
    suite::PresetLibrary library(root);
    const juce::String factory = "Uplifting / Euphoria Open";
    library.setFactoryNames({ factory, "Rolling / Heavy Floor Open" });

    juce::ValueTree state("PARAMETERS");
    auto child = juce::ValueTree("PARAM");
    child.setProperty("id", "noise_decay", nullptr);
    child.setProperty("value", 240.0f, nullptr);
    state.appendChild(child, nullptr);

    juce::String error;
    CHECK_FALSE(library.saveUser(factory, state, error));
    CHECK(error.contains("read-only"));
    CHECK_FALSE(library.deleteUser(factory, error));
    CHECK_FALSE(library.renameUser(factory, "Other", error));
    CHECK(library.saveUser("Room Hat", state, error));
    CHECK(error.isEmpty());
    CHECK(root.getChildFile("Room Hat.xml").existsAsFile());

    auto found = library.entries("room", false);
    REQUIRE(found.size() == 1);
    CHECK_FALSE(found[0].factory);
    CHECK(found[0].name == "Room Hat");
    CHECK(library.entries("Euphoria", false).size() == 1);
    CHECK(library.entries("missing-style", false).empty());

    REQUIRE(library.setFavorite(factory, true, error));
    REQUIRE(library.setFavorite("Room Hat", true, error));
    auto favorites = library.entries("", true);
    REQUIRE(favorites.size() == 2);
    CHECK(favorites[0].factory);
    CHECK(favorites[1].name == "Room Hat");

    suite::PresetLibrary reopened(root);
    reopened.setFactoryNames({ factory });
    CHECK(reopened.isFavorite("Room Hat"));
    CHECK(reopened.isFavorite(factory));
    auto loaded = reopened.readUser("Room Hat");
    REQUIRE(loaded.isValid());
    CHECK(static_cast<float>(loaded.getChild(0).getProperty("value")) == 240.0f);

    REQUIRE(reopened.renameUser("Room Hat", "Renamed Hat", error));
    CHECK_FALSE(reopened.readUser("Room Hat").isValid());
    CHECK(reopened.readUser("Renamed Hat").isValid());
    CHECK(reopened.isFavorite("Renamed Hat"));
    CHECK_FALSE(reopened.renameUser("Renamed Hat", factory, error));
    REQUIRE(reopened.deleteUser("Renamed Hat", error));
    CHECK(reopened.entries("Renamed", false).empty());
    CHECK(reopened.entries("Euphoria", false).size() == 1);

    const auto documents = suite::PresetLibrary::defaultDirectory("openHatter");
    CHECK(documents.getFileName() == "Presets");
    CHECK(documents.getParentDirectory().getFileName() == "openHatter");
    CHECK(documents.getParentDirectory().getParentDirectory().getFileName() == "Alan Marcero");
    root.deleteRecursively();
}

TEST_CASE("Saving a preset reports the saved name so the editor can show it", "[suite][presets][save]") {
    const auto root = emptyPresetFolder();
    suite::PresetLibrary library(root);
    suite::PresetBrowser browser(library, {});
    browser.setCaptureState([] { return juce::ValueTree("PARAMETERS"); });
    juce::String saved;
    browser.setSaved([&](const juce::String& name) { saved = name; });
    auto* field = namedChild<juce::TextEditor>(browser, "Preset name");
    auto* save = namedChild<juce::TextButton>(browser, "Save");
    REQUIRE(field != nullptr);
    REQUIRE(save != nullptr);

    field->setText("Room Hat", false);
    save->onClick();
    CHECK(saved == "Room Hat");
    CHECK(root.getChildFile("Room Hat.xml").existsAsFile());
    root.deleteRecursively();
}

TEST_CASE("Save asks before replacing a user preset and Delete asks before removing one", "[suite][presets][confirm]") {
    const auto root = emptyPresetFolder();
    suite::PresetLibrary library(root);
    const auto take = [](int number) {
        juce::ValueTree state("PARAMETERS");
        state.setProperty("take", number, nullptr);
        return state;
    };
    juce::String error;
    REQUIRE(library.saveUser("Room Hat", take(1), error));
    REQUIRE(library.saveUser("Tight Hat", take(1), error));
    suite::PresetBrowser browser(library, {});
    browser.setCaptureState([&] { return take(2); });
    auto* field = namedChild<juce::TextEditor>(browser, "Preset name");
    auto* save = namedChild<juce::TextButton>(browser, "Save");
    auto* remove = namedChild<juce::TextButton>(browser, "Delete");
    auto* list = namedChild<juce::ListBox>(browser, "Preset list");
    REQUIRE(field != nullptr);
    REQUIRE(save != nullptr);
    REQUIRE(remove != nullptr);
    REQUIRE(list != nullptr);
    CHECK_FALSE(save->isEnabled());

    field->setText("Room Hat", false);
    save->onClick();
    CHECK(save->getButtonText() == "Replace?");
    CHECK(static_cast<int>(library.readUser("Room Hat").getProperty("take")) == 1);
    save->onClick();
    CHECK(save->getButtonText() == "Save");
    CHECK(static_cast<int>(library.readUser("Room Hat").getProperty("take")) == 2);

    list->selectRow(0);
    remove->onClick();
    CHECK(remove->getButtonText() == "Delete?");
    list->selectRow(1);
    CHECK(remove->getButtonText() == "Delete");
    remove->onClick();
    CHECK(library.hasUser("Tight Hat"));
    remove->onClick();
    CHECK_FALSE(library.hasUser("Tight Hat"));
    CHECK(library.hasUser("Room Hat"));
    root.deleteRecursively();
}

TEST_CASE("openHatter CC 121 clears overrides, CC 120 panics, Program Change obeys Ignore PC, and ExtendedSettings persist", "[plugin][suite][midi]") {
    OpenHatterProcessor processor;
    processor.prepareToPlay(48000.0, 512);

    processor.midiCc.assignCc(openhatter::params::kOutputGain, 11);
    REQUIRE(processor.midiCc.applyCc(11, 0));
    REQUIRE(processor.midiCc.overrideFor(openhatter::params::kOutputGain).has_value());

    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer resetMidi;
    resetMidi.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
    processor.processBlock(audio, resetMidi);
    CHECK_FALSE(processor.midiCc.overrideFor(openhatter::params::kOutputGain).has_value());

    juce::MidiBuffer hitMidi;
    hitMidi.addEvent(juce::MidiMessage::noteOn(1, 66, 1.0f), 0);
    processor.processBlock(audio, hitMidi);
    REQUIRE(audio.getMagnitude(0, 512) > 0.01f);

    juce::MidiBuffer panicMidi;
    panicMidi.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
    processor.processBlock(audio, panicMidi);
    CHECK(audio.getMagnitude(0, 512) < 1.0e-5f);

    juce::MidiBuffer pcMidi;
    pcMidi.addEvent(juce::MidiMessage::programChange(1, 5), 0);
    processor.processBlock(audio, pcMidi);
    processor.servicePendingMidiProgram();
    REQUIRE(processor.getCurrentProgram() == 5);

    auto ext = processor.extendedSettings();
    ext.rt.ignoreProgramChange = true;
    ext.rt.midiChannelFilter = 4;
    ext.rt.pitchBendRangeOverride = 12;
    processor.applyExtendedSettings(ext);

    juce::MidiBuffer blockedPc;
    blockedPc.addEvent(juce::MidiMessage::programChange(4, 2), 0);
    processor.processBlock(audio, blockedPc);
    processor.servicePendingMidiProgram();
    CHECK(processor.getCurrentProgram() == 5);

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenHatterProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(restored.extendedSettings().rt.ignoreProgramChange);
    CHECK(restored.extendedSettings().rt.midiChannelFilter == 4);
    CHECK(restored.extendedSettings().rt.pitchBendRangeOverride == 12);
}

TEST_CASE("openHatter mono buffer bounds safety and lockMasterSection recall", "[plugin][suite][mono][masterlock]") {
    OpenHatterProcessor processor;
    processor.prepareToPlay(48000.0, 512);

    // 1-channel buffer (128, 2048, and 8192 > monoScratchR_.size()) under stereo main bus must render finite mono audio without OOB or dropping samples
    for (int n : { 128, 2048, 8192 }) {
        juce::AudioBuffer<float> mono(1, n);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 66, 1.0f), 0);
        if (n > 5000)
            midi.addEvent(juce::MidiMessage::noteOn(1, 66, 1.0f), 5000);
        processor.processBlock(mono, midi);
        float peak = 0.0f;
        float tailPeak = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float s = mono.getSample(0, i);
            REQUIRE(std::isfinite(s));
            peak = std::max(peak, std::abs(s));
            if (i >= 5000)
                tailPeak = std::max(tailPeak, std::abs(s));
        }
        CHECK(peak > 0.005f);
        if (n > 5000)
            CHECK(tailPeak > 0.005f);
    }

    // lockMasterSection preserves master output/limiter across setStateInformation() and setCurrentProgram()
    auto setVal = [](OpenHatterProcessor& p, const char* id, float v) {
        auto* param = p.parameters.getParameter(id);
        REQUIRE(param != nullptr);
        param->setValueNotifyingHost(param->convertTo0to1(v));
    };
    OpenHatterProcessor src;
    setVal(src, openhatter::params::kOutputGain, 3.0f);
    setVal(src, openhatter::params::kLimiterEnabled, 0.0f);
    setVal(src, openhatter::params::kLimiterCeiling, -0.2f);
    auto extSrc = src.extendedSettings();
    extSrc.rt.lockMasterSection = false;
    extSrc.rt.masterVolumeDb = 1.5f;
    extSrc.rt.limiterMode = 0;
    extSrc.rt.limiterCeilingDb = -0.1f;
    src.applyExtendedSettings(extSrc);
    juce::MemoryBlock state;
    src.getStateInformation(state);

    OpenHatterProcessor dst;
    setVal(dst, openhatter::params::kOutputGain, -6.0f);
    setVal(dst, openhatter::params::kLimiterEnabled, 1.0f);
    setVal(dst, openhatter::params::kLimiterCeiling, -2.5f);
    auto extDst = dst.extendedSettings();
    extDst.rt.lockMasterSection = true;
    extDst.rt.masterVolumeDb = -4.5f;
    extDst.rt.limiterMode = 2;
    extDst.rt.limiterCeilingDb = -1.8f;
    dst.applyExtendedSettings(extDst);

    dst.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(dst.extendedSettings().rt.lockMasterSection);
    CHECK(std::abs(dst.extendedSettings().rt.masterVolumeDb - (-4.5f)) < 0.05f);
    CHECK(dst.extendedSettings().rt.limiterMode == 2);
    CHECK(std::abs(dst.extendedSettings().rt.limiterCeilingDb - (-1.8f)) < 0.05f);
    CHECK(std::abs(dst.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() - (-6.0f)) < 0.1f);
    CHECK(dst.parameters.getRawParameterValue(openhatter::params::kLimiterEnabled)->load() > 0.5f);
    CHECK(std::abs(dst.parameters.getRawParameterValue(openhatter::params::kLimiterCeiling)->load() - (-2.5f)) < 0.1f);

    dst.setCurrentProgram(4);
    CHECK(std::abs(dst.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() - (-6.0f)) < 0.1f);
    CHECK(dst.parameters.getRawParameterValue(openhatter::params::kLimiterEnabled)->load() > 0.5f);
    CHECK(std::abs(dst.parameters.getRawParameterValue(openhatter::params::kLimiterCeiling)->load() - (-2.5f)) < 0.1f);
}

TEST_CASE("Validators and test hosts leave the last session alone", "[suite][session]") {
    CHECK(suite::LastSessionState::isPluginHelperProcessName("auvaltool"));
    CHECK(suite::LastSessionState::isPluginHelperProcessName("pluginval"));
    CHECK(suite::LastSessionState::isPluginHelperProcessName("vst3plugintesthost"));
    CHECK(suite::LastSessionState::isPluginHelperProcessName("python"));
    CHECK(suite::LastSessionState::isPluginHelperProcessName("python3"));
    CHECK(suite::LastSessionState::isPluginHelperProcessName("pythonw"));
    CHECK_FALSE(suite::LastSessionState::isPluginHelperProcessName("live"));
}

TEST_CASE("Crash recovery checks the file the Standalone app saves", "[suite][session]") {
#if JUCE_MAC
    CHECK(suite::LastSessionState::standaloneSettingsFile()
          == juce::File("~/Library/Application Support/" JucePlugin_Name ".settings"));
#endif
}

TEST_CASE("HoverInfoBar defaults to the plugin version string", "[suite][hoverbar]") {
    suite::HoverInfoBar bar;
    CHECK(bar.versionText() == "v" JucePlugin_VersionString);
}
