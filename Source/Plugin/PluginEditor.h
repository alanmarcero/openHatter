#pragma once

#include "EdmLookAndFeel.h"
#include "ExtendedSettingsDialog.h"
#include "Panels.h"
#include "PatchBrowserComponent.h"
#include "PluginProcessor.h"
#include "PresetBrowser.h"
#include "PresetLibrary.h"
#include "SuiteBar.h"
#include "SuiteToolbar.h"
#include <memory>

class OpenHatterEditor : public juce::AudioProcessorEditor,
                         public juce::FileDragAndDropTarget,
                         private juce::Timer {
public:
    explicit OpenHatterEditor(OpenHatterProcessor& processorToEdit);
    ~OpenHatterEditor() override;
    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;
    bool performMidiAction(const juce::String& id);
    [[nodiscard]] bool canLockParameterInUi(const juce::String& paramId) const;
    [[nodiscard]] juce::PopupMenu buildLockMenuForParam(const juce::String& paramId);

private:
    class ContextMouseListener final : public juce::MouseListener {
    public:
        ContextMouseListener(OpenHatterProcessor& processor, juce::Component& root);
        void mouseDown(const juce::MouseEvent& event) override;

    private:
        OpenHatterProcessor& processor_;
        juce::Component& root_;
    };

    enum class Page { hat, layers, pattern, effects };
    void setPage(Page page);
    void layoutContent();
    void timerCallback() override;
    void syncPresetBox();
    void stepPreset(int delta);
    void refreshHistoryButtons();
    void showPresetBrowser(bool show);
    void updateHoverInfo();
    void togglePatchLibrary();
    void toggleExtendedSettings();

    OpenHatterProcessor& processor_;
    openhatter::ui::EdmLookAndFeel lookAndFeel_;
    // The editor scales this component, which holds every control at design size.
    juce::Component content_;
    suite::PresetLibrary presetLibrary_;
    suite::PresetBrowser presetBrowser_;
    MidiCcPopupGuard<juce::ComboBox> presetBox_;
    MidiCcPopupGuard<juce::TextButton> prevPresetBtn_{ "<" }, nextPresetBtn_{ ">" }, auditionBtn_{ "Preview hat" };
    MidiCcPopupGuard<juce::TextButton> hatTab_{ "Hat" }, layersTab_{ "Layers" }, patternTab_{ "Pattern" }, effectsTab_{ "Effects" };
    MidiCcPopupGuard<juce::TextButton> detailBtn_{ "Advanced controls" };
    suite::SuiteBar suiteBar_;
    suite::HoverInfoBar hoverInfoBar_;
    std::unique_ptr<suite::PatchBrowserComponent> patchBrowser_;
    std::unique_ptr<suite::ExtendedSettingsDialog> settingsDialog_;
    std::unique_ptr<juce::FileChooser> fileChooser_;
    MidiCcPopupGuard<juce::TextButton> lockBtn_{ "Lock in" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> lockAttachment_;
    openhatter::ui::MidiMonitorPanel midiPanel_;
    openhatter::ui::HatSynthPanel synthPanel_;
    openhatter::ui::OutputPanel outputPanel_;
    openhatter::ui::EnvelopePanel envelopePanel_;
    openhatter::ui::PerformancePanel performancePanel_;
    openhatter::ui::EffectsPanel effectsPanel_;
    ContextMouseListener contextMouseListener_;
    juce::TooltipWindow tooltipWindow_;
    Page page_ = Page::hat;

    MidiCcControlBindings midiCcControls_{processor_.parameters, processor_.midiCc};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenHatterEditor)
};
