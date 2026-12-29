#include "PluginProcessor.h"
#include "../suite/MidiCcSpans.h"
#include "../suite/PresetLibrary.h"
#include "Parameters.h"
#include "PluginEditor.h"
#include "Presets.h"
#include <algorithm>
#include <cmath>
#include <ranges>
#include <string_view>

namespace {

void stripSlotExtras(juce::ValueTree& tree) {
    for (const char* key : { "ab_a", "ab_b", "ab_active", "editor_width", "editor_height" })
        tree.removeProperty(key, nullptr);
}

} // namespace

OpenHatterProcessor::OpenHatterProcessor()
    : AudioProcessor(BusesProperties()
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)
          .withOutput("Air", juce::AudioChannelSet::stereo(), false)
          .withOutput("Chick", juce::AudioChannelSet::stereo(), false)
          .withOutput("Reverb", juce::AudioChannelSet::stereo(), false)),
      parameters(*this, nullptr, "PARAMETERS", openhatter::params::createParameterLayout()) {
    parameterUndo_ = std::make_unique<suite::ParameterUndo>(*this,
        [this] {
            auto state = parameters.copyState();
            state.setProperty("legacy_sound", hasLegacySound(), nullptr);
            state.setProperty("preset_edited", presetEdited_.load(), nullptr);
            return state;
        },
        [this](const juce::ValueTree& state) {
            restoring_ = true;
            parameters.replaceState(state.createCopy());
            restoring_ = false;
            hostPresetPending_.store(false);
            legacySound_.store(static_cast<bool>(state.getProperty("legacy_sound")));
            presetEdited_.store(static_cast<bool>(state.getProperty("preset_edited")));
            currentProgram_ = readProgramIndexFromParameters();
        },
        [this] { return static_cast<size_t>(ab_.active()); });
    setCurrentProgram(0);
    std::ranges::for_each(getParameters(), [this](juce::AudioProcessorParameter* parameter) {
        parameters.addParameterListener(dynamic_cast<juce::RangedAudioParameter*>(parameter)->getParameterID(), this);
    });
    parameterUndo_->clearAll();
    ab_.prime(captureSlotState());
    (void)suite::StandaloneAudioBridge::instance();
    extendedSettings_.qwertyCaptureEnabled = (wrapperType == wrapperType_Standalone);
    if (wrapperType != wrapperType_Undefined)
        extendedSettings_.loadDefaults("openHatter");
    rtSettings_.publish(extendedSettings_.rt);
    userBanksRoot_ = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                         .getChildFile("Alan Marcero")
                         .getChildFile("openHatter")
                         .getChildFile("UserBanks");
    patchManager_ = suite::PatchBankManager("openHatter");
    if (wrapperType != wrapperType_Undefined)
        patchManager_.loadDatabase();
    refreshPatchBanks();
    lastLoadedState_ = currentPresetTree();
    lastSession_.initialize();
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr) startTimerHz(30);
}

OpenHatterProcessor::~OpenHatterProcessor() {
    stopTimer();
    cancelPendingUpdate();
    lastSession_.shutdown();
    std::ranges::for_each(getParameters(), [this](juce::AudioProcessorParameter* parameter) {
        parameters.removeParameterListener(dynamic_cast<juce::RangedAudioParameter*>(parameter)->getParameterID(), this);
    });
}

int OpenHatterProcessor::readProgramIndexFromParameters() const noexcept {
    const auto* presetParam = parameters.getRawParameterValue(openhatter::params::kPreset);
    if (presetParam == nullptr)
        return currentProgram_.load();
    const auto* bankParam = parameters.getRawParameterValue(openhatter::params::kPresetBank);
    const int bank = bankParam != nullptr ? static_cast<int>(std::lround(bankParam->load())) : 0;
    return std::clamp(static_cast<int>(std::lround(presetParam->load())) + 56 * bank, 0,
                      static_cast<int>(openhatter::presets::factoryPresets().size()) - 1);
}

void OpenHatterProcessor::syncPresetFromParameters() {
    const auto preset = midiCc.overrideFor(openhatter::params::kPreset);
    const auto bank = midiCc.overrideFor(openhatter::params::kPresetBank);
    const bool hostChanged = hostPresetPending_.exchange(false);
    if (!preset && !bank && !hostChanged) {
        lastMidiPreset_ = -1;
        return;
    }
    const auto* rawPreset = parameters.getRawParameterValue(openhatter::params::kPreset);
    const auto* rawBank = parameters.getRawParameterValue(openhatter::params::kPresetBank);
    const int slot = preset ? static_cast<int>(std::lround(*preset))
                            : (hostChanged && rawPreset != nullptr ? static_cast<int>(std::lround(rawPreset->load()))
                                                                   : getCurrentProgram() % 56);
    const int bankIndex = bank ? static_cast<int>(std::lround(*bank))
                               : (rawBank != nullptr ? static_cast<int>(std::lround(rawBank->load())) : 0);
    const int index = std::clamp(slot + 56 * bankIndex, 0, getNumPrograms() - 1);
    const bool midiTriggered = preset.has_value() || bank.has_value();
    if ((hostChanged || (midiTriggered && index != lastMidiPreset_)) && index != getCurrentProgram()) {
        if (!isParamLocked(openhatter::params::kPreset) && !isParamLocked(openhatter::params::kPresetBank))
            setCurrentProgram(index);
    }
    lastMidiPreset_ = midiTriggered ? index : -1;
}

void OpenHatterProcessor::timerCallback() {
    servicePendingMidiProgram();
    dispatchMidiActions();
    serviceLockIn();
}

void OpenHatterProcessor::triggerPanic() noexcept {
    panicPending_.store(true, std::memory_order_release);
    midiCc.clearPerformance();
}

void OpenHatterProcessor::servicePendingMidiProgram() {
    const int target = pendingMidiProgram_.exchange(-1, std::memory_order_acq_rel);
    if (target >= 0 && target < getNumPrograms())
        setCurrentProgram(target);
}

void OpenHatterProcessor::applyExtendedSettings(const suite::ExtendedSettings& next) {
    extendedSettings_ = next;
    rtSettings_.publish(extendedSettings_.rt);
    lastSession_.markDirty();
}

void OpenHatterProcessor::dispatchMidiActions() {
    servicePendingMidiProgram();
    syncPresetFromParameters();
    juce::String id;
    while (midiCc.popAction(id)) {
        if (id == "panic") {
            triggerPanic();
            continue;
        }
        if (auto* editor = dynamic_cast<OpenHatterEditor*>(getActiveEditor()))
            if (editor->performMidiAction(id)) continue;
        if (id == "next" || id == "previous") {
            const int step = id == "next" ? 1 : -1;
            setCurrentProgram((getCurrentProgram() + step + getNumPrograms()) % getNumPrograms());
        } else if (id == "undo") undo();
        else if (id == "redo") redo();
        else if (id == "slotA") selectAbSlot(0);
        else if (id == "slotB") selectAbSlot(1);
        else if (id == "copyA") copyAbSlot(0, 1);
        else if (id == "copyB") copyAbSlot(1, 0);
        else if (id == "export") {
            const auto file = createHatWavFile();
            if (file.existsAsFile()) file.revealToUser();
        }
    }
}

void OpenHatterProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    sampleRate_ = sampleRate;
    monoScratchR_.assign(static_cast<std::size_t>(std::max(samplesPerBlock, 4096)), 0.0f);
    engine_.prepare(sampleRate);
}

bool OpenHatterProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    if (layouts.getMainInputChannelSet() != juce::AudioChannelSet::disabled()) {
        return false;
    }
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;
    for (int bus = 1; bus < layouts.outputBuses.size(); ++bus) {
        const auto& channels = layouts.outputBuses[bus];
        if (channels != juce::AudioChannelSet::disabled() && channels != juce::AudioChannelSet::stereo())
            return false;
    }
    return true;
}

void OpenHatterProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int totalBufCh = buffer.getNumChannels();
    if (numSamples <= 0 || totalBufCh <= 0) {
        return;
    }
    for (int ch = 0; ch < totalBufCh; ++ch) {
        buffer.clear(ch, 0, numSamples);
    }

    // Bounds-checked directly against buffer.getNumChannels() so mono/partial buffers never read OOB.
    const int bus0Ch = getChannelCountOfBus(false, 0);
    const int mainCh = std::min(totalBufCh, std::max(1, bus0Ch));
    const bool isMonoMain = (mainCh < 2);

    openhatter::core::Transport transport;
    if (auto* playHead = getPlayHead()) {
        if (auto posOpt = playHead->getPosition()) {
            if (posOpt->getBpm()) {
                transport.bpm = *posOpt->getBpm();
                displayBpm.store(static_cast<float>(transport.bpm));
            }
            if (posOpt->getPpqPosition()) {
                transport.ppqPosition = *posOpt->getPpqPosition();
            }
            if (posOpt->getTimeSignature()) {
                transport.beatsPerBar = static_cast<double>(posOpt->getTimeSignature()->numerator);
                displayBeatsPerBar.store(static_cast<float>(transport.beatsPerBar));
            }
            transport.isPlaying = posOpt->getIsPlaying()
                || (wrapperType == wrapperType_Standalone && !posOpt->getPpqPosition());
        }
    }

    const auto rt = rtSettings_.read();
    if (panicPending_.exchange(false, std::memory_order_acq_rel)) {
        engine_.panic();
        pitchBendSemis_ = 0.0f;
    }

    int chOff = bus0Ch;
    const auto safeStereoBusOffset = [&](int busIdx) -> int {
        if (busIdx >= getBusCount(false)) return -1;
        const int busCh = getChannelCountOfBus(false, busIdx);
        const int off = chOff;
        chOff += busCh;
        if (getBus(false, busIdx)->isEnabled() && busCh >= 2 && off >= 0 && off + 2 <= totalBufCh)
            return off;
        return -1;
    };
    const int airCh = safeStereoBusOffset(1);
    const int chickCh = safeStereoBusOffset(2);
    const int reverbCh = safeStereoBusOffset(3);

    const double beatsPerSample = (std::isfinite(transport.bpm) && transport.bpm > 0.0 ? transport.bpm : 138.0) / (60.0 * sampleRate_);
    const auto scaleType = static_cast<suite::ScaleLockType>(rt.scaleLockType);
    auto nextMidi = midi.cbegin();
    bool audition = auditionPending_.exchange(false);
    float blockPeak = 0.0f;
    const auto renderSpan = [&](int start, int length) {
        auto position = transport;
        if (start != 0 && position.ppqPosition) *position.ppqPosition += start * beatsPerSample;
        std::size_t triggerCount = 0;
        std::size_t ccEventCount = 0;
        const auto appendTrigger = [this, &triggerCount](const openhatter::core::MidiTrigger& trigger) noexcept {
            if (triggerCount < midiTriggers_.size())
                midiTriggers_[triggerCount++] = trigger;
        };
        const auto appendCcEvent = [this, &ccEventCount](const openhatter::core::MidiCcEvent& event) noexcept {
            if (ccEventCount < midiCcEvents_.size())
                midiCcEvents_[ccEventCount++] = event;
        };
        int auditionNote = displayMidiNoteNumber.load(std::memory_order_relaxed);
        bool sustainChanged = false;
        bool sustainValue = false;

        for (; nextMidi != midi.cend(); ++nextMidi) {
            const auto meta = *nextMidi;
            if (meta.samplePosition >= start + length) break;
            if (meta.numBytes > 3) continue;
            const int offset = std::max(0, meta.samplePosition - start);
            const auto msg = meta.getMessage();
            if (rt.midiChannelFilter > 0 && msg.getChannel() > 0 && msg.getChannel() != rt.midiChannelFilter)
                continue;
            if (msg.isNoteOn()) {
                const int rawNote = msg.getNoteNumber();
                const int note = (scaleType == suite::ScaleLockType::Off)
                    ? rawNote
                    : suite::applyScaleLock(rawNote, rt.scaleLockRoot, scaleType);
                const float vel = suite::shapeCurve01(msg.getFloatVelocity(), rt.velocityCurve);
                auditionNote = note;
                displayMidiNoteNumber.store(auditionNote, std::memory_order_relaxed);
                displayNoteCount.fetch_add(1);
                displayMidiFrequency.store(openhatter::core::midiNoteToHz(auditionNote), std::memory_order_relaxed);
                displayMidiNoteReceived.store(true, std::memory_order_relaxed);
                displayVelocity.store(vel, std::memory_order_relaxed);
                appendTrigger({
                    .sampleOffset = offset,
                    .noteNumber = note,
                    .velocity = vel,
                    .audition = false,
                    .midiChannel = msg.getChannel()
                });
            } else if (msg.isNoteOff()) {
                const int rawNote = msg.getNoteNumber();
                const int note = (scaleType == suite::ScaleLockType::Off)
                    ? rawNote
                    : suite::applyScaleLock(rawNote, rt.scaleLockRoot, scaleType);
                appendTrigger({
                    .sampleOffset = offset,
                    .noteNumber = note,
                    .midiChannel = msg.getChannel(),
                    .noteOff = true
                });
            } else if (msg.isPitchWheel()) {
                const float range = rt.pitchBendRangeOverride > 0 ? static_cast<float>(rt.pitchBendRangeOverride) : 2.0f;
                const float norm = (static_cast<float>(msg.getPitchWheelValue()) - 8192.0f) / 8192.0f;
                pitchBendSemis_ = norm * range;
            } else if (msg.isProgramChange()) {
                if (!rt.ignoreProgramChange) {
                    const int bankOffset = (midiBankMsb_ * 128 + midiBankLsb_) * 128;
                    const int target = bankOffset + msg.getProgramChangeNumber();
                    const int total = getNumPrograms();
                    if (total > 0 && target >= 0 && target < total) {
                        pendingMidiProgram_.store(target, std::memory_order_release);
                        midiCc.clearPerformance();
                    }
                }
            } else if (msg.isController()) {
                const int ccNum = msg.getControllerNumber();
                const int ccVal = msg.getControllerValue();
                if (ccNum == 121) {
                    midiCc.clearPerformance();
                    pitchBendSemis_ = 0.0f;
                } else if (ccNum == 120) {
                    pitchBendSemis_ = 0.0f;
                } else if (!midiCc.hasMapping(ccNum)) {
                    if (ccNum == 0) midiBankMsb_ = ccVal;
                    else if (ccNum == 32) midiBankLsb_ = ccVal;
                    else if (ccNum == 64) {
                        sustainChanged = true;
                        sustainValue = rt.sustainInverted ? (ccVal < 64) : (ccVal >= 64);
                    }
                }
                appendCcEvent({
                    .sampleOffset = offset,
                    .controller = ccNum,
                    .value = ccVal
                });
                // Hosts send CC 120 and up on stop, so Learn skips them.
                if (ccNum < 120) {
                    displayLastController.store(ccNum);
                    displayControllerCount.fetch_add(1);
                }
            }
        }

        if (midiCc.takePreview()) audition = true;
        if (audition) {
            audition = false;
            appendTrigger({
                .sampleOffset = 0,
                .noteNumber = auditionNote,
                .velocity = 1.0f,
                .audition = true
            });
        }

        openhatter::core::LayerOutputBuffers layerOutputs;
        if (airCh >= 0) {
            layerOutputs.airLeft = buffer.getWritePointer(airCh, start);
            layerOutputs.airRight = buffer.getWritePointer(airCh + 1, start);
        }
        if (chickCh >= 0) {
            layerOutputs.chickLeft = buffer.getWritePointer(chickCh, start);
            layerOutputs.chickRight = buffer.getWritePointer(chickCh + 1, start);
        }
        if (reverbCh >= 0) {
            layerOutputs.reverbLeft = buffer.getWritePointer(reverbCh, start);
            layerOutputs.reverbRight = buffer.getWritePointer(reverbCh + 1, start);
        }
        auto settings = openhatter::params::readSettings(paramRefs_, &midiCc);
        settings.synth.pitchBendSemitones = pitchBendSemis_;
        if (sustainChanged) engine_.setSustain(sustainValue, settings);
        if (isMonoMain) {
            if (static_cast<std::size_t>(length) <= monoScratchR_.size()) {
                std::fill_n(monoScratchR_.data(), static_cast<std::size_t>(length), 0.0f);
                float* channelPointers[2] = { buffer.getWritePointer(0, start), monoScratchR_.data() };
                engine_.process(settings, position,
                                std::span<const openhatter::core::MidiTrigger>(midiTriggers_.data(), triggerCount),
                                channelPointers, 2, length,
                                std::span<const openhatter::core::MidiCcEvent>(midiCcEvents_.data(), ccEventCount),
                                &layerOutputs);
                float* outL = buffer.getWritePointer(0, start);
                for (int i = 0; i < length; ++i)
                    outL[i] = 0.5f * (outL[i] + monoScratchR_[static_cast<std::size_t>(i)]);
                blockPeak = std::max(blockPeak, engine_.currentPeak());
            }
        } else {
            float* channelPointers[2] = { buffer.getWritePointer(0, start), buffer.getWritePointer(1, start) };
            engine_.process(settings, position,
                            std::span<const openhatter::core::MidiTrigger>(midiTriggers_.data(), triggerCount),
                            channelPointers, 2, length,
                            std::span<const openhatter::core::MidiCcEvent>(midiCcEvents_.data(), ccEventCount),
                            &layerOutputs);
            blockPeak = std::max(blockPeak, engine_.currentPeak());
        }
    };
    const int monoMaxSpan = isMonoMain ? static_cast<int>(monoScratchR_.size()) : 0;
    const auto renderChunks = [&](int spanStart, int spanLen) {
        if (monoMaxSpan > 0 && spanLen > monoMaxSpan) {
            int pos = 0;
            while (pos < spanLen) {
                const int chunk = std::min(spanLen - pos, monoMaxSpan);
                renderSpan(spanStart + pos, chunk);
                pos += chunk;
            }
            return;
        }
        renderSpan(spanStart, spanLen);
    };
    renderMidiCcSpans(midi, numSamples, midiCc, [&](int spanStart, int spanLen) {
        // A span applies pitch bend and sustain from its first sample, so start a new span at each of them.
        int start = spanStart;
        for (const auto meta : midi) {
            if (meta.samplePosition <= start || meta.samplePosition >= spanStart + spanLen || meta.numBytes > 3) continue;
            const auto msg = meta.getMessage();
            if (!msg.isPitchWheel() && !(msg.isController() && msg.getControllerNumber() == 64)) continue;
            renderChunks(start, meta.samplePosition - start);
            start = meta.samplePosition;
        }
        renderChunks(start, spanStart + spanLen - start);
    });
    if (wrapperType == wrapperType_Standalone) {
        auto& bridge = suite::StandaloneAudioBridge::instance();
        float* outL = buffer.getWritePointer(0);
        float* outR = isMonoMain ? nullptr : buffer.getWritePointer(1);
        bridge.mixMetronomeIfEnabled(outL, outR, numSamples, sampleRate_);
        const float* chans[2] = { buffer.getReadPointer(0), isMonoMain ? buffer.getReadPointer(0) : buffer.getReadPointer(1) };
        bridge.tapAudioBlock(chans, isMonoMain ? 1 : 2, numSamples);
    }

    // The meter reads with exchange, so keep the loudest block since its last read.
    float shownPeak = displayPeak.load();
    while (blockPeak > shownPeak && !displayPeak.compare_exchange_weak(shownPeak, blockPeak)) {}
    displayBeatPhase.store(engine_.currentBeatPhase());
    displayHatProgress.store(engine_.currentHatProgress());
    displayTriggerCount.store(engine_.triggerSerial());
}

double OpenHatterProcessor::getTailLengthSeconds() const {
    const auto settings = openhatter::params::readSettings(paramRefs_, &midiCc);
    const float scale = std::clamp(settings.synth.decayScale, 0.25f, 2.0f);
    const float airMs = settings.synth.noiseAttackMs + settings.synth.noiseHoldMs
        + settings.synth.noiseDecayMs * scale;
    const float bodyMs = settings.synth.bodyLevel > 0.001f
        ? settings.synth.noiseAttackMs + settings.synth.bodyDecayMs * scale
        : 0.0f;
    const float dryTailMs = std::max(airMs, bodyMs);
    const float synthTailMs = std::max({ dryTailMs, settings.synth.reverbDecayMs, settings.synth.reverbGateMs });
    const float releaseMs = settings.synth.fullAdsrEnabled
        ? std::clamp(settings.synth.ampReleaseMs, 0.0f, 20000.0f)
        : 0.0f;
    const float preRollMs = static_cast<float>(std::clamp(settings.synth.preChickCount, 1, 5) - 1)
        * std::max(0.0f, settings.synth.preChickSpreadMs);
    const float dynamicsTailMs = std::max(settings.effects.compressor.releaseMs, settings.effects.limiter.releaseMs);
    const float reverseTailMs = settings.effects.reverseMode == openhatter::core::ReverseSyncMode::Off ? 0.0f : 2000.0f;
    // The echo (0.38 feedback, 0.68 out) falls to -60 dB after 7.8 dotted-sixteenth repeats, at the tempo it clamps to.
    const float reportedBpm = displayBpm.load();
    const float echoBpm = std::isfinite(reportedBpm) && reportedBpm > 0.0f ? std::clamp(reportedBpm, 40.0f, 260.0f) : 138.0f;
    const float echoTailMs = settings.effects.echoMix > 0.001f ? 7.8f * 375.0f * 60.0f / echoBpm : 0.0f;
    const float tailMs = releaseMs + preRollMs + synthTailMs + dynamicsTailMs + echoTailMs + 80.0f;
    return std::max(tailMs, reverseTailMs) * 0.001;
}

void OpenHatterProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    // Run the engine so a note-off during bypass still releases its voice.
    processBlock(buffer, midi);
    buffer.clear();
    displayPeak.store(0.0f);
}

juce::AudioProcessorEditor* OpenHatterProcessor::createEditor() {
    return new OpenHatterEditor(*this);
}

int OpenHatterProcessor::getNumPrograms() {
    return static_cast<int>(openhatter::presets::factoryPresets().size());
}

const juce::String OpenHatterProcessor::getProgramName(int index) {
    const auto& presets = openhatter::presets::factoryPresets();
    if (index >= 0 && index < static_cast<int>(presets.size())) {
        return presets[static_cast<size_t>(index)].name;
    }
    return {};
}

void OpenHatterProcessor::setCurrentProgram(int index) {
    const auto& presets = openhatter::presets::factoryPresets();
    if (index >= 0 && index < static_cast<int>(presets.size())) {
        auto lockedParams = paramLockSnapshot();
        if (extendedSettings_.rt.lockMasterSection) {
            lockedParams.insert(openhatter::params::kOutputGain);
            lockedParams.insert(openhatter::params::kLimiterEnabled);
            lockedParams.insert(openhatter::params::kLimiterCeiling);
        }
        const bool presetLocked = lockedParams.contains(openhatter::params::kPreset)
            || lockedParams.contains(openhatter::params::kPresetBank);
        if (!presetLocked)
            currentProgram_ = index;
        parameterUndo_->beginChange();
        settingProgram_.store(true);
        openhatter::presets::apply(presets[static_cast<size_t>(index)], parameters, lockedParams);
        if (!presetLocked) {
            midiCc.clearOverrideFor(openhatter::params::kPresetBank);
            midiCc.clearOverrideFor(openhatter::params::kPreset);
            // Keep legacy Preset Index (0..55) and Preset Bank (0..1) automation ranges unchanged.
            if (index < 112) {
                if (auto* bank = parameters.getParameter(openhatter::params::kPresetBank))
                    bank->setValueNotifyingHost(bank->convertTo0to1(static_cast<float>(index / 56)));
                if (auto* param = parameters.getParameter(openhatter::params::kPreset))
                    param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(index % 56)));
            }
        }
        hostPresetPending_.store(false);
        settingProgram_.store(false);
        setLoadedPreset({});
        parameterUndo_->endChange();
        lastLoadedState_ = currentPresetTree();
        patchManager_.recordRecent("factory:" + juce::String(index));
        updateHostDisplay(ChangeDetails().withProgramChanged(true).withNonParameterStateChanged(true));
        lastSession_.markDirty();
    }
}

void OpenHatterProcessor::getStateInformation(juce::MemoryBlock& destData) {
    auto* manager = juce::MessageManager::getInstanceWithoutCreating();
    if (manager == nullptr || manager->isThisTheMessageThread())
        serviceLockIn();
    ab_.storeActive(captureSlotState());
    auto state = parameters.copyState();
    stripSlotExtras(state);
    state.setProperty("preset_catalog_version", 7, nullptr);
    state.setProperty("program", currentProgram_.load(), nullptr);
    state.setProperty("legacy_sound", hasLegacySound(), nullptr);
    state.setProperty("preset_edited", presetEdited_.load(), nullptr);
    state.setProperty("locked_params", encodeLockedParams(), nullptr);
    const auto wav = copyHostLockedWav();
    if (!wav.empty())
        state.setProperty("locked_wav", juce::MemoryBlock(wav.data(), wav.size()).toBase64Encoding(), nullptr);
    state.setProperty("editor_width", editorWidth_, nullptr);
    state.setProperty("editor_height", editorHeight_, nullptr);
    state.setProperty("ab_active", ab_.active(), nullptr);
    state.setProperty("ab_a", ab_.slot(0).toBase64Encoding(), nullptr);
    state.setProperty("ab_b", ab_.slot(1).toBase64Encoding(), nullptr);
    midiCc.writeState(state);
    if (auto extXml = extendedSettings_.toXml()) {
        auto extTree = juce::ValueTree::fromXml(*extXml);
        if (extTree.isValid()) {
            if (auto prev = state.getChildWithName("OpenAMExtendedSettings"); prev.isValid())
                state.removeChild(prev, nullptr);
            state.appendChild(extTree, nullptr);
        }
    }
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void OpenHatterProcessor::setStateInformation(const void* data, int sizeInBytes) {
    if (lastSession_.shouldIgnoreIncomingState())
        return;
    {
        auto suppressDirty = lastSession_.suppressMarkingDirty();
        applyBinaryState(data, sizeInBytes, true);
        parameterUndo_->clearAll();
    }
    lastSession_.onExternalStateRestored();
}

bool OpenHatterProcessor::isParamLocked(const juce::String& paramId) const {
    std::lock_guard<std::mutex> guard(paramLockMutex_);
    return lockedParams_.contains(paramId);
}

void OpenHatterProcessor::setParamLocked(const juce::String& paramId, bool locked) {
    if (paramId.isEmpty())
        return;
    {
        std::lock_guard<std::mutex> guard(paramLockMutex_);
        if (locked)
            lockedParams_.insert(paramId);
        else
            lockedParams_.erase(paramId);
    }
    lastSession_.markDirty();
}

void OpenHatterProcessor::unlockAllParams() {
    {
        std::lock_guard<std::mutex> guard(paramLockMutex_);
        lockedParams_.clear();
    }
    lastSession_.markDirty();
}

bool OpenHatterProcessor::hasAnyLock() const {
    std::lock_guard<std::mutex> guard(paramLockMutex_);
    return !lockedParams_.empty();
}

void OpenHatterProcessor::unlockAllLocks() {
    unlockAllParams();
}

std::set<juce::String> OpenHatterProcessor::paramLockSnapshot() const {
    std::lock_guard<std::mutex> guard(paramLockMutex_);
    return lockedParams_;
}

juce::String OpenHatterProcessor::encodeLockedParams() const {
    std::lock_guard<std::mutex> guard(paramLockMutex_);
    juce::StringArray ids;
    for (const auto& id : lockedParams_)
        ids.add(id);
    return ids.joinIntoString(",");
}

void OpenHatterProcessor::restoreLockedParams(const juce::String& encoded) {
    std::set<juce::String> restored;
    for (const auto& token : juce::StringArray::fromTokens(encoded, ",", "")) {
        if (token.isNotEmpty())
            restored.insert(token);
    }
    std::lock_guard<std::mutex> guard(paramLockMutex_);
    lockedParams_ = std::move(restored);
}

void OpenHatterProcessor::undo() { parameterUndo_->undo(); }

void OpenHatterProcessor::redo() { parameterUndo_->redo(); }

bool OpenHatterProcessor::canUndo() const { return parameterUndo_->canUndo(); }

bool OpenHatterProcessor::canRedo() const { return parameterUndo_->canRedo(); }

void OpenHatterProcessor::selectAbSlot(int slot) {
    slot = slot == 1 ? 1 : 0;
    if (slot == ab_.active())
        return;
    ab_.storeActive(captureSlotState());
    ab_.setActive(slot);
    restoreSlotState(ab_.slot(slot));
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenHatterProcessor::copyAbSlot(int from, int to) {
    from = from == 1 ? 1 : 0;
    to = to == 1 ? 1 : 0;
    if (from == to)
        return;
    ab_.storeActive(captureSlotState());
    ab_.copySlot(from, to);
    parameterUndo_->clearSlot(to);
    if (ab_.active() == to)
        restoreSlotState(ab_.slot(to));
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenHatterProcessor::setEditorSize(int width, int height) noexcept {
    const auto fitted = fitEditorSize(width, height);
    if (fitted.x != editorWidth_ || fitted.y != editorHeight_) {
        editorWidth_ = fitted.x;
        editorHeight_ = fitted.y;
        if (getActiveEditor() != nullptr)
            lastSession_.markDirty();
    }
}

juce::Point<int> OpenHatterProcessor::fitEditorSize(int width, int height) noexcept {
    return { std::clamp(width, kEditorMinWidth, kEditorMaxWidth),
             std::clamp(height, kEditorMinHeight, kEditorMaxHeight) };
}

juce::MemoryBlock OpenHatterProcessor::exportHatWav() {
    if (clearLockRequested_.exchange(false))
        clearLockedWav();
    serviceLockIn();
    auto wav = copyLockedWav();
    if (wav.empty())
        wav = renderOfflineWav();
    return { wav.data(), wav.size() };
}

juce::File OpenHatterProcessor::createHatWavFile() {
    const auto wav = exportHatWav();
    if (wav.getSize() < 12)
        return {};
    auto directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("Alan Marcero")
                         .getChildFile("openHatter");
    directory.createDirectory();
    const auto staleCutoff = juce::Time::getCurrentTime() - juce::RelativeTime::hours(12);
    std::ranges::for_each(directory.findChildFiles(juce::File::findFiles, false, "openHatter-hat*.wav"),
                          [staleCutoff](const juce::File& oldFile) {
                              if (oldFile.getLastModificationTime() < staleCutoff)
                                  oldFile.deleteFile();
                          });
    auto file = directory.getNonexistentChildFile("openHatter-hat", ".wav", false);
    if (file.existsAsFile())
        file.deleteFile();
    if (!file.replaceWithData(wav.getData(), wav.getSize()))
        return {};
    return file;
}

void OpenHatterProcessor::serviceLockIn() {
    const bool want = midiCc.valueFor(openhatter::params::kLockIn) > 0.5f;
    const bool was = lockWasOn_.exchange(want);
    if (!want) {
        lockRenderPending_.store(false);
        if (was) clearLockedWav();
        return;
    }
    if (!lockRenderPending_.exchange(false) && was)
        return;
    storeLockedWav(renderOfflineWav());
}

juce::String OpenHatterProcessor::activeUserPreset() const {
    return parameters.state.getProperty("user_preset").toString();
}

void OpenHatterProcessor::loadUserPreset(const juce::ValueTree& state, const juce::String& name) {
    std::vector<std::pair<juce::String, float>> values;
    bool hasExtraAir = false;
    bool hasHissColor = false;
    bool hasHissDensity = false;
    bool hasShakerGrain = false;
    std::ranges::for_each(std::views::iota(0, state.getNumChildren()), [&](int childIdx) {
        const auto child = state.getChild(childIdx);
        const auto id = child.getProperty("id").toString();
        if (id.isEmpty() || id == openhatter::params::kPreset || id == openhatter::params::kPresetBank || id == openhatter::params::kLockIn)
            return;
        if (id == openhatter::params::kExtraAirType) hasExtraAir = true;
        if (id == openhatter::params::kHissColor) hasHissColor = true;
        if (id == openhatter::params::kHissDensity) hasHissDensity = true;
        if (id == openhatter::params::kShakerGrain) hasShakerGrain = true;
        values.emplace_back(id, static_cast<float>(child.getProperty("value")));
    });
    if (!hasExtraAir) values.emplace_back(openhatter::params::kExtraAirType, 0.0f);
    if (!hasHissColor) values.emplace_back(openhatter::params::kHissColor, 0.0f);
    if (!hasHissDensity) values.emplace_back(openhatter::params::kHissDensity, 0.35f);
    if (!hasShakerGrain) values.emplace_back(openhatter::params::kShakerGrain, 0.0f);
    parameterUndo_->beginChange();
    auto lockedParams = paramLockSnapshot();
    if (extendedSettings_.rt.lockMasterSection) {
        lockedParams.insert(openhatter::params::kOutputGain);
        lockedParams.insert(openhatter::params::kLimiterEnabled);
        lockedParams.insert(openhatter::params::kLimiterCeiling);
    }
    openhatter::presets::applyValues(values, parameters, lockedParams);
    setLoadedPreset(name);
    parameterUndo_->endChange();
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenHatterProcessor::setLoadedPreset(const juce::String& name) {
    legacySound_.store(false);
    parameters.state.setProperty("user_preset", name, nullptr);
    presetEdited_.store(false);
}

juce::String OpenHatterProcessor::presetDisplayName() {
    if (hasLegacySound())
        return {};
    auto name = activeUserPreset();
    if (name.isEmpty())
        name = getProgramName(getCurrentProgram());
    if (presetEdited_.load())
        name << " *";
    return name;
}

juce::ValueTree OpenHatterProcessor::currentPresetTree() {
    auto tree = parameters.copyState();
    stripSlotExtras(tree);
    std::ranges::for_each(std::array{ "locked_wav", "locked_params", "preset_catalog_version", "legacy_sound", "user_preset", "preset_edited" },
        [&tree](const char* key) { tree.removeProperty(key, nullptr); });
    std::vector<juce::ValueTree> drop;
    for (const auto& child : tree) {
        const auto id = child.getProperty("id").toString();
        if (id == openhatter::params::kPreset || id == openhatter::params::kPresetBank || id == openhatter::params::kLockIn)
            drop.push_back(child);
    }
    for (const auto& child : drop)
        tree.removeChild(child, nullptr);
    return tree;
}

void OpenHatterProcessor::parameterChanged(const juce::String& parameterID, float newValue) {
    if (restoring_)
        return;
    if (parameterID == openhatter::params::kPreset || parameterID == openhatter::params::kPresetBank) {
        if (!settingProgram_.load()) {
            hostPresetPending_.store(true);
            if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
                triggerAsyncUpdate();
        }
        return;
    }
    if (parameterID != openhatter::params::kLockIn) {
        presetEdited_.store(true);
        return;
    }
    const bool want = newValue > 0.5f;
    const bool was = lockWasOn_.exchange(want);
    if (want && !was)
        lockRenderPending_.store(true);
    if (!want && was)
        clearLockRequested_.store(true);
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
        triggerAsyncUpdate();
}

void OpenHatterProcessor::handleAsyncUpdate() {
    syncPresetFromParameters();
    if (clearLockRequested_.exchange(false))
        clearLockedWav();
    serviceLockIn();
}

void OpenHatterProcessor::applyBinaryState(const void* data, int sizeInBytes, bool loadSessionExtras) {
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName(parameters.state.getType()))
        return;
    auto state = juce::ValueTree::fromXml(*xmlState);
    const int editorW = static_cast<int>(state.getProperty("editor_width", 0));
    const int editorH = static_cast<int>(state.getProperty("editor_height", 0));
    const int abActive = static_cast<int>(state.getProperty("ab_active", 0));
    const auto encodedA = state.getProperty("ab_a").toString();
    const auto encodedB = state.getProperty("ab_b").toString();
    juce::MemoryBlock wavBlock;
    const bool hadWav = state.hasProperty("locked_wav")
        && wavBlock.fromBase64Encoding(state.getProperty("locked_wav").toString());
    stripSlotExtras(state);
    state.removeProperty("locked_wav", nullptr);
    const bool prevLock = extendedSettings_.rt.lockMasterSection;
    const float prevDb = extendedSettings_.rt.masterVolumeDb;
    const int prevLimMode = extendedSettings_.rt.limiterMode;
    const float prevLimCeil = extendedSettings_.rt.limiterCeilingDb;
    const float prevOut = (prevLock && loadSessionExtras && parameters.getParameter(openhatter::params::kOutputGain))
        ? parameters.getParameter(openhatter::params::kOutputGain)->getValue() : 0.0f;
    const float prevLimOn = (prevLock && loadSessionExtras && parameters.getParameter(openhatter::params::kLimiterEnabled))
        ? parameters.getParameter(openhatter::params::kLimiterEnabled)->getValue() : 0.0f;
    const float prevCeil = (prevLock && loadSessionExtras && parameters.getParameter(openhatter::params::kLimiterCeiling))
        ? parameters.getParameter(openhatter::params::kLimiterCeiling)->getValue() : 0.0f;

    if (loadSessionExtras) {
        midiCc.restoreState(state);
        if (auto extTree = state.getChildWithName("OpenAMExtendedSettings"); extTree.isValid()) {
            if (auto extXml = extTree.createXml()) {
                suite::ExtendedSettings restored;
                restored.fromXml(extXml.get());
                if (prevLock) {
                    restored.rt.lockMasterSection = true;
                    restored.rt.masterVolumeDb = prevDb;
                    restored.rt.limiterMode = prevLimMode;
                    restored.rt.limiterCeilingDb = prevLimCeil;
                }
                extendedSettings_ = restored;
                rtSettings_.publish(extendedSettings_.rt);
            }
        }
    }
    state.removeChild(state.getChildWithName("OpenAMExtendedSettings"), nullptr);
    state.removeChild(state.getChildWithName("MidiCcMappings"), nullptr);

    restoring_ = true;
    parameters.replaceState(state);
    if (prevLock && loadSessionExtras) {
        if (auto* p = parameters.getParameter(openhatter::params::kOutputGain)) p->setValueNotifyingHost(prevOut);
        if (auto* p = parameters.getParameter(openhatter::params::kLimiterEnabled)) p->setValueNotifyingHost(prevLimOn);
        if (auto* p = parameters.getParameter(openhatter::params::kLimiterCeiling)) p->setValueNotifyingHost(prevCeil);
    }
    // replaceState skips a bool whose raw value rounds to the restored value.
    std::ranges::for_each(getParameters(), [](juce::AudioProcessorParameter* parameter) {
        if (auto* toggle = dynamic_cast<juce::AudioParameterBool*>(parameter)) parameter->setValue(toggle->get() ? 1.0f : 0.0f);
    });
    restoring_ = false;
    hostPresetPending_.store(false);

    const int catalog = static_cast<int>(state.getProperty("preset_catalog_version", 0));
    if (catalog < 6) {
        constexpr std::array<const char*, 3> kNewEngineParams{{
            openhatter::params::kBodyLevel, openhatter::params::kBodyTone, openhatter::params::kBodyDecay
        }};
        std::ranges::for_each(kNewEngineParams, [&](const char* paramId) {
            if (state.getChildWithProperty("id", paramId).isValid()) return;
            if (auto* param = parameters.getParameter(paramId)) {
                const float neutral = std::string_view(paramId) == openhatter::params::kBodyDecay ? 150.0f : 0.0f;
                param->setValueNotifyingHost(param->convertTo0to1(neutral));
            }
        });
    }
    legacySound_.store(catalog != 7 || static_cast<bool>(state.getProperty("legacy_sound", false)));
    restoreLockedParams(state.getProperty("locked_params", "").toString());
    const int maxProgram = static_cast<int>(openhatter::presets::factoryPresets().size()) - 1;
    const int savedProgram = state.hasProperty("program")
        ? std::clamp(static_cast<int>(state.getProperty("program")), 0, maxProgram)
        : readProgramIndexFromParameters();
    currentProgram_ = catalog == 7 ? savedProgram : readProgramIndexFromParameters();
    presetEdited_.store(static_cast<bool>(state.getProperty("preset_edited", false)));

    if (hadWav && wavBlock.getSize() > 0) {
        const auto* bytes = static_cast<const uint8_t*>(wavBlock.getData());
        storeLockedWav(std::vector<uint8_t>(bytes, bytes + wavBlock.getSize()));
        lockWasOn_.store(parameters.getRawParameterValue(openhatter::params::kLockIn)->load() > 0.5f);
        lockRenderPending_.store(false);
    } else if (parameters.getRawParameterValue(openhatter::params::kLockIn)->load() > 0.5f) {
        clearLockedWav();
        lockWasOn_.store(true);
        lockRenderPending_.store(true);
    } else {
        clearLockedWav();
        lockWasOn_.store(false);
        lockRenderPending_.store(false);
    }

    if (loadSessionExtras) {
        setEditorSize(editorW, editorH);
        juce::MemoryBlock slotA;
        juce::MemoryBlock slotB;
        if (encodedA.isNotEmpty() && encodedB.isNotEmpty() && slotA.fromBase64Encoding(encodedA)
            && slotB.fromBase64Encoding(encodedB) && slotA.getSize() > 0 && slotB.getSize() > 0)
            ab_.setSlots(abActive, std::move(slotA), std::move(slotB));
        else
            ab_.prime(captureSlotState());
    }
}

juce::MemoryBlock OpenHatterProcessor::captureSlotState() {
    auto state = parameters.copyState();
    stripSlotExtras(state);
    state.setProperty("preset_catalog_version", 7, nullptr);
    state.setProperty("program", currentProgram_.load(), nullptr);
    state.setProperty("legacy_sound", hasLegacySound(), nullptr);
    state.setProperty("preset_edited", presetEdited_.load(), nullptr);
    state.setProperty("locked_params", encodeLockedParams(), nullptr);
    const auto wav = copyHostLockedWav();
    if (!wav.empty())
        state.setProperty("locked_wav", juce::MemoryBlock(wav.data(), wav.size()).toBase64Encoding(), nullptr);
    else
        state.removeProperty("locked_wav", nullptr);
    juce::MemoryBlock block;
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, block);
    return block;
}

void OpenHatterProcessor::restoreSlotState(const juce::MemoryBlock& block) {
    if (block.getSize() == 0)
        return;
    const int width = editorWidth_;
    const int height = editorHeight_;
    const int active = ab_.active();
    auto slotA = ab_.slot(0);
    auto slotB = ab_.slot(1);
    applyBinaryState(block.getData(), static_cast<int>(block.getSize()), false);
    editorWidth_ = width;
    editorHeight_ = height;
    ab_.setSlots(active, std::move(slotA), std::move(slotB));
}

std::vector<uint8_t> OpenHatterProcessor::renderOfflineWav() const {
    openhatter::core::HatEngine offline;
    offline.prepare(sampleRate_ > 0.0 ? sampleRate_ : 48000.0);
    offline.lockCurrentHat(openhatter::params::readSettings(parameters, &midiCc));
    return offline.wavCache().toWavBytes();
}

void OpenHatterProcessor::storeLockedWav(std::vector<uint8_t> wav) {
    const bool locked = !wav.empty();
    {
        std::lock_guard<std::mutex> guard(wavMutex_);
        lockedWav_ = std::move(wav);
    }
    displayLockedIn.store(locked);
}

void OpenHatterProcessor::clearLockedWav() {
    {
        std::lock_guard<std::mutex> guard(wavMutex_);
        lockedWav_.clear();
    }
    displayLockedIn.store(false);
}

std::vector<uint8_t> OpenHatterProcessor::copyLockedWav() const {
    std::lock_guard<std::mutex> guard(wavMutex_);
    return lockedWav_;
}

std::vector<uint8_t> OpenHatterProcessor::copyHostLockedWav() const {
    if (parameters.getRawParameterValue(openhatter::params::kLockIn)->load() > 0.5f)
        return copyLockedWav();
    return {};
}

void OpenHatterProcessor::refreshPatchBanks() {
    std::vector<suite::BankRecord> banks;
    suite::BankRecord factory;
    factory.id = "factory";
    factory.name = "Factory Bank";
    factory.kind = suite::BankKind::Factory;
    factory.readOnly = true;
    factory.originalIndex = 0;

    const auto& presetList = openhatter::presets::factoryPresets();
    factory.patches.reserve(presetList.size());
    for (size_t i = 0; i < presetList.size(); ++i) {
        const juce::String fullName(presetList[i].name);
        const auto family = fullName.upToFirstOccurrenceOf(" / ", false, false);
        suite::PatchRecord rec;
        rec.uri = "factory:" + juce::String(static_cast<int>(i));
        rec.bankId = "factory";
        rec.bankIndex = 0;
        rec.slotIndex = static_cast<int>(i);
        rec.name = fullName;
        rec.nativeCategory = family.isNotEmpty() ? family : "Hi-Hat";
        rec.stdCategory = "Percussion/Drum";
        rec.readOnly = true;
        rec.contentHash = suite::fnv1a64(fullName.toRawUTF8(), static_cast<size_t>(fullName.getNumBytesAsUTF8()));
        factory.patches.push_back(std::move(rec));
    }
    banks.push_back(std::move(factory));

    auto scanUserBank = [&](const juce::String& bankId, const juce::String& bankName, const juce::File& folder, int idx) {
        suite::BankRecord bank;
        bank.id = bankId;
        bank.name = bankName;
        bank.kind = suite::BankKind::User;
        bank.readOnly = false;
        bank.originalIndex = idx;
        bank.folderPath = folder;
        if (folder.isDirectory()) {
            auto files = folder.findChildFiles(juce::File::findFiles, false, "*.xml;*.ohtpreset;*.fxp");
            files.sort();
            int slot = 0;
            for (const auto& f : files) {
                if (f.getFileName().equalsIgnoreCase("favorites.xml")) continue;
                suite::PatchRecord rec;
                rec.uri = bankId + "::" + f.getFileNameWithoutExtension();
                rec.bankId = bankId;
                rec.bankIndex = idx;
                rec.slotIndex = slot++;
                rec.name = f.getFileNameWithoutExtension();
                rec.nativeCategory = bankName;
                rec.stdCategory = "Percussion/Drum";
                rec.readOnly = false;
                rec.sourceFile = f;
                juce::MemoryBlock bytes;
                if (f.loadFileAsData(bytes) && bytes.getSize() > 0)
                    rec.contentHash = suite::fnv1a64(bytes.getData(), bytes.getSize());
                bank.patches.push_back(std::move(rec));
            }
        }
        banks.push_back(std::move(bank));
    };

    scanUserBank("user_default", "User Presets", suite::PresetLibrary::defaultDirectory("openHatter"), 1);
    if (userBanksRoot_.isDirectory()) {
        int idx = 2;
        for (const auto& sub : userBanksRoot_.findChildFiles(juce::File::findDirectories, false))
            scanUserBank("user_" + sub.getFileName(), sub.getFileName(), sub, idx++);
    }
    patchManager_.setBanks(std::move(banks));
}

bool OpenHatterProcessor::loadPatchRecord(const suite::PatchRecord& rec) {
    if (rec.bankId == "factory") {
        if (rec.slotIndex < 0 || rec.slotIndex >= getNumPrograms()) return false;
        setCurrentProgram(rec.slotIndex);
        return true;
    }
    if (!rec.sourceFile.existsAsFile()) return false;
    const bool ok = importPatchFile(rec.sourceFile);
    if (ok) patchManager_.recordRecent(rec.uri);
    return ok;
}

bool OpenHatterProcessor::saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId) {
    const auto clean = name.trim().replaceCharacters("/\\:*?\"<>|", "_________");
    if (clean.isEmpty()) return false;
    juce::File folder = suite::PresetLibrary::defaultDirectory("openHatter");
    for (const auto& b : patchManager_.banks()) {
        if (!b.readOnly && b.id == bankId && b.folderPath != juce::File()) {
            folder = b.folderPath;
            break;
        }
    }
    if (!folder.createDirectory()) return false;
    auto xml = currentPresetTree().createXml();
    if (xml == nullptr) return false;
    if (!xml->writeTo(folder.getChildFile(clean + ".xml"))) return false;
    setLoadedPreset(clean);
    lastLoadedState_ = currentPresetTree();
    refreshPatchBanks();
    return true;
}

void OpenHatterProcessor::revertToSavedPatch() {
    if (lastLoadedState_.isValid()) {
        loadUserPreset(lastLoadedState_, activeUserPreset());
        return;
    }
    const int idx = getCurrentProgram();
    if (idx >= 0 && idx < getNumPrograms())
        setCurrentProgram(idx);
}

void OpenHatterProcessor::initDefaultPatch() {
    parameterUndo_->beginChange();
    const auto locks = paramLockSnapshot();
    for (auto* p : getParameters()) {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p);
        if (ranged == nullptr) continue;
        if (locks.contains(ranged->paramID)) continue;
        if (extendedSettings_.rt.lockMasterSection
            && (ranged->paramID == openhatter::params::kOutputGain
                || ranged->paramID == openhatter::params::kLimiterEnabled
                || ranged->paramID == openhatter::params::kLimiterCeiling))
            continue;
        if (ranged->paramID == openhatter::params::kPreset || ranged->paramID == openhatter::params::kPresetBank
            || ranged->paramID == openhatter::params::kLockIn) continue;
        ranged->setValueNotifyingHost(ranged->getDefaultValue());
    }
    setLoadedPreset("Init Hat");
    parameterUndo_->endChange();
    lastLoadedState_ = currentPresetTree();
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenHatterProcessor::mutateCurrentPatch(float amount) {
    parameterUndo_->beginChange();
    suite::PatchBankManager::mutateApvtsParameters(
        parameters,
        amount,
        [this](const juce::String& id) { return isParamLocked(id); },
        [](const juce::String& id) {
            return id == openhatter::params::kOutputGain
                || id == openhatter::params::kLimiterEnabled
                || id == openhatter::params::kLimiterCeiling
                || id == openhatter::params::kPreset
                || id == openhatter::params::kPresetBank
                || id == openhatter::params::kLockIn;
        },
        static_cast<uint32_t>(juce::Time::getHighResolutionTicks()));
    presetEdited_.store(true);
    parameterUndo_->endChange();
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    lastSession_.markDirty();
}

void OpenHatterProcessor::copyPatchToClipboard() {
    clipboardState_ = currentPresetTree();
}

bool OpenHatterProcessor::pastePatchFromClipboard() {
    if (!clipboardState_.isValid()) return false;
    loadUserPreset(clipboardState_, activeUserPreset());
    presetEdited_.store(true);
    return true;
}

bool OpenHatterProcessor::importPatchFile(const juce::File& file) {
    if (!file.existsAsFile()) return false;
    const auto ext = file.getFileExtension().toLowerCase();
    if (ext == ".zip") {
        const auto dest = userBanksRoot_.getChildFile(file.getFileNameWithoutExtension());
        std::vector<juce::File> extracted;
        if (!suite::PatchBankManager::extractZipToFolder(file, dest, extracted)) return false;
        refreshPatchBanks();
        return true;
    }
    if (ext == ".fxp") {
        juce::MemoryBlock chunk;
        juce::String patchName;
        if (!suite::PatchBankManager::readFxpChunk(file, patchName, chunk)) return false;
        std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(chunk.getData(), static_cast<int>(chunk.getSize())));
        if (xml == nullptr) xml = juce::XmlDocument::parse(chunk.toString());
        if (xml == nullptr) return false;
        const auto tree = juce::ValueTree::fromXml(*xml);
        if (!tree.isValid()) return false;
        loadUserPreset(tree, patchName.isNotEmpty() ? patchName : file.getFileNameWithoutExtension());
        lastLoadedState_ = currentPresetTree();
        return true;
    }
    auto xml = juce::XmlDocument::parse(file);
    if (xml == nullptr) {
        juce::MemoryBlock bytes;
        if (file.loadFileAsData(bytes) && bytes.getSize() > 0)
            xml = getXmlFromBinary(bytes.getData(), static_cast<int>(bytes.getSize()));
    }
    if (xml == nullptr) return false;
    const auto tree = juce::ValueTree::fromXml(*xml);
    if (!tree.isValid()) return false;
    loadUserPreset(tree, file.getFileNameWithoutExtension());
    lastLoadedState_ = currentPresetTree();
    return true;
}

bool OpenHatterProcessor::exportPatchPackZip(const juce::File& destZip) {
    std::vector<juce::File> files;
    for (const auto& b : patchManager_.banks()) {
        if (b.readOnly) continue;
        for (const auto& p : b.patches)
            if (p.sourceFile.existsAsFile()) files.push_back(p.sourceFile);
    }
    if (patchManager_.databaseFile().existsAsFile())
        files.push_back(patchManager_.databaseFile());
    if (files.empty()) {
        const auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("openHatter-export-" + juce::String(juce::Time::currentTimeMillis()) + ".fxp");
        juce::MemoryBlock bin;
        if (auto xml = currentPresetTree().createXml())
            copyXmlToBinary(*xml, bin);
        suite::PatchBankManager::writeFxpChunk(tmp, 0x4F686174u /* Ohat */, presetDisplayName(), bin);
        files.push_back(tmp);
        const bool ok = suite::PatchBankManager::exportFilesToZip(destZip, files);
        tmp.deleteFile();
        return ok;
    }
    return suite::PatchBankManager::exportFilesToZip(destZip, files);
}

bool OpenHatterProcessor::createUserPatchBank(const juce::String& name) {
    const auto clean = name.trim().replaceCharacters("/\\:*?\"<>|", "_________");
    if (clean.isEmpty()) return false;
    if (!userBanksRoot_.createDirectory()) return false;
    if (!userBanksRoot_.getChildFile(clean).createDirectory()) return false;
    refreshPatchBanks();
    return true;
}

bool OpenHatterProcessor::renameUserPatchBank(const juce::String& bankId, const juce::String& newName) {
    const auto clean = newName.trim().replaceCharacters("/\\:*?\"<>|", "_________");
    if (clean.isEmpty() || bankId == "factory" || bankId == "user_default") return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || b.readOnly || !b.folderPath.isDirectory()) continue;
        const auto target = b.folderPath.getSiblingFile(clean);
        if (target.exists()) return false;
        if (!b.folderPath.moveFileTo(target)) return false;
        refreshPatchBanks();
        return true;
    }
    return false;
}

bool OpenHatterProcessor::duplicateUserPatchBank(const juce::String& bankId) {
    if (bankId == "factory") return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || !b.folderPath.isDirectory()) continue;
        if (!userBanksRoot_.createDirectory()) return false;
        const auto target = userBanksRoot_.getNonexistentChildFile(b.name + " Copy", "");
        if (!b.folderPath.copyDirectoryTo(target)) return false;
        refreshPatchBanks();
        return true;
    }
    return false;
}

bool OpenHatterProcessor::deleteUserPatchBank(const juce::String& bankId) {
    if (bankId == "factory" || bankId == "user_default") return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || b.readOnly || !b.folderPath.isDirectory()) continue;
        if (!b.folderPath.deleteRecursively()) return false;
        refreshPatchBanks();
        return true;
    }
    return false;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new OpenHatterProcessor();
}
