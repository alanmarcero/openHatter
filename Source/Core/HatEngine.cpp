#include "HatEngine.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iterator>
#include <ranges>

namespace openhatter::core {

namespace {

[[nodiscard]] inline float dbToLin(float db) noexcept {
    return std::pow(10.0f, db / 20.0f);
}

void writeUint16LE(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xff));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
}

void writeUint32LE(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xff));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
}

} // namespace

// ============================================================================
// HatWavCache
// ============================================================================

void HatWavCache::clear() noexcept {
    isLocked_ = false;
    left_.clear();
    right_.clear();
}

void HatWavCache::capture(const std::vector<float>& left, const std::vector<float>& right, double sampleRate) {
    left_ = left;
    right_ = right;
    sampleRate_ = sampleRate;
    isLocked_ = !left_.empty();
}

std::vector<uint8_t> HatWavCache::toWavBytes() const {
    if (!isLocked_ || left_.empty()) {
        return {};
    }

    const uint32_t numFrames = static_cast<uint32_t>(left_.size());
    const uint16_t numChannels = 2;
    const uint32_t sRate = static_cast<uint32_t>(sampleRate_);
    const uint16_t bitsPerSample = 32;
    const uint32_t dataBytes = numFrames * numChannels * sizeof(float);
    const uint32_t chunkSize = 36 + dataBytes;

    std::vector<uint8_t> wav;
    wav.reserve(44 + dataBytes);

    wav.insert(wav.end(), { 'R', 'I', 'F', 'F' });
    writeUint32LE(wav, chunkSize);
    wav.insert(wav.end(), { 'W', 'A', 'V', 'E' });

    wav.insert(wav.end(), { 'f', 'm', 't', ' ' });
    writeUint32LE(wav, 16);
    writeUint16LE(wav, 3);
    writeUint16LE(wav, numChannels);
    writeUint32LE(wav, sRate);
    writeUint32LE(wav, sRate * numChannels * sizeof(float));
    writeUint16LE(wav, numChannels * sizeof(float));
    writeUint16LE(wav, bitsPerSample);

    wav.insert(wav.end(), { 'd', 'a', 't', 'a' });
    writeUint32LE(wav, dataBytes);

    for (size_t i = 0; i < left_.size(); ++i) {
        float sampleL = left_[i];
        float sampleR = (i < right_.size()) ? right_[i] : sampleL;

        uint32_t rawL, rawR;
        std::memcpy(&rawL, &sampleL, sizeof(float));
        std::memcpy(&rawR, &sampleR, sizeof(float));
        writeUint32LE(wav, rawL);
        writeUint32LE(wav, rawR);
    }

    return wav;
}

bool HatWavCache::fromWavBytes(const std::vector<uint8_t>& wavBytes) {
    clear();
    constexpr size_t kMaxWavBytes = 64u * 1024u * 1024u;
    constexpr size_t kMaxWavFrames = 384000u * 16u;
    if (wavBytes.size() < 44 || wavBytes.size() > kMaxWavBytes) {
        return false;
    }

    if (std::memcmp(wavBytes.data(), "RIFF", 4) != 0 || std::memcmp(wavBytes.data() + 8, "WAVE", 4) != 0) {
        return false;
    }

    size_t offset = 12;
    uint16_t numChannels = 0;
    uint32_t sRate = 48000;
    uint16_t formatTag = 0;
    uint16_t bitsPerSample = 0;
    size_t dataOffset = 0;
    size_t dataSize = 0;

    while (offset + 8 <= wavBytes.size()) {
        char chunkId[5] = { 0 };
        std::memcpy(chunkId, wavBytes.data() + offset, 4);
        uint32_t chunkSize = 0;
        std::memcpy(&chunkSize, wavBytes.data() + offset + 4, 4);
        offset += 8;
        if (chunkSize > wavBytes.size() - offset) {
            return false;
        }

        if (std::memcmp(chunkId, "fmt ", 4) == 0 && chunkSize >= 16) {
            std::memcpy(&formatTag, wavBytes.data() + offset, 2);
            std::memcpy(&numChannels, wavBytes.data() + offset + 2, 2);
            std::memcpy(&sRate, wavBytes.data() + offset + 4, 4);
            std::memcpy(&bitsPerSample, wavBytes.data() + offset + 14, 2);
        } else if (std::memcmp(chunkId, "data", 4) == 0) {
            dataOffset = offset;
            dataSize = chunkSize;
            break;
        }

        const size_t paddedSize = static_cast<size_t>(chunkSize) + (chunkSize & 1u);
        if (paddedSize > wavBytes.size() - offset) {
            break;
        }
        offset += paddedSize;
    }

    if (dataOffset == 0 || (numChannels != 1 && numChannels != 2)
        || sRate < 8000 || sRate > 384000
        || !((formatTag == 3 && bitsPerSample == 32) || (formatTag == 1 && bitsPerSample == 16))) {
        return false;
    }

    const size_t bytesPerSample = formatTag == 3 ? sizeof(float) : sizeof(int16_t);
    const size_t bytesPerFrame = static_cast<size_t>(numChannels) * bytesPerSample;
    if (bytesPerFrame == 0 || dataSize % bytesPerFrame != 0 || dataSize > wavBytes.size() - dataOffset) {
        return false;
    }
    const size_t numFrames = dataSize / bytesPerFrame;
    if (numFrames == 0 || numFrames > kMaxWavFrames) {
        return false;
    }

    sampleRate_ = sRate;
    left_.resize(numFrames);
    right_.resize(numFrames);

    const uint8_t* dataPtr = wavBytes.data() + dataOffset;
    auto readSample = [formatTag](const uint8_t* ptr) noexcept -> float {
        if (formatTag == 3) {
            float sample = 0.0f;
            std::memcpy(&sample, ptr, sizeof(float));
            return std::isfinite(sample) ? sample : 0.0f;
        }
        int16_t raw = 0;
        std::memcpy(&raw, ptr, sizeof(int16_t));
        return static_cast<float>(raw) / 32768.0f;
    };
    for (size_t i = 0; i < numFrames; ++i) {
        const uint8_t* framePtr = dataPtr + i * bytesPerFrame;
        left_[i] = readSample(framePtr);
        right_[i] = numChannels > 1 ? readSample(framePtr + bytesPerSample) : left_[i];
    }

    isLocked_ = true;
    return true;
}

// ============================================================================
// HatEngine
// ============================================================================

void HatEngine::prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    if (voices_.size() != static_cast<size_t>(kMaxVoices))
        voices_.resize(static_cast<size_t>(kMaxVoices));
    std::ranges::for_each(std::views::iota(size_t{ 0 }, voices_.size()), [&](size_t idx) {
        voices_[idx].synth.seedVoice(static_cast<uint64_t>(idx));
        voices_[idx].synth.prepare(sampleRate);
    });
    distL_.reset();
    distR_.reset();
    eq_.prepare(sampleRate);
    compressor_.prepare(sampleRate);
    limiter_.prepare(sampleRate);
    reversePreviewSynth_.prepare(sampleRate);

    const int maxReverseSamples = static_cast<int>(sampleRate * 2.0);
    reversePreviewL_.assign(maxReverseSamples, 0.0f);
    reversePreviewR_.assign(maxReverseSamples, 0.0f);
    const size_t minEchoSamples = std::max<size_t>(16, static_cast<size_t>(sampleRate * 2.0) + 2);
    size_t pow2EchoSamples = 16;
    while (pow2EchoSamples < minEchoSamples)
        pow2EchoSamples <<= 1;
    echoMask_ = pow2EchoSamples - 1;
    echoBufferL_.assign(pow2EchoSamples, 0.0f);
    echoBufferR_.assign(pow2EchoSamples, 0.0f);
    const double safeRate = std::max(1000.0, sampleRate);
    echoHpAlpha_ = static_cast<float>(1.0 - std::exp(-6.283185307179586 * 260.0 / safeRate));
    echoLpAlpha_ = static_cast<float>(1.0 - std::exp(-6.283185307179586 * std::min(8800.0, safeRate * 0.42) / safeRate));
    reset();
}

void HatEngine::reset() noexcept {
    std::ranges::for_each(voices_, [](VoiceSlot& slot) {
        slot.synth.reset();
        slot.triggerOrder = 0;
        slot.midiNote = -1;
        slot.midiChannel = 0;
        slot.fullAdsr = false;
        slot.releasing = false;
        slot.sustainedNoteOff = false;
    });
    activeVoicesMask_ = 0;
    lastTriggeredVoice_ = 0;
    distL_.reset();
    distR_.reset();
    eq_.reset();
    compressor_.reset();
    limiter_.reset();
    std::fill(echoBufferL_.begin(), echoBufferL_.end(), 0.0f);
    std::fill(echoBufferR_.begin(), echoBufferR_.end(), 0.0f);
    echoWriteIndex_ = 0;
    echoHpL_ = 0.0f;
    echoHpR_ = 0.0f;
    echoLpL_ = 0.0f;
    echoLpR_ = 0.0f;
    echoAdaaL_.reset();
    echoAdaaR_.reset();
    reversePreviewSynth_.reset();
    reversePreviewSamples_ = 0;
    reverseSourceSamplesAvailable_ = 0;
    reversePlayHead_ = -1;
    reverseDuration_ = 0;
    reverseMix_ = 0.5f;
    isReversing_ = false;
    reverseCallbackWorkUnits_ = 0;
    reversePreviewRenderCount_ = 0;
    rollActive_ = false;
    rollFullAdsrActive_ = false;
    nextRollPpq_ = 0.0;
    rollStepPpq_ = 0.0;
    rollTransportWasPlaying_ = false;
    currentPeak_ = 0.0f;
    currentBeatPhase_ = 0.0f;
    currentHatProgress_ = 1.0f;
    ccVolume_ = 1.0f;
    ccBrightness_ = 1.0f;
    masterGain_ = -1.0f;
    sustainDown_ = false;
}

void HatEngine::panic() noexcept {
    std::ranges::for_each(voices_, [](VoiceSlot& slot) {
        slot.synth.reset();
        slot.triggerOrder = 0;
        slot.midiNote = -1;
        slot.midiChannel = 0;
        slot.fullAdsr = false;
        slot.releasing = false;
        slot.sustainedNoteOff = false;
    });
    activeVoicesMask_ = 0;
    lastTriggeredVoice_ = 0;
    distL_.reset();
    distR_.reset();
    eq_.reset();
    compressor_.reset();
    limiter_.reset();
    std::fill(echoBufferL_.begin(), echoBufferL_.end(), 0.0f);
    std::fill(echoBufferR_.begin(), echoBufferR_.end(), 0.0f);
    echoWriteIndex_ = 0;
    echoHpL_ = echoHpR_ = echoLpL_ = echoLpR_ = 0.0f;
    echoAdaaL_.reset();
    echoAdaaR_.reset();
    reversePlayHead_ = -1;
    reverseDuration_ = 0;
    isReversing_ = false;
    rollActive_ = false;
    rollFullAdsrActive_ = false;
    sustainDown_ = false;
    currentPeak_ = 0.0f;
    currentHatProgress_ = 1.0f;
}

void HatEngine::allNotesOff(const EngineSettings&) noexcept {
    rollActive_ = false;
    rollFullAdsrActive_ = false;
    sustainDown_ = false;
    std::ranges::for_each(voices_, [](VoiceSlot& slot) {
        slot.sustainedNoteOff = false;
        if (slot.synth.isPlaying()) {
            slot.releasing = true;
            slot.synth.choke();
        }
    });
}

void HatEngine::setSustain(bool down, const EngineSettings& settings) noexcept {
    sustainDown_ = down;
    if (down) return;
    std::ranges::for_each(voices_, [&](VoiceSlot& slot) {
        if (!slot.sustainedNoteOff) return;
        slot.sustainedNoteOff = false;
        if (!slot.synth.isPlaying() || slot.releasing) return;
        slot.releasing = true;
        slot.synth.noteOff(slot.midiNote, slot.midiChannel, settings.synth);
    });
}

int HatEngine::activeVoiceCount() const noexcept {
    return std::popcount(activeVoicesMask_);
}

void HatEngine::lockCurrentHat(const EngineSettings& settings) {
    std::vector<float> dryL, dryR;
    voices_[0].synth.renderBlock(dryL, dryR, settings.synth);

    std::vector<float> renderedL(dryL.size());
    std::vector<float> renderedR(dryR.size());

    DistortionShaper dL, dR;
    ThreeBandEq lockEq;
    StereoCompressor comp;
    BrickwallLimiter lim;
    lockEq.prepare(sampleRate_);
    comp.prepare(sampleRate_);
    lim.prepare(sampleRate_);

    for (size_t i = 0; i < dryL.size(); ++i) {
        float sL = dryL[i];
        float sR = dryR[i];

        if (settings.effects.distMix > 0.001f) {
            const float wetDistL = dL.processSample(sL, settings.effects.distType, settings.effects.distDrive, settings.effects.distTone, sampleRate_);
            const float wetDistR = dR.processSample(sR, settings.effects.distType, settings.effects.distDrive, settings.effects.distTone, sampleRate_);
            sL = sL * (1.0f - settings.effects.distMix) + wetDistL * settings.effects.distMix;
            sR = sR * (1.0f - settings.effects.distMix) + wetDistR * settings.effects.distMix;
        }

        if (settings.effects.stereoWidth != 1.0f) {
            const float mid = (sL + sR) * 0.5f;
            const float side = (sL - sR) * 0.5f * settings.effects.stereoWidth;
            sL = mid + side;
            sR = mid - side;
        }

        lockEq.process(sL, sR, settings.effects.eq);
        comp.process(sL, sR, settings.effects.compressor);
        lim.process(sL, sR, settings.effects.limiter);

        renderedL[i] = sL;
        renderedR[i] = sR;
    }

    wavCache_.capture(renderedL, renderedR, sampleRate_);
}

void HatEngine::unlockHat() noexcept {
    wavCache_.clear();
}

bool HatEngine::restoreLockedWav(const std::vector<uint8_t>& wavBytes) {
    return wavCache_.fromWavBytes(wavBytes);
}

void HatEngine::triggerHat(
    const EngineSettings& settings,
    double samplePpq,
    double bpm,
    double beatsPerBar,
    float velocity,
    int midiNoteNumber,
    int midiChannel,
    bool reverseCue,
    bool cacheIncomingHit) noexcept {
    triggerSerial_++;
    currentHatProgress_ = 0.0f;

    auto chosen = std::ranges::find_if(voices_, [](const VoiceSlot& slot) { return !slot.synth.isPlaying(); });
    if (chosen == voices_.end()) {
        chosen = std::ranges::min_element(voices_, [](const VoiceSlot& lhs, const VoiceSlot& rhs) {
            if (lhs.releasing != rhs.releasing) return lhs.releasing;
            return lhs.triggerOrder < rhs.triggerOrder;
        });
    }
    lastTriggeredVoice_ = static_cast<size_t>(std::distance(voices_.begin(), chosen));
    VoiceSlot& slot = *chosen;

    const bool engageReverse = shouldTriggerReverse(settings.effects.reverseMode, reverseCue, samplePpq, beatsPerBar);
    const bool cacheReversePreview = settings.effects.reverseMode != ReverseSyncMode::Off
        && cacheIncomingHit && (engageReverse || settings.rollEnabled);
    if (cacheReversePreview) {
        reversePreviewSynth_.copyRandomStateFrom(slot.synth);
        reversePreviewSamples_ = reversePreviewSynth_.renderMidiBlock(
            std::span<float>(reversePreviewL_), std::span<float>(reversePreviewR_),
            settings.synth, velocity, midiNoteNumber);
        ++reversePreviewRenderCount_;
        reverseCallbackWorkUnits_ += static_cast<uint64_t>(reversePreviewSamples_);
    }
    if (engageReverse && settings.effects.reverseMode != ReverseSyncMode::Off) {
        const int syncSamples = computeSyncedReverseSamples(
            settings.effects.reverseMode, samplePpq, bpm, beatsPerBar, sampleRate_);
        const int maxReverseSamples = static_cast<int>(reversePreviewL_.size());
        reverseDuration_ = std::min(syncSamples, maxReverseSamples);
        reverseSourceSamplesAvailable_ = std::min(reversePreviewSamples_, reverseDuration_);
        reverseMix_ = settings.effects.reverseMix;
        isReversing_ = reverseDuration_ > 0 && reverseSourceSamplesAvailable_ > 0;
        reversePlayHead_ = isReversing_ ? 0 : -1;
        if (isReversing_)
            ++reverseCallbackWorkUnits_;
    }

    slot.synth.triggerMidi(settings.synth, velocity, midiNoteNumber, midiChannel);
    if (slot.synth.isPlaying())
        activeVoicesMask_ |= (uint32_t{ 1 } << static_cast<uint32_t>(lastTriggeredVoice_));
    else
        activeVoicesMask_ &= ~(uint32_t{ 1 } << static_cast<uint32_t>(lastTriggeredVoice_));
    slot.triggerOrder = triggerSerial_;
    slot.midiNote = std::clamp(midiNoteNumber, 0, 127);
    slot.midiChannel = std::clamp(midiChannel, 1, 16);
    slot.fullAdsr = settings.synth.fullAdsrEnabled;
    slot.releasing = false;
    slot.sustainedNoteOff = false;
}

void HatEngine::process(
    const EngineSettings& settings,
    const Transport& transport,
    std::span<const MidiTrigger> midiTriggers,
    float* const* channels,
    int numChannels,
    int numSamples,
    std::span<const MidiCcEvent> controlChanges,
    const LayerOutputBuffers* layerOutputs) noexcept {
    if (settings.bypass || numChannels < 2 || channels == nullptr || numSamples <= 0) {
        return;
    }
    if (!settings.useLegacyCcVolume) ccVolume_ = 1.0f;
    if (!settings.useLegacyCcBrightness) ccBrightness_ = 1.0f;

    const bool hasHostPosition = transport.ppqPosition && std::isfinite(*transport.ppqPosition);
    double ppq = hasHostPosition ? *transport.ppqPosition : fallbackPpq_;
    double bpm = transport.bpm;
    if (!std::isfinite(bpm) || bpm <= 0.0) bpm = 138.0;
    const double ppqPerSample = (bpm / 60.0) / sampleRate_;
    const double halfSamplePpq = ppqPerSample * 0.5;
    const double beatsPerBar = transport.beatsPerBar > 0.0 ? transport.beatsPerBar : 4.0;
    constexpr std::array<double, 3> rollStepLengths { 0.5, 0.25, 0.125 };
    const int divisionIndex = std::clamp(settings.rollDivision, 0, 2);
    const double rollStepPpq = rollStepLengths[static_cast<size_t>(divisionIndex)];
    if (!settings.rollEnabled)
        rollActive_ = false;

    const bool hostSeek = hasHostPosition && std::abs(ppq - fallbackPpq_) > 2.0 * ppqPerSample;
    if (rollActive_ && transport.isPlaying
        && (hostSeek || !rollTransportWasPlaying_ || rollStepPpq_ != rollStepPpq)) {
        nextRollPpq_ = std::ceil((ppq - halfSamplePpq) / rollStepPpq) * rollStepPpq;
    }
    rollStepPpq_ = rollStepPpq;
    rollTransportWasPlaying_ = transport.isPlaying;

    int triggerIdx = 0;
    int ccIdx = 0;
    float blockPeak = 0.0f;
    const float outputGain = dbToLin(settings.effects.outputGainDb);
    const float gainStep = static_cast<float>(1.0 / (0.005 * sampleRate_));
    auto activeSynthSettings = settings.synth;
    if (std::abs(ccBrightness_ - 1.0f) > 0.001f) {
        activeSynthSettings.noiseLPF = std::clamp(settings.synth.noiseLPF * ccBrightness_, 800.0f, 20000.0f);
    }

    const bool distActive = settings.effects.distMix > 0.001f;
    const float distDry = 1.0f - settings.effects.distMix;
    const float distWet = settings.effects.distMix;
    const float echoMix = std::clamp(settings.effects.echoMix, 0.0f, 1.0f);
    const bool echoActive = !echoBufferL_.empty() && echoMix > 0.001f;
    size_t echoDelaySamples = 1;
    if (echoActive) {
        const bool validBpm = std::isfinite(transport.bpm) && transport.bpm > 0.0;
        const double safeBpm = std::clamp(validBpm ? transport.bpm : 138.0, 40.0, 260.0);
        const double safeRate = std::max(1000.0, sampleRate_);
        echoDelaySamples = std::clamp<size_t>(
            static_cast<size_t>(0.375 * 60.0 / safeBpm * safeRate), 1, echoBufferL_.size() - 1);
    }
    const bool widthActive = settings.effects.stereoWidth != 1.0f;
    const float halfWidth = 0.5f * settings.effects.stereoWidth;
    const bool hasLayerOutputs = layerOutputs != nullptr
        && (layerOutputs->airLeft != nullptr || layerOutputs->airRight != nullptr
            || layerOutputs->chickLeft != nullptr || layerOutputs->chickRight != nullptr
            || layerOutputs->reverbLeft != nullptr || layerOutputs->reverbRight != nullptr);

    int sample = 0;
    while (sample < numSamples) {
        while (ccIdx < static_cast<int>(controlChanges.size()) && controlChanges[ccIdx].sampleOffset <= sample) {
            const auto& cc = controlChanges[ccIdx++];
            if (cc.controller == 7 && settings.useLegacyCcVolume) {
                ccVolume_ = static_cast<float>(cc.value) / 127.0f;
            } else if (cc.controller == 74 && settings.useLegacyCcBrightness) {
                ccBrightness_ = static_cast<float>(cc.value) / 127.0f;
                activeSynthSettings.noiseLPF = settings.synth.noiseLPF;
                if (std::abs(ccBrightness_ - 1.0f) > 0.001f)
                    activeSynthSettings.noiseLPF = std::clamp(settings.synth.noiseLPF * ccBrightness_, 800.0f, 20000.0f);
            } else if (cc.controller == 120) {
                panic();
            } else if (cc.controller == 123) {
                allNotesOff(settings);
            } else if (cc.controller == 121) {
                ccVolume_ = 1.0f;
                ccBrightness_ = 1.0f;
                activeSynthSettings.noiseLPF = settings.synth.noiseLPF;
                setSustain(false, settings);
            }
        }

        while (triggerIdx < static_cast<int>(midiTriggers.size()) && midiTriggers[triggerIdx].sampleOffset <= sample) {
            const auto& trig = midiTriggers[triggerIdx++];
            if (trig.noteOff) {
                const int targetNote = std::clamp(trig.noteNumber, 0, 127);
                const int targetChannel = std::clamp(trig.midiChannel, 1, 16);
                for (uint32_t mask = activeVoicesMask_; mask != 0; mask &= (mask - 1)) {
                    auto& slot = voices_[static_cast<size_t>(std::countr_zero(mask))];
                    if (!slot.synth.isPlaying() || !slot.fullAdsr || slot.releasing) continue;
                    if (slot.midiNote != targetNote || slot.midiChannel != targetChannel) continue;
                    if (sustainDown_) {
                        slot.sustainedNoteOff = true;
                        continue;
                    }
                    slot.releasing = true;
                    slot.synth.noteOff(targetNote, targetChannel, settings.synth);
                }
                if (rollFullAdsrActive_ && targetNote == rollNoteNumber_
                    && targetChannel == rollMidiChannel_)
                    rollActive_ = false;
                continue;
            }
            auto triggerSettings = settings;
            if (trig.audition) {
                triggerSettings.synth.fullAdsrEnabled = false;
                triggerSettings.rollEnabled = false;
            }
            triggerHat(triggerSettings, ppq, bpm, beatsPerBar,
                       trig.velocity, trig.noteNumber, trig.midiChannel, trig.audition, true);
            if (!trig.audition && settings.rollEnabled) {
                rollActive_ = true;
                rollNoteNumber_ = trig.noteNumber;
                rollMidiChannel_ = trig.midiChannel;
                rollFullAdsrActive_ = settings.synth.fullAdsrEnabled;
                rollVelocity_ = trig.velocity;
                nextRollPpq_ = (std::floor((ppq + halfSamplePpq) / rollStepPpq) + 1.0) * rollStepPpq;
            }
        }

        if (rollActive_ && transport.isPlaying && ppq + halfSamplePpq >= nextRollPpq_) {
            triggerHat(settings, ppq, bpm, beatsPerBar,
                       rollVelocity_, rollNoteNumber_, rollMidiChannel_, false, false);
            rollFullAdsrActive_ = settings.synth.fullAdsrEnabled;
            nextRollPpq_ += rollStepPpq;
        }

        // Compute longest event-free sub-span (up to 64 samples) so each active voice stays hot in L1 cache.
        int spanLen = std::min(64, numSamples - sample);
        if (ccIdx < static_cast<int>(controlChanges.size())) {
            spanLen = std::min(spanLen, std::max(1, controlChanges[ccIdx].sampleOffset - sample));
        }
        if (triggerIdx < static_cast<int>(midiTriggers.size())) {
            spanLen = std::min(spanLen, std::max(1, midiTriggers[triggerIdx].sampleOffset - sample));
        }
        if (rollActive_ && transport.isPlaying && ppqPerSample > 0.0) {
            const double deltaPpq = nextRollPpq_ - (ppq + halfSamplePpq);
            if (deltaPpq <= 0.0) {
                spanLen = 1;
            } else {
                const int stepsUntilRoll = static_cast<int>(std::ceil(deltaPpq / ppqPerSample));
                spanLen = std::min(spanLen, std::max(1, stepsUntilRoll));
            }
        }

        std::array<float, 64> spanL{};
        std::array<float, 64> spanR{};
        std::array<float, 64> spanAirL{}, spanAirR{}, spanChickL{}, spanChickR{}, spanRevL{}, spanRevR{};

        float freshestProgress = 1.0f;
        bool anyPlayingOnLast = false;

        for (uint32_t mask = activeVoicesMask_; mask != 0; mask &= (mask - 1)) {
            const uint32_t voiceBit = static_cast<uint32_t>(std::countr_zero(mask));
            auto& slot = voices_[static_cast<size_t>(voiceBit)];
            slot.synth.prepareBlock(activeSynthSettings);
            for (int k = 0; k < spanLen; ++k) {
                if (!slot.synth.isPlaying()) break;
                if (k == spanLen - 1) anyPlayingOnLast = true;
                const auto layers = slot.synth.processSampleLayers(activeSynthSettings, true);
                spanL[static_cast<size_t>(k)] += layers.output.left;
                spanR[static_cast<size_t>(k)] += layers.output.right;
                if (hasLayerOutputs) {
                    spanAirL[static_cast<size_t>(k)] += layers.air.left;
                    spanAirR[static_cast<size_t>(k)] += layers.air.right;
                    spanChickL[static_cast<size_t>(k)] += layers.chick.left;
                    spanChickR[static_cast<size_t>(k)] += layers.chick.right;
                    spanRevL[static_cast<size_t>(k)] += layers.reverb.left;
                    spanRevR[static_cast<size_t>(k)] += layers.reverb.right;
                }
            }
            if (!slot.synth.isPlaying()) {
                activeVoicesMask_ &= ~(uint32_t{ 1 } << voiceBit);
                slot.releasing = false;
                slot.sustainedNoteOff = false;
                continue;
            }
            freshestProgress = std::min(freshestProgress, slot.synth.getEnvelopeProgress());
        }

        currentHatProgress_ = 1.0f;
        if (anyPlayingOnLast) {
            currentHatProgress_ = freshestProgress;
            const auto& latest = voices_[lastTriggeredVoice_].synth;
            if (latest.isPlaying())
                currentHatProgress_ = latest.getEnvelopeProgress();
        }

        const float targetGain = outputGain * ccVolume_;
        for (int k = 0; k < spanLen; ++k) {
            const int outIdx = sample + k;
            masterGain_ = masterGain_ < 0.0f || targetGain == 0.0f
                ? targetGain
                : std::clamp(targetGain, masterGain_ - gainStep, masterGain_ + gainStep);
            const float masterGain = masterGain_;

            if (hasLayerOutputs) {
                const auto uk = static_cast<size_t>(k);
                if (layerOutputs->airLeft != nullptr) layerOutputs->airLeft[outIdx] = spanAirL[uk] * masterGain;
                if (layerOutputs->airRight != nullptr) layerOutputs->airRight[outIdx] = spanAirR[uk] * masterGain;
                if (layerOutputs->chickLeft != nullptr) layerOutputs->chickLeft[outIdx] = spanChickL[uk] * masterGain;
                if (layerOutputs->chickRight != nullptr) layerOutputs->chickRight[outIdx] = spanChickR[uk] * masterGain;
                if (layerOutputs->reverbLeft != nullptr) layerOutputs->reverbLeft[outIdx] = spanRevL[uk] * masterGain;
                if (layerOutputs->reverbRight != nullptr) layerOutputs->reverbRight[outIdx] = spanRevR[uk] * masterGain;
            }

            float sL = spanL[static_cast<size_t>(k)];
            float sR = spanR[static_cast<size_t>(k)];

            if (reversePlayHead_ >= 0 && reversePlayHead_ < reverseDuration_) {
                const int position = reversePlayHead_ - (reverseDuration_ - reverseSourceSamplesAvailable_);
                if (position >= 0) {
                    const int sourceIndex = reverseSourceSamplesAvailable_ - 1 - position;
                    const float ramp = static_cast<float>(position) / static_cast<float>(reverseSourceSamplesAvailable_);
                    sL += reversePreviewL_[sourceIndex] * ramp * reverseMix_;
                    sR += reversePreviewR_[sourceIndex] * ramp * reverseMix_;
                }
                ++reverseCallbackWorkUnits_;
                reversePlayHead_++;
            } else {
                reversePlayHead_ = -1;
                isReversing_ = false;
            }

            if (distActive) {
                const float wetDistL = distL_.processSample(sL, settings.effects.distType, settings.effects.distDrive, settings.effects.distTone, sampleRate_);
                const float wetDistR = distR_.processSample(sR, settings.effects.distType, settings.effects.distDrive, settings.effects.distTone, sampleRate_);
                sL = sL * distDry + wetDistL * distWet;
                sR = sR * distDry + wetDistR * distWet;
            }

            if (echoActive) {
                const size_t readIdx = (echoWriteIndex_ - echoDelaySamples) & echoMask_;
                const float delayedL = echoBufferL_[readIdx];
                const float delayedR = echoBufferR_[readIdx];
                echoHpL_ += echoHpAlpha_ * (delayedL - echoHpL_);
                echoHpR_ += echoHpAlpha_ * (delayedR - echoHpR_);
                echoLpL_ += echoLpAlpha_ * ((delayedL - echoHpL_) - echoLpL_);
                echoLpR_ += echoLpAlpha_ * ((delayedR - echoHpR_) - echoLpR_);
                echoBufferL_[echoWriteIndex_] = echoAdaaL_.process(sL + echoLpR_ * 0.38f);
                echoBufferR_[echoWriteIndex_] = echoAdaaR_.process(sR + echoLpL_ * 0.38f);
                echoWriteIndex_ = (echoWriteIndex_ + 1) & echoMask_;
                const float wetScale = echoMix * 0.68f;
                sL += echoLpL_ * wetScale;
                sR += echoLpR_ * wetScale;
            }

            if (widthActive) {
                const float mid = (sL + sR) * 0.5f;
                const float side = (sL - sR) * halfWidth;
                sL = mid + side;
                sR = mid - side;
            }

            eq_.process(sL, sR, settings.effects.eq);
            compressor_.process(sL, sR, settings.effects.compressor);
            limiter_.process(sL, sR, settings.effects.limiter);

            sL *= masterGain;
            sR *= masterGain;

            channels[0][outIdx] = sL;
            channels[1][outIdx] = sR;

            const float framePeak = std::max(std::abs(sL), std::abs(sR));
            blockPeak = std::max(blockPeak, framePeak);
        }

        sample += spanLen;
        ppq += ppqPerSample * static_cast<double>(spanLen);
    }

    fallbackPpq_ = ppq;
    currentPeak_ = blockPeak;
    currentBeatPhase_ = transport.isPlaying ? static_cast<float>(ppq - std::floor(ppq)) : 0.0f;
}

} // namespace openhatter::core
