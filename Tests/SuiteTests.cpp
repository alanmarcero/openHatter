#include "AbCompare.h"
#include "Parameters.h"
#include "PluginProcessor.h"
#include "PresetBrowser.h"
#include "PresetLibrary.h"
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
