#include "SuiteBar.h"

namespace suite {

SuiteBar::SuiteBar(std::function<juce::File()> makeWavFile)
    : drag_(std::move(makeWavFile)) {
    undo_.getProperties().set("midiActionId", "undo");
    redo_.getProperties().set("midiActionId", "redo");
    a_.getProperties().set("midiActionId", "slotA");
    b_.getProperties().set("midiActionId", "slotB");
    aToB_.getProperties().set("midiActionId", "copyA");
    bToA_.getProperties().set("midiActionId", "copyB");
    presets_.getProperties().set("midiActionId", "presets");
    panic_.getProperties().set("midiActionId", "panic");
    library_.getProperties().set("midiActionId", "library");
    settings_.getProperties().set("midiActionId", "settings");
    drag_.getProperties().set("midiActionId", "export");
    undo_.setTooltip("Undo the last sound change.");
    redo_.setTooltip("Redo the last undone sound change.");
    a_.setTooltip("Hear slot A.");
    b_.setTooltip("Hear slot B.");
    aToB_.setTooltip("Copy slot A onto slot B.");
    bToA_.setTooltip("Copy slot B onto slot A.");
    presets_.setTooltip("Browse factory and user presets, search, and star favorites.");
    panic_.setTooltip("All Sound Off / MIDI Panic.");
    library_.setTooltip("Open multi-bank patch library, tags, playlists, and import/export.");
    settings_.setTooltip("Open Extended Settings (Audio, MIDI, Tuning, Interface).");
    undo_.setTitle("Undo");
    redo_.setTitle("Redo");
    a_.setTitle("Slot A");
    b_.setTitle("Slot B");
    aToB_.setTitle("Copy A to B");
    bToA_.setTitle("Copy B to A");
    presets_.setTitle("Presets");
    panic_.setTitle("MIDI Panic");
    library_.setTitle("Patch Library");
    settings_.setTitle("Extended Settings");
    drag_.setTitle("Drag WAV");
    drag_.setTooltip("Drag the locked hit, or a fresh render, out as a WAV file.");
    undo_.onClick = [this] { if (onUndo) onUndo(); };
    redo_.onClick = [this] { if (onRedo) onRedo(); };
    a_.onClick = [this] { if (onShowA) onShowA(); };
    b_.onClick = [this] { if (onShowB) onShowB(); };
    aToB_.onClick = [this] { if (onCopyAToB) onCopyAToB(); };
    bToA_.onClick = [this] { if (onCopyBToA) onCopyBToA(); };
    presets_.onClick = [this] { if (onPresets) onPresets(); };
    panic_.onClick = [this] { if (onPanic) onPanic(); };
    library_.onClick = [this] { if (onLibrary) onLibrary(); };
    settings_.onClick = [this] { if (onSettings) onSettings(); };
    for (auto* button : { &undo_, &redo_, &a_, &b_, &aToB_, &bToA_, &panic_, &settings_, &library_, &presets_,
                          static_cast<MidiCcPopupGuard<juce::TextButton>*>(&drag_) })
        addAndMakeVisible(*button);
    setAbSlotB(false);
    setUndoEnabled(false, false);
}

void SuiteBar::setAbSlotB(bool editingB) {
    a_.setToggleState(!editingB, juce::dontSendNotification);
    b_.setToggleState(editingB, juce::dontSendNotification);
}

void SuiteBar::setUndoEnabled(bool canUndo, bool canRedo) {
    undo_.setEnabled(canUndo);
    redo_.setEnabled(canRedo);
}

void SuiteBar::setPresetsOpen(bool open) {
    presets_.setToggleState(open, juce::dontSendNotification);
}

void SuiteBar::resized() {
    auto area = getLocalBounds();
    auto takeLeft = [&](juce::Component& component, int width) {
        component.setBounds(area.removeFromLeft(std::min(width, area.getWidth())).reduced(0, 1));
        area.removeFromLeft(4);
    };
    takeLeft(undo_, 58);
    takeLeft(redo_, 58);
    takeLeft(a_, 40);
    takeLeft(b_, 40);
    takeLeft(aToB_, 66);
    takeLeft(bToA_, 66);
    takeLeft(panic_, 58);
    takeLeft(settings_, 58);
    takeLeft(library_, 68);
    takeLeft(presets_, 74);
    if (area.getWidth() > 40)
        drag_.setBounds(area.reduced(0, 1));
}

} // namespace suite
