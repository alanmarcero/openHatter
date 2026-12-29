#pragma once

#include "../suite/ExtendedSettings.h"
#include "../suite/LastSessionState.h"
#include "../suite/LockFreeQueue.h"
#include "../suite/MidiCcMapping.h"
#include "../suite/PatchBankManager.h"
#include "../suite/StandaloneAudioBridge.h"

#include "AbCompare.h"
#include "HatEngine.h"
#include "ParameterUndo.h"
#include "Parameters.h"
#include <array>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <set>
#include <vector>
#include <juce_audio_processors/juce_audio_processors.h>

class OpenHatterProcessor : public juce::AudioProcessor,
                            private juce::AudioProcessorValueTreeState::Listener,
                            private juce::AsyncUpdater,
                            private juce::Timer {
public:
    // The shared 1080 width. The Hat page stacks monitor, envelope and output, so it keeps its own, taller height.
    static constexpr int kEditorWidth = 1080;
    static constexpr int kEditorHeight = 960;
    static constexpr int kEditorMinWidth = 900;
    static constexpr int kEditorMinHeight = 700;
    static constexpr int kEditorMaxWidth = 1600;
    static constexpr int kEditorMaxHeight = 1280;

    OpenHatterProcessor();
    ~OpenHatterProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
    void processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "openHatter"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override { return currentProgram_.load(); }
    bool hasLegacySound() const noexcept { return legacySound_.load(); }
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    void triggerAudition() noexcept { auditionPending_.store(true); }
    void triggerPanic() noexcept;
    void servicePendingMidiProgram();

    suite::ExtendedSettings& extendedSettings() noexcept { return extendedSettings_; }
    const suite::ExtendedSettings& extendedSettings() const noexcept { return extendedSettings_; }
    void applyExtendedSettings(const suite::ExtendedSettings& next);
    suite::MtsEspClient& mtsClient() noexcept { return mtsClient_; }
    suite::PatchBankManager& patchManager() noexcept { return patchManager_; }

    void refreshPatchBanks();
    bool loadPatchRecord(const suite::PatchRecord& rec);
    bool saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId = {});
    void revertToSavedPatch();
    void initDefaultPatch();
    void mutateCurrentPatch(float amount);
    void copyPatchToClipboard();
    bool pastePatchFromClipboard();
    bool importPatchFile(const juce::File& file);
    bool exportPatchPackZip(const juce::File& dest);
    bool createUserPatchBank(const juce::String& name);
    bool renameUserPatchBank(const juce::String& bankId, const juce::String& newName);
    bool duplicateUserPatchBank(const juce::String& bankId);
    bool deleteUserPatchBank(const juce::String& bankId);
    [[nodiscard]] bool isHatLockedIn() const noexcept { return displayLockedIn.load(); }
    [[nodiscard]] bool isParamLocked(const juce::String& paramId) const;
    void setParamLocked(const juce::String& paramId, bool locked);
    void unlockAllParams();
    [[nodiscard]] bool hasAnyLock() const;
    void unlockAllLocks();

    void undo();
    void redo();
    [[nodiscard]] bool canUndo() const;
    [[nodiscard]] bool canRedo() const;

    void dispatchMidiActions();
    [[nodiscard]] int abSlot() const noexcept { return ab_.active(); }
    void selectAbSlot(int slot);
    // Copies the named slot onto the other slot. Hearing stays on the slot already selected.
    void copyAbSlot(int from, int to);

    void setEditorSize(int width, int height) noexcept;
    // Clamps a window into the editor limits. Width and height are independent.
    [[nodiscard]] static juce::Point<int> fitEditorSize(int width, int height) noexcept;
    [[nodiscard]] juce::Point<int> editorSize() const noexcept { return { editorWidth_, editorHeight_ }; }

    // Locked render when Lock In is on, otherwise a fresh offline hit that is not stored.
    [[nodiscard]] juce::MemoryBlock exportHatWav();
    // Writes that render to a file, then returns the file for a drag.
    [[nodiscard]] juce::File createHatWavFile();
    void serviceLockIn();

    [[nodiscard]] juce::String activeUserPreset() const;
    void loadUserPreset(const juce::ValueTree& state, const juce::String& name);
    // Names the sound as the loaded preset and clears the edit mark. An empty name means the factory program.
    void setLoadedPreset(const juce::String& name);
    [[nodiscard]] juce::ValueTree currentPresetTree();
    // The loaded preset's name, with " *" after an edit. Empty for a sound from an earlier bank.
    [[nodiscard]] juce::String presetDisplayName();

    juce::AudioProcessorValueTreeState parameters;
    MidiCcMapping midiCc{parameters};
    openhatter::params::ParamRefs paramRefs_{parameters};

    std::atomic<float> displayPeak{ 0.0f };
    std::atomic<float> displayBeatPhase{ -1.0f };
    std::atomic<float> displayBpm{ 138.0f };
    std::atomic<float> displayBeatsPerBar{ 4.0f };
    std::atomic<float> displayHatProgress{ 1.0f };
    std::atomic<float> displayVelocity{ 1.0f };
    std::atomic<int> displayMidiNoteNumber{ openhatter::core::kBaseMidiNote };
    std::atomic<float> displayMidiFrequency{ 261.625565f };
    std::atomic<uint32_t> displayTriggerCount{ 0 };
    std::atomic<bool> displayMidiNoteReceived{ false };
    std::atomic<bool> displayLockedIn{ false };
    // Learn compares these counts with the counts it saw when it armed.
    std::atomic<uint32_t> displayNoteCount{ 0 };
    std::atomic<int> displayLastController{ 0 };
    std::atomic<uint32_t> displayControllerCount{ 0 };

private:
    void timerCallback() override;
    void syncPresetFromParameters();
    [[nodiscard]] int readProgramIndexFromParameters() const noexcept;
    int lastMidiPreset_ = -1;
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void handleAsyncUpdate() override;
    void applyBinaryState(const void* data, int sizeInBytes, bool loadSessionExtras);
    [[nodiscard]] juce::MemoryBlock captureSlotState();
    void restoreSlotState(const juce::MemoryBlock& block);
    [[nodiscard]] std::vector<uint8_t> renderOfflineWav() const;
    void storeLockedWav(std::vector<uint8_t> wav);
    void clearLockedWav();
    [[nodiscard]] std::vector<uint8_t> copyLockedWav() const;
    [[nodiscard]] std::vector<uint8_t> copyHostLockedWav() const;
    [[nodiscard]] std::set<juce::String> paramLockSnapshot() const;
    [[nodiscard]] juce::String encodeLockedParams() const;
    void restoreLockedParams(const juce::String& encoded);

    static constexpr std::size_t kMidiEventCapacityPerBlock = 2048;
    std::unique_ptr<suite::ParameterUndo> parameterUndo_;
    suite::AbCompare ab_;
    openhatter::core::HatEngine engine_;
    std::array<openhatter::core::MidiTrigger, kMidiEventCapacityPerBlock> midiTriggers_{};
    std::array<openhatter::core::MidiCcEvent, kMidiEventCapacityPerBlock> midiCcEvents_{};
    std::atomic<bool> auditionPending_{ false };
    std::atomic<bool> panicPending_{ false };
    std::atomic<int> pendingMidiProgram_{ -1 };
    int midiBankMsb_ = 0;
    int midiBankLsb_ = 0;
    float pitchBendSemis_ = 0.0f;
    suite::ExtendedSettings extendedSettings_;
    mutable suite::TripleBuffer<suite::RtSettings> rtSettings_;
    suite::MtsEspClient mtsClient_;
    suite::PatchBankManager patchManager_;
    juce::File userBanksRoot_;
    juce::ValueTree lastLoadedState_;
    juce::ValueTree clipboardState_;
    std::atomic<int> currentProgram_{ 0 };
    std::atomic<bool> legacySound_{ false };
    std::atomic<bool> presetEdited_{ false };
    std::atomic<bool> restoring_{ false };
    std::atomic<bool> settingProgram_{ false };
    std::atomic<bool> hostPresetPending_{ false };
    std::atomic<bool> lockWasOn_{ false };
    std::atomic<bool> lockRenderPending_{ false };
    std::atomic<bool> clearLockRequested_{ false };
    double sampleRate_ = 0.0;
    std::vector<float> monoScratchR_{ std::size_t{ 4096 }, 0.0f };
    int editorWidth_ = kEditorWidth;
    int editorHeight_ = kEditorHeight;
    mutable std::mutex wavMutex_;
    std::vector<uint8_t> lockedWav_;
    mutable std::mutex paramLockMutex_;
    std::set<juce::String> lockedParams_;
    suite::LastSessionState lastSession_{ *this, "openHatter" };
};
