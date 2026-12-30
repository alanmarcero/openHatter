#include "PluginEditor.h"
#include "../suite/MidiCcControls.h"
#include "Parameters.h"
#include "Presets.h"
#include "SuiteStyle.h"
#include "Theme.h"
#include <algorithm>
#include <ranges>
#include <vector>

namespace theme = openhatter::theme;

namespace {

suite::Style editorStyle() {
    return {
        theme::kBackground, theme::kPanel, theme::kPanelEdge, theme::kText, theme::kTextDim,
        theme::kAccentAqua, theme::kAccentBrass
    };
}

bool hasActiveTextEditor(const juce::Component& root) {
    if (const auto* focused = juce::Component::getCurrentlyFocusedComponent();
        focused != nullptr && (focused == &root || root.isParentOf(focused))) {
        if (dynamic_cast<const juce::TextEditor*>(focused) != nullptr
            || focused->findParentComponentOfClass<juce::TextEditor>() != nullptr)
            return true;
    }
    const auto hasEditingLabel = [](const auto& self, const juce::Component& parent) -> bool {
        return std::ranges::any_of(parent.getChildren(), [&](const juce::Component* child) {
            if (!child->isVisible())
                return false;
            if (const auto* label = dynamic_cast<const juce::Label*>(child); label != nullptr && label->isBeingEdited())
                return true;
            return self(self, *child);
        });
    };
    return hasEditingLabel(hasEditingLabel, root);
}

[[nodiscard]] juce::String directParamId(const juce::Component& component,
                                         const juce::AudioProcessorValueTreeState& apvts) {
    const auto& props = component.getProperties();
    if (props.contains("lockParamId")) {
        const auto id = props["lockParamId"].toString();
        if (apvts.getParameter(id) != nullptr)
            return id;
    }
    const auto id = component.getComponentID();
    if (id.isNotEmpty() && apvts.getParameter(id) != nullptr)
        return id;
    return {};
}

[[nodiscard]] std::vector<juce::String> resolveLockTargets(juce::Component* target,
                                                           juce::Component& root,
                                                           const juce::AudioProcessorValueTreeState& apvts) {
    for (auto* current = target; current != nullptr && current != &root; current = current->getParentComponent()) {
        if (current->getProperties().getWithDefault("lockParamId", "").toString() == openhatter::params::kPreset)
            return { openhatter::params::kPreset, openhatter::params::kPresetBank };
        if (auto* eq = dynamic_cast<openhatter::ui::DualEqKnob*>(current))
            return { eq->dbId(), eq->freqId() };
        if (const auto id = directParamId(*current, apvts); id.isNotEmpty())
            return { id };
        if (auto* knob = dynamic_cast<openhatter::ui::Knob*>(current))
            return { knob->slider().getComponentID() };
        if (auto* choice = dynamic_cast<openhatter::ui::Choice*>(current))
            return { choice->box().getComponentID() };
        if (auto* toggle = dynamic_cast<openhatter::ui::Toggle*>(current))
            return { toggle->button().getComponentID() };
    }
    return {};
}

struct LockMenuSpec {
    juce::PopupMenu menu;
    std::vector<juce::String> itemParams;
    std::vector<std::vector<float>> valueItems;
};

[[nodiscard]] LockMenuSpec buildLockMenuSpec(const std::vector<juce::String>& targets,
                                             OpenHatterProcessor& processor) {
    LockMenuSpec spec;
    juce::PopupMenu lockSubmenu;
    std::ranges::for_each(targets, [&](const auto& paramId) {
        auto* param = processor.parameters.getParameter(paramId);
        if (param == nullptr)
            return;
        const bool locked = processor.isParamLocked(paramId);
        spec.itemParams.push_back(paramId);
        lockSubmenu.addItem(static_cast<int>(spec.itemParams.size()), param->getName(64), true, locked);
    });
    if (spec.itemParams.size() == 1) {
        const auto& singleId = spec.itemParams.front();
        spec.menu.addItem(1, "Lock Param", true, processor.isParamLocked(singleId));
        const bool learning = processor.midiCc.isLearning(singleId);
        const int assigned = processor.midiCc.assignment(singleId);
        spec.menu.addItem(5000, learning ? "Cancel MIDI Learn" : "MIDI Learn", true, learning);
        if (assigned >= 0)
            spec.menu.addItem(6000, "MIDI Unlearn (CC " + juce::String(assigned) + ")");
    } else if (!spec.itemParams.empty()) {
        spec.menu.addSubMenu("Lock Param", lockSubmenu);
        juce::PopupMenu learnSubmenu;
        juce::PopupMenu unlearnSubmenu;
        std::ranges::for_each(std::views::iota(size_t{ 0 }, spec.itemParams.size()), [&](size_t index) {
            const auto& id = spec.itemParams[index];
            const auto name = processor.parameters.getParameter(id)->getName(64);
            learnSubmenu.addItem(5000 + static_cast<int>(index), name, true, processor.midiCc.isLearning(id));
            if (const int cc = processor.midiCc.assignment(id); cc >= 0)
                unlearnSubmenu.addItem(6000 + static_cast<int>(index), name + " (CC " + juce::String(cc) + ")");
        });
        spec.menu.addSubMenu("MIDI Learn", learnSubmenu);
        if (unlearnSubmenu.getNumItems() > 0)
            spec.menu.addSubMenu("MIDI Unlearn", unlearnSubmenu);
    }
    constexpr int valFirstId = 20000;
    constexpr int valItemCount = 100;
    constexpr int valActionBase = 30000;
    constexpr int valActionStride = 10;
    const auto addValueActions = [&](juce::PopupMenu& target, size_t index) {
        const int base = valActionBase + static_cast<int>(index) * valActionStride;
        target.addItem(base + 1, "Default");
        target.addItem(base + 2, "Enter Value...");
        target.addItem(base + 3, "Copy");
        target.addItem(base + 4, "Paste", processor.midiCc.hasCopiedValue());
        target.addSeparator();
    };
    juce::PopupMenu midiCc;
    juce::PopupMenu valueMenu;
    spec.valueItems.resize(spec.itemParams.size());
    std::ranges::for_each(std::views::iota(size_t{ 0 }, spec.itemParams.size()), [&](size_t index) {
        const auto& id = spec.itemParams[index];
        const int firstId = 10001 + static_cast<int>(index) * 130;
        const int firstValId = valFirstId + static_cast<int>(index) * valItemCount;
        if (spec.itemParams.size() == 1) {
            processor.midiCc.addMenuItems(midiCc, id, firstId);
            addValueActions(valueMenu, index);
            processor.midiCc.addValueMenuItems(valueMenu, id, spec.valueItems[index], firstValId);
            return;
        }
        const auto name = processor.parameters.getParameter(id)->getName(64);
        juce::PopupMenu assignments;
        processor.midiCc.addMenuItems(assignments, id, firstId);
        midiCc.addSubMenu(name, assignments);
        juce::PopupMenu values;
        addValueActions(values, index);
        processor.midiCc.addValueMenuItems(values, id, spec.valueItems[index], firstValId);
        valueMenu.addSubMenu(name, values);
    });
    if (!spec.itemParams.empty()) {
        spec.menu.addSubMenu("MIDI CC", midiCc);
        spec.menu.addSubMenu("Value", valueMenu);
    }
    return spec;
}

[[nodiscard]] bool hasParamInTree(const juce::Component& parent,
                                  const juce::String& paramId,
                                  const juce::AudioProcessorValueTreeState& apvts) {
    if (auto* eq = dynamic_cast<const openhatter::ui::DualEqKnob*>(&parent))
        return eq->dbId() == paramId || eq->freqId() == paramId;
    if (directParamId(parent, apvts) == paramId)
        return true;
    for (auto* child : parent.getChildren()) {
        if (hasParamInTree(*child, paramId, apvts))
            return true;
    }
    return false;
}

} // namespace

OpenHatterEditor::ContextMouseListener::ContextMouseListener(OpenHatterProcessor& processor, juce::Component& root)
    : processor_(processor), root_(root) {}

void OpenHatterEditor::ContextMouseListener::mouseDown(const juce::MouseEvent& event) {
    if ((!event.mods.isPopupMenu() && !event.mods.isAltDown()) || event.eventComponent == nullptr)
        return;
    if (dynamic_cast<juce::TextEditor*>(event.eventComponent) != nullptr)
        return;
    auto* component = event.eventComponent;
    while (component != nullptr && component != &root_) {
        if (auto* eq = dynamic_cast<openhatter::ui::DualEqKnob*>(component)) {
            if (eq->freqPillBounds().toFloat().contains(event.getEventRelativeTo(eq).position))
                return;
            break;
        }
        component = component->getParentComponent();
    }
    const auto action = event.eventComponent->getProperties().getWithDefault("midiActionId", "").toString();
    if (action.isNotEmpty()) {
        processor_.midiCc.showActionMenu(action, *event.eventComponent);
        return;
    }
    const auto targets = resolveLockTargets(event.eventComponent, root_, processor_.parameters);
    if (targets.empty()) {
        processor_.midiCc.showAllParametersMenu(*event.eventComponent);
        return;
    }

    auto spec = buildLockMenuSpec(targets, processor_);
    if (spec.itemParams.empty())
        return;

    spec.menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(event.eventComponent),
                            [proc = &processor_,
                             safeRoot = juce::Component::SafePointer<juce::Component>(&root_),
                             safeTarget = juce::Component::SafePointer<juce::Component>(event.eventComponent),
                             itemParams = std::move(spec.itemParams),
                             valueItems = std::move(spec.valueItems)](int result) {
        if (safeRoot == nullptr || result <= 0)
            return;
        if (result >= 30000) {
            const auto index = static_cast<size_t>((result - 30000) / 10);
            const int action = (result - 30000) % 10;
            if (index >= itemParams.size())
                return;
            const auto& id = itemParams[index];
            if (action == 1) { proc->midiCc.resetParamToDefault(id); return; }
            if (action == 2) {
                juce::Component& anchor = safeTarget != nullptr ? *safeTarget : *safeRoot;
                proc->midiCc.promptDirectValueEntry(id, anchor);
                return;
            }
            if (action == 3) { proc->midiCc.copyParamValue(id); return; }
            if (action == 4) { proc->midiCc.pasteParamValue(id); return; }
            return;
        }
        if (result >= 20000) {
            const auto index = static_cast<size_t>((result - 20000) / 100);
            if (index < itemParams.size())
                proc->midiCc.applyValueMenuItem(itemParams[index], result, valueItems[index],
                                                20000 + static_cast<int>(index) * 100);
            return;
        }
        if (result >= 10000) {
            const auto index = static_cast<size_t>((result - 10000) / 130);
            if (index < itemParams.size()) {
                juce::Component* anchor = safeTarget != nullptr ? safeTarget.getComponent() : safeRoot.getComponent();
                proc->midiCc.applyMenuItem(itemParams[index], result, 10001 + static_cast<int>(index) * 130, anchor);
            }
            return;
        }
        if (result >= 6000) {
            const auto index = static_cast<size_t>(result - 6000);
            if (index < itemParams.size() && proc->midiCc.assignment(itemParams[index]) != -1) {
                proc->midiCc.assignCc(itemParams[index], -1);
                proc->updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
            }
            return;
        }
        if (result >= 5000) {
            const auto index = static_cast<size_t>(result - 5000);
            if (index < itemParams.size()) {
                const auto& id = itemParams[index];
                if (proc->midiCc.isLearning(id)) { proc->midiCc.cancelLearn(); return; }
                juce::Component* anchor = safeTarget != nullptr ? safeTarget.getComponent() : safeRoot.getComponent();
                proc->midiCc.startLearn(id, anchor);
            }
            return;
        }
        if (static_cast<size_t>(result) <= itemParams.size()) {
            const auto& id = itemParams[static_cast<size_t>(result - 1)];
            proc->setParamLocked(id, !proc->isParamLocked(id));
        }
    });
}

OpenHatterEditor::OpenHatterEditor(OpenHatterProcessor& processorToEdit)
    : AudioProcessorEditor(&processorToEdit), processor_(processorToEdit),
      presetLibrary_(suite::PresetLibrary::defaultDirectory("openHatter")),
      presetBrowser_(presetLibrary_, editorStyle()),
      suiteBar_([this] { return processor_.createHatWavFile(); }),
      midiPanel_(processorToEdit), synthPanel_(processorToEdit), outputPanel_(processorToEdit),
      envelopePanel_(processorToEdit), performancePanel_(processorToEdit), effectsPanel_(processorToEdit),
      contextMouseListener_(processorToEdit, content_),
      tooltipWindow_(this, 500) {
    setLookAndFeel(&lookAndFeel_);
    setWantsKeyboardFocus(processor_.extendedSettings().qwertyCaptureEnabled);
    content_.setBounds(0, 0, OpenHatterProcessor::kEditorWidth, OpenHatterProcessor::kEditorHeight);
    addAndMakeVisible(content_);
    std::vector<juce::String> factoryNames;
    const auto& presets = openhatter::presets::factoryPresets();
    factoryNames.reserve(presets.size());
    juce::String family;
    juce::PopupMenu sounds;
    for (size_t i = 0; i < presets.size(); ++i) {
        const juce::String name(presets[i].name);
        factoryNames.push_back(name);
        const auto nextFamily = name.upToFirstOccurrenceOf(" / ", false, false);
        if (nextFamily != family && sounds.getNumItems() > 0) {
            presetBox_.getRootMenu()->addSubMenu(family, sounds);
            sounds.clear();
        }
        family = nextFamily;
        sounds.addItem(static_cast<int>(i + 1), name);
    }
    presetBox_.getRootMenu()->addSubMenu(family, sounds);
    presetLibrary_.setFactoryNames(std::move(factoryNames));
    presetBrowser_.refresh();
    presetBox_.setName("Preset");
    presetBox_.setTitle("Preset");
    prevPresetBtn_.getProperties().set("midiActionId", "previous");
    nextPresetBtn_.getProperties().set("midiActionId", "next");
    auditionBtn_.getProperties().set("midiActionId", "preview");
    hatTab_.getProperties().set("midiActionId", "pageHat");
    layersTab_.getProperties().set("midiActionId", "pageLayers");
    patternTab_.getProperties().set("midiActionId", "pagePattern");
    effectsTab_.getProperties().set("midiActionId", "pageEffects");
    detailBtn_.getProperties().set("midiActionId", "advanced");
    prevPresetBtn_.setName("Previous");
    nextPresetBtn_.setName("Next");
    prevPresetBtn_.setTitle("Previous preset");
    nextPresetBtn_.setTitle("Next preset");
    lockBtn_.setTitle("Lock in");
    presetBox_.setTooltip("Choose a factory hat. The box names the loaded factory or user preset, with * after an edit.");
    prevPresetBtn_.setTooltip("Load the previous preset.");
    nextPresetBtn_.setTooltip("Load the next preset.");
    hatTab_.setTooltip("Choose one-shot or held notes and shape the amplitude envelope.");
    layersTab_.setTooltip("Shape the air tail, bronze body, and stick strike.");
    patternTab_.setTooltip("Edit the velocity curve and the host roll.");
    effectsTab_.setTooltip("Edit the exciter, dynamics and space.");
    detailBtn_.setTooltip("Show the essential controls or every sound design control.");
    lockBtn_.setTooltip("Keep a rendered hit. Drag exports that hit until you unlock.");
    presetBox_.setTextWhenNothingSelected("Custom sound");
    presetBox_.onChange = [this] {
        presetBrowser_.disarm();
        if (presetBox_.getSelectedId() > 0)
            processor_.setCurrentProgram(presetBox_.getSelectedId() - 1);
    };
    prevPresetBtn_.onClick = [this] { stepPreset(-1); };
    nextPresetBtn_.onClick = [this] { stepPreset(1); };
    auditionBtn_.setTooltip("Play a one-shot on the last MIDI pitch, or the C3 base note before the first note.");
    auditionBtn_.setColour(juce::TextButton::buttonColourId, theme::kAccentBrass);
    auditionBtn_.setColour(juce::TextButton::textColourOffId, theme::kBackground);
    auditionBtn_.onClick = [this] { processor_.triggerAudition(); };
    suiteBar_.onUndo = [this] { processor_.undo(); refreshHistoryButtons(); };
    suiteBar_.onRedo = [this] { processor_.redo(); refreshHistoryButtons(); };
    suiteBar_.onShowA = [this] { presetBrowser_.disarm(); processor_.selectAbSlot(0); refreshHistoryButtons(); };
    suiteBar_.onShowB = [this] { presetBrowser_.disarm(); processor_.selectAbSlot(1); refreshHistoryButtons(); };
    suiteBar_.onCopyAToB = [this] { presetBrowser_.disarm(); processor_.copyAbSlot(0, 1); refreshHistoryButtons(); };
    suiteBar_.onCopyBToA = [this] { presetBrowser_.disarm(); processor_.copyAbSlot(1, 0); refreshHistoryButtons(); };
    suiteBar_.onPresets = [this] { showPresetBrowser(!presetBrowser_.isVisible()); };
    suiteBar_.onPanic = [this] { processor_.triggerPanic(); };
    suiteBar_.onLibrary = [this] { togglePatchLibrary(); };
    suiteBar_.onSettings = [this] { toggleExtendedSettings(); };
    lockBtn_.setClickingTogglesState(true);
    lockBtn_.getProperties().set("lockParamId", openhatter::params::kLockIn);
    presetBox_.getProperties().set("lockParamId", openhatter::params::kPreset);
    lockAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        processor_.parameters, openhatter::params::kLockIn, lockBtn_);
    lockBtn_.onClick = [this] {
        if (lockBtn_.getProperties().contains("midiCcMirror"))
            processor_.midiCc.clearOverrideFor(openhatter::params::kLockIn);
    };

    presetBrowser_.setLoadFactory([this](int index) {
        processor_.setCurrentProgram(index);
        syncPresetBox();
    });
    presetBrowser_.setLoadUser([this](const juce::String& name) {
        const auto tree = presetLibrary_.readUser(name);
        if (tree.isValid())
            processor_.loadUserPreset(tree, name);
        syncPresetBox();
    });
    presetBrowser_.setCaptureState([this] { return processor_.currentPresetTree(); });
    presetBrowser_.setDismiss([this] { showPresetBrowser(false); });
    presetBrowser_.setSaved([this](const juce::String& name) {
        processor_.setLoadedPreset(name);
        syncPresetBox();
    });

    hatTab_.onClick = [this] { showPresetBrowser(false); setPage(Page::hat); };
    layersTab_.onClick = [this] { showPresetBrowser(false); setPage(Page::layers); };
    patternTab_.onClick = [this] { showPresetBrowser(false); setPage(Page::pattern); };
    effectsTab_.onClick = [this] { showPresetBrowser(false); setPage(Page::effects); };
    detailBtn_.setClickingTogglesState(true);
    detailBtn_.onClick = [this] {
        const bool advanced = detailBtn_.getToggleState();
        synthPanel_.setAdvancedMode(advanced);
        effectsPanel_.setAdvancedMode(advanced);
        performancePanel_.setAdvancedMode(advanced);
        setPage(page_);
    };
    for (auto* button : std::initializer_list<juce::TextButton*>{
             &hatTab_, &layersTab_, &patternTab_, &effectsTab_, &detailBtn_, &lockBtn_ }) {
        button->setToggleable(true);
        button->setColour(juce::TextButton::buttonOnColourId, theme::kAccentAqua);
    }
    for (juce::Component* child : std::initializer_list<juce::Component*>{
             &presetBox_, &prevPresetBtn_, &nextPresetBtn_, &auditionBtn_,
             &suiteBar_, &lockBtn_,
             &hatTab_, &layersTab_, &patternTab_, &effectsTab_, &detailBtn_,
             &midiPanel_, &synthPanel_, &outputPanel_, &envelopePanel_, &performancePanel_, &effectsPanel_ })
        content_.addAndMakeVisible(child);
    content_.addChildComponent(presetBrowser_);
    suite::ToolbarTheme barTheme;
    barTheme.bg = theme::kPanel;
    barTheme.surface = theme::kBackground;
    barTheme.border = theme::kPanelEdge;
    barTheme.ink = theme::kText;
    barTheme.muted = theme::kTextDim;
    barTheme.accent = theme::kAccentAqua;
    barTheme.ok = theme::kAccentAqua;
    barTheme.warn = theme::kAccentBrass;
    hoverInfoBar_.setTheme(barTheme);
    hoverInfoBar_.setComponentID("hoverInfoBar");
    hoverInfoBar_.setVisible(processor_.extendedSettings().hoverBarEnabled);
    content_.addAndMakeVisible(hoverInfoBar_);
    content_.addMouseListener(&contextMouseListener_, true);
    const auto bindEdits = [&](auto&& self, juce::Component& parent) -> void {
        for (auto* child : parent.getChildren()) {
            const auto id = child->getComponentID();
            if (id.isNotEmpty() && processor_.parameters.getParameter(id) != nullptr)
                midiCcControls_.bind(*child, id, false);
            self(self, *child);
        }
    };
    bindEdits(bindEdits, content_);
    midiCcControls_.bind(lockBtn_, openhatter::params::kLockIn, false);
    const auto restoredSize = processor_.editorSize();
    setPage(Page::hat);
    syncPresetBox();
    setResizeLimits(OpenHatterProcessor::kEditorMinWidth, OpenHatterProcessor::kEditorMinHeight,
                    OpenHatterProcessor::kEditorMaxWidth, OpenHatterProcessor::kEditorMaxHeight);
    setResizable(true, true);
    setSize(restoredSize.x, restoredSize.y);
    refreshHistoryButtons();
    startTimerHz(15);
}

OpenHatterEditor::~OpenHatterEditor() {
    stopTimer();
    juce::PopupMenu::dismissAllActiveMenus();
    content_.removeMouseListener(&contextMouseListener_);
    setLookAndFeel(nullptr);
}

bool OpenHatterEditor::performMidiAction(const juce::String& id) {
    if (id == "export") {
        const auto file = processor_.createHatWavFile();
        if (file.existsAsFile()) file.revealToUser();
        return true;
    }
    if (!presetBrowser_.isVisible() && (id == "favorites" || id == "save" || id == "rename" || id == "delete"))
        return true;
    const auto find = [&id](auto&& self, juce::Component& component) -> juce::Button* {
        if (component.getProperties().getWithDefault("midiActionId", "").toString() == id)
            return dynamic_cast<juce::Button*>(&component);
        for (auto* child : component.getChildren()) if (auto* button = self(self, *child)) return button;
        return nullptr;
    };
    if (auto* button = find(find, content_)) {
        if (button->isEnabled()) button->triggerClick();
        return true;
    }
    return false;
}

bool OpenHatterEditor::canLockParameterInUi(const juce::String& paramId) const {
    if (paramId == openhatter::params::kPresetBank) return true;
    return hasParamInTree(content_, paramId, processor_.parameters);
}

juce::PopupMenu OpenHatterEditor::buildLockMenuForParam(const juce::String& paramId) {
    return buildLockMenuSpec({ paramId }, processor_).menu;
}

void OpenHatterEditor::syncPresetBox() {
    const auto name = processor_.presetDisplayName();
    if (name.isEmpty()) {
        presetBox_.setSelectedId(0, juce::dontSendNotification);
        return;
    }
    if (presetBox_.getText() != name)
        presetBox_.setText(name, juce::dontSendNotification);
}

void OpenHatterEditor::stepPreset(int delta) {
    presetBrowser_.disarm();
    const auto& rows = presetBrowser_.rows();
    if (rows.empty()) {
        const int count = processor_.getNumPrograms();
        const int current = processor_.hasLegacySound() ? 0 : processor_.getCurrentProgram();
        processor_.setCurrentProgram((current + delta + count) % count);
        syncPresetBox();
        return;
    }
    const auto activeUser = processor_.activeUserPreset();
    const int currentFactory = processor_.getCurrentProgram();
    const bool legacy = processor_.hasLegacySound();
    int currentIdx = -1;
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& entry = rows[i];
        if (activeUser.isNotEmpty()) {
            if (!entry.factory && entry.name == activeUser) {
                currentIdx = static_cast<int>(i);
                break;
            }
        } else if (!legacy && entry.factory && entry.factoryIndex == currentFactory) {
            currentIdx = static_cast<int>(i);
            break;
        }
    }
    const int count = static_cast<int>(rows.size());
    const int nextIdx = currentIdx >= 0 ? (currentIdx + delta + count) % count : (delta > 0 ? 0 : count - 1);
    const auto& target = rows[static_cast<size_t>(nextIdx)];
    if (target.factory) {
        processor_.setCurrentProgram(target.factoryIndex);
    } else {
        const auto tree = presetLibrary_.readUser(target.name);
        if (tree.isValid())
            processor_.loadUserPreset(tree, target.name);
    }
    syncPresetBox();
}

void OpenHatterEditor::showPresetBrowser(bool show) {
    if (show) {
        if (patchBrowser_ != nullptr) patchBrowser_->setVisible(false);
        if (settingsDialog_ != nullptr) settingsDialog_->setVisible(false);
    }
    presetBrowser_.setVisible(show);
    suiteBar_.setPresetsOpen(show);
    if (show)
        presetBrowser_.refresh();
    setPage(page_);
}

void OpenHatterEditor::setPage(Page page) {
    page_ = page;
    const bool browser = presetBrowser_.isVisible();
    const bool hat = page == Page::hat && !browser;
    for (auto [tab, selected] : { std::pair{ &hatTab_, page == Page::hat }, { &layersTab_, page == Page::layers },
                                  { &patternTab_, page == Page::pattern }, { &effectsTab_, page == Page::effects } })
        tab->setToggleState(selected, juce::dontSendNotification);
    detailBtn_.setVisible(!browser);
    midiPanel_.setVisible(hat);
    synthPanel_.setVisible(page == Page::layers && !browser);
    outputPanel_.setVisible(hat);
    envelopePanel_.setVisible(hat);
    performancePanel_.setVisible(page == Page::pattern && !browser);
    effectsPanel_.setVisible(page == Page::effects && !browser);
    presetBrowser_.toFront(false);
    layoutContent();
}

void OpenHatterEditor::refreshHistoryButtons() {
    suiteBar_.setUndoEnabled(processor_.canUndo(), processor_.canRedo());
    suiteBar_.setAbSlotB(processor_.abSlot() == 1);
    suiteBar_.setPresetsOpen(presetBrowser_.isVisible());
}

void OpenHatterEditor::timerCallback() {
    const auto refreshMidi = [&](auto&& self, juce::Component& parent) -> void {
        for (auto* child : parent.getChildren()) {
            if (!child->isVisible()) continue;
            if (auto* eq = dynamic_cast<openhatter::ui::DualEqKnob*>(child)) {
                eq->refreshMidiCc(processor_.midiCc);
                continue;
            }
            const auto id = child->getComponentID();
            if (id.isNotEmpty()) refreshMidiCcControl(*child, id, processor_.parameters, processor_.midiCc);
            self(self, *child);
        }
    };
    refreshMidi(refreshMidi, content_);
    refreshMidiCcControl(lockBtn_, openhatter::params::kLockIn, processor_.parameters, processor_.midiCc);
    envelopePanel_.refreshMidiCc();
    syncPresetBox();
    processor_.servicePendingMidiProgram();
    processor_.serviceLockIn();
    refreshHistoryButtons();
    updateHoverInfo();
    const bool locked = processor_.midiCc.valueFor(openhatter::params::kLockIn) > 0.5f;
    const auto lockText = locked ? juce::String("Locked") : juce::String("Lock in");
    if (lockBtn_.getButtonText() != lockText)
        lockBtn_.setButtonText(lockText);
    // A host can force another aspect ratio. Resize only when the stored size changed, as after a session load.
    const auto size = processor_.editorSize();
    if (size != OpenHatterProcessor::fitEditorSize(getWidth(), getHeight()))
        setSize(size.x, size.y);
}

bool OpenHatterEditor::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        if (patchBrowser_ != nullptr && patchBrowser_->isVisible() && patchBrowser_->clearSearchIfNotEmpty())
            return true;
        if (presetBrowser_.isVisible() && presetBrowser_.clearSearchIfNotEmpty())
            return true;
        bool closed = false;
        if (patchBrowser_ != nullptr && patchBrowser_->isVisible()) { patchBrowser_->setVisible(false); closed = true; }
        if (settingsDialog_ != nullptr && settingsDialog_->isVisible()) { settingsDialog_->setVisible(false); closed = true; }
        if (presetBrowser_.isVisible()) { showPresetBrowser(false); closed = true; }
        if (closed) {
            layoutContent();
            return true;
        }
    }
    if (hasActiveTextEditor(*this))
        return false;
    const auto code = juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(key.getKeyCode()));
    if (key.getModifiers().isCommandDown() && code == 'Z') {
        if (key.getModifiers().isShiftDown())
            processor_.redo();
        else
            processor_.undo();
        refreshHistoryButtons();
        return true;
    }
    return juce::AudioProcessorEditor::keyPressed(key);
}

bool OpenHatterEditor::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& path : files) {
        const auto ext = juce::File(path).getFileExtension().toLowerCase();
        if (ext == ".xml" || ext == ".ohtpreset" || ext == ".fxp" || ext == ".zip") return true;
    }
    return false;
}

void OpenHatterEditor::filesDropped(const juce::StringArray& files, int, int) {
    for (const auto& path : files) {
        if (processor_.importPatchFile(juce::File(path))) {
            syncPresetBox();
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        }
    }
}

void OpenHatterEditor::updateHoverInfo() {
    if (!hoverInfoBar_.isVisible()) return;
    if (processor_.midiCc.isLearning()) {
        hoverInfoBar_.setInfo(processor_.midiCc.learningDisplayName(), {}, -1, false, true,
                              "Listening for incoming MIDI CC (Esc or click banner to cancel)");
        return;
    }
    auto* under = juce::Desktop::getInstance().getMainMouseSource().getComponentUnderMouse();
    if (under == nullptr || !isParentOf(under)) {
        hoverInfoBar_.clearInfo();
        return;
    }
    for (auto* c = under; c != nullptr && c != this; c = c->getParentComponent()) {
        const auto id = c->getComponentID();
        if (auto* param = processor_.parameters.getParameter(id)) {
            const float val = processor_.midiCc.valueFor(id);
            const auto formatted = param->getText(param->convertTo0to1(val), 48);
            const int cc = processor_.midiCc.assignment(id);
            const bool locked = processor_.isParamLocked(id);
            const bool learning = processor_.midiCc.isLearning(id);
            juce::String tip;
            if (auto* tc = dynamic_cast<juce::SettableTooltipClient*>(c)) tip = tc->getTooltip();
            hoverInfoBar_.setInfo(param->getName(64), formatted, cc, locked, learning, tip);
            return;
        }
        if (auto* tc = dynamic_cast<juce::SettableTooltipClient*>(c); tc != nullptr && tc->getTooltip().isNotEmpty()) {
            const auto title = c->getTitle().isNotEmpty() ? c->getTitle() : c->getName();
            const auto actionId = c->getProperties().getWithDefault("midiActionId", "").toString();
            const int cc = actionId.isNotEmpty() ? processor_.midiCc.actionAssignment(actionId) : -1;
            const bool learning = actionId.isNotEmpty() && processor_.midiCc.isLearningAction(actionId);
            hoverInfoBar_.setInfo(title, {}, cc, false, learning, tc->getTooltip());
            return;
        }
    }
    hoverInfoBar_.clearInfo();
}

void OpenHatterEditor::togglePatchLibrary() {
    if (presetBrowser_.isVisible()) showPresetBrowser(false);
    if (settingsDialog_ != nullptr) settingsDialog_->setVisible(false);
    if (patchBrowser_ == nullptr) {
        suite::PatchBrowserComponent::Callbacks cb;
        cb.onLoadPatch = [this](const suite::PatchRecord& rec) {
            processor_.loadPatchRecord(rec);
            syncPresetBox();
        };
        cb.onAutoAudition = [this] { processor_.triggerAudition(); };
        cb.onSavePatch = [this](const juce::String& name, const juce::String& bankId) {
            processor_.saveCurrentPatchToUserBank(name, bankId);
            syncPresetBox();
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onSavePatchAs = cb.onSavePatch;
        cb.onRevertPatch = [this] { processor_.revertToSavedPatch(); syncPresetBox(); };
        cb.onInitPatch = [this] { processor_.initDefaultPatch(); syncPresetBox(); };
        cb.onMutatePatch = [this](float amt) { processor_.mutateCurrentPatch(amt); syncPresetBox(); };
        cb.onCopyPatch = [this] { processor_.copyPatchToClipboard(); };
        cb.onPastePatch = [this] { processor_.pastePatchFromClipboard(); syncPresetBox(); };
        cb.onImportFiles = [this] {
            fileChooser_ = std::make_unique<juce::FileChooser>("Import openHatter Presets / Pack", juce::File(), "*.xml;*.ohtpreset;*.fxp;*.zip");
            const juce::Component::SafePointer<OpenHatterEditor> safeThis(this);
            fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::canSelectMultipleItems,
                [safeThis](const juce::FileChooser& fc) {
                    if (safeThis == nullptr) return;
                    std::ranges::for_each(fc.getResults(), [safeThis](const juce::File& f) {
                        safeThis->processor_.importPatchFile(f);
                    });
                    safeThis->syncPresetBox();
                    if (safeThis->patchBrowser_ != nullptr) safeThis->patchBrowser_->reload();
                });
        };
        cb.onExportZip = [this] {
            fileChooser_ = std::make_unique<juce::FileChooser>("Export openHatter Patch Pack (.zip)", juce::File(), "*.zip");
            const juce::Component::SafePointer<OpenHatterEditor> safeThis(this);
            fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [safeThis](const juce::FileChooser& fc) {
                    if (safeThis == nullptr) return;
                    const auto dest = fc.getResult();
                    if (dest != juce::File()) safeThis->processor_.exportPatchPackZip(dest);
                });
        };
        cb.onCreateUserBank = [this](const juce::String& n) {
            processor_.createUserPatchBank(n);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onRenameUserBank = [this](const juce::String& id, const juce::String& n) {
            processor_.renameUserPatchBank(id, n);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onDuplicateUserBank = [this](const juce::String& id) {
            processor_.duplicateUserPatchBank(id);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onDeleteUserBank = [this](const juce::String& id) {
            processor_.deleteUserPatchBank(id);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
        };
        cb.onClose = [this] { layoutContent(); };
        patchBrowser_ = std::make_unique<suite::PatchBrowserComponent>(processor_.patchManager(), std::move(cb));
        patchBrowser_->setComponentID("patchLibraryOverlay");
        content_.addChildComponent(*patchBrowser_);
    }
    const bool show = !patchBrowser_->isVisible();
    if (show) {
        processor_.refreshPatchBanks();
        patchBrowser_->reload();
    }
    patchBrowser_->setVisible(show);
    if (show) patchBrowser_->toFront(true);
    layoutContent();
}

void OpenHatterEditor::toggleExtendedSettings() {
    if (presetBrowser_.isVisible()) showPresetBrowser(false);
    if (patchBrowser_ != nullptr) patchBrowser_->setVisible(false);
    if (settingsDialog_ == nullptr) {
        suite::HardwareRomInfo hw;
        hw.isHardwareEmulator = false;
        suite::ExtendedSettingsDialog::Callbacks cb;
        cb.onSettingsChanged = [this](const suite::ExtendedSettings& s) {
            processor_.applyExtendedSettings(s);
            setWantsKeyboardFocus(s.qwertyCaptureEnabled);
            hoverInfoBar_.setVisible(s.hoverBarEnabled);
            layoutContent();
        };
        cb.onSaveCcProfile = [this](const juce::File& f) { processor_.midiCc.saveProfile(f); };
        cb.onLoadCcProfile = [this](const juce::File& f) { processor_.midiCc.loadProfile(f); };
        cb.onSaveDefaults = [this] {
            processor_.extendedSettings().saveDefaults("openHatter");
        };
        cb.onClose = [this] { layoutContent(); };
        // Hide the controls whose settings openHatter does not read.
        const suite::ExtendedSettingsCapabilities caps{ .showZeroLatency = false, .showQuality = false,
            .showSafetyBuffer = false, .showTurboMidi = false, .showMulticore = false, .showOpenGl = false,
            .showAftertouch = false, .showMpe = false, .showMacros = false, .showTuningControls = false,
            .showVoiceControls = false, .showVoiceSpread = false, .showAuthenticDac = false, .showScrollWheel = false,
            .showTooltips = false, .showKeyboard = false, .showPostFxTab = false };
        settingsDialog_ = std::make_unique<suite::ExtendedSettingsDialog>(
            processor_.extendedSettings(), &processor_.midiCc, &processor_.mtsClient(), hw, std::move(cb), "openHatter", caps);
        settingsDialog_->setComponentID("extendedSettingsOverlay");
        content_.addChildComponent(*settingsDialog_);
    }
    const bool show = !settingsDialog_->isVisible();
    settingsDialog_->setVisible(show);
    if (show) settingsDialog_->toFront(true);
    layoutContent();
}

void OpenHatterEditor::paint(juce::Graphics& g) {
    g.fillAll(theme::kBackground);
    g.setColour(theme::kPanel);
    g.fillRect(0, 0, content_.getWidth(), 136);
    g.setColour(theme::kAccentBrass);
    for (int i = 0; i < 3; ++i)
        g.drawEllipse(22.0f, 27.0f + static_cast<float>(i) * 6.0f, 39.0f, 14.0f, 1.8f);
    g.setColour(theme::kText);
    g.setFont(juce::FontOptions(31.0f, juce::Font::bold));
    g.drawText("openHatter", 72, 13, 178, 38, juce::Justification::left);
    g.setColour(theme::kTextDim);
    g.setFont(juce::FontOptions(14.0f));
    g.drawText("Bronze & air hi-hat synth", 74, 49, 210, 22, juce::Justification::left);
    g.setColour(theme::kText.withAlpha(0.92f));
    g.setFont(juce::FontOptions(15.5f, juce::Font::bold));
    g.drawText("Preset", presetBox_.getX(), 7, presetBox_.getWidth(), 22, juce::Justification::left);
}

void OpenHatterEditor::resized() {
    content_.setBounds(getLocalBounds());
    layoutContent();
    processor_.setEditorSize(getWidth(), getHeight());
    juce::AudioProcessorEditor::resized();
}

void OpenHatterEditor::layoutContent() {
    const int width = content_.getWidth();
    auditionBtn_.setBounds(width - 155, 25, 133, 43);
    auto presetRow = juce::Rectangle<int>(300, 32, std::max(120, width - 467), 40);
    nextPresetBtn_.setBounds(presetRow.removeFromRight(40));
    presetRow.removeFromRight(4);
    prevPresetBtn_.setBounds(presetRow.removeFromRight(40));
    presetRow.removeFromRight(6);
    presetBox_.setBounds(presetRow);

    const int chromeTop = 92;
    const int tabTop = 140;
    const int bodyTop = 186;
    auto suite = juce::Rectangle<int>(22, chromeTop, std::max(0, width - 44), 38);
    lockBtn_.setBounds(suite.removeFromRight(110));
    suite.removeFromRight(8);
    suiteBar_.setBounds(suite);

    hatTab_.setBounds(22, tabTop, 78, 38);
    layersTab_.setBounds(104, tabTop, 92, 38);
    patternTab_.setBounds(200, tabTop, 100, 38);
    effectsTab_.setBounds(304, tabTop, 96, 38);
    detailBtn_.setBounds(width - 190, tabTop, 168, 38);
    auto body = content_.getLocalBounds().reduced(22, 0).withTrimmedTop(bodyTop);
    if (hoverInfoBar_.isVisible()) {
        hoverInfoBar_.setBounds(body.removeFromBottom(suite::HoverInfoBar::kBarHeight));
        body.removeFromBottom(4);
    } else {
        body.removeFromBottom(12);
    }
    presetBrowser_.setBounds(body);
    if (patchBrowser_ != nullptr && patchBrowser_->isVisible()) {
        patchBrowser_->setBounds(body);
        patchBrowser_->toFront(false);
    }
    if (settingsDialog_ != nullptr && settingsDialog_->isVisible()) {
        settingsDialog_->setBounds(body.reduced(8, 0));
        settingsDialog_->toFront(false);
    }
    synthPanel_.setBounds(body);
    performancePanel_.setBounds(body);
    effectsPanel_.setBounds(body);
    auto hat = body;
    // The monitor only shows while the envelope card keeps room for its plot, labels and knobs.
    constexpr int monitorHeight = 170;
    constexpr int outputHeight = 150;
    constexpr int gap = 8;
    constexpr int envelopeMinHeight = 340;
    const bool showMonitor = hat.getHeight() - outputHeight - gap >= envelopeMinHeight + monitorHeight + gap;
    midiPanel_.setVisible(page_ == Page::hat && !presetBrowser_.isVisible() && showMonitor);
    if (showMonitor) {
        midiPanel_.setBounds(hat.removeFromTop(monitorHeight));
        hat.removeFromTop(gap);
    }
    outputPanel_.setBounds(hat.removeFromBottom(outputHeight));
    hat.removeFromBottom(gap);
    envelopePanel_.setBounds(hat);
}
