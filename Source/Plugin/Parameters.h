#pragma once

#include "HatEngine.h"
#include "../suite/EqNotes.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <utility>

class MidiCcMapping;

namespace openhatter::params {

// Stick Bounce / Pre-Chick Articulation
inline constexpr const char* kPreBursts = "pre_bursts";
inline constexpr const char* kPreSpread = "pre_spread";
inline constexpr const char* kPreDecay = "pre_decay";
inline constexpr const char* kPreJitter = "pre_jitter";
inline constexpr const char* kFlamSpread = "flam_spread";
inline constexpr const char* kPreLevel = "pre_level";

// Echo and amplitude envelope
inline constexpr const char* kEchoMix = "echo_mix";
inline constexpr const char* kAmpEnabled = "amp_enabled";
inline constexpr const char* kAmpAttack = "amp_attack";
inline constexpr const char* kAmpDecay = "amp_decay";
inline constexpr const char* kAmpSustain = "amp_sustain";
inline constexpr const char* kAmpRelease = "amp_release";

// Air Sizzle & Shimmer Hiss
inline constexpr const char* kNoiseType = "noise_type";
inline constexpr const char* kExtraAirType = "extra_air_type";
inline constexpr const char* kNoiseAttack = "noise_attack";
inline constexpr const char* kNoiseHold = "noise_hold";
inline constexpr const char* kNoiseDecay = "noise_decay";
inline constexpr const char* kNoiseCurve = "noise_curve";
inline constexpr const char* kNoiseHPF = "noise_hpf";
inline constexpr const char* kNoiseLPF = "noise_lpf";
inline constexpr const char* kNoiseStereoWidth = "noise_stereo_width";
inline constexpr const char* kNoiseLevel = "noise_level";
inline constexpr const char* kHissColor = "hiss_color";
inline constexpr const char* kHissDensity = "hiss_density";
inline constexpr const char* kShakerGrain = "shaker_grain";
inline constexpr const char* kVelocity = "velocity";

// Spun Bronze Cymbal Body
inline constexpr const char* kBodyLevel = "body_level";
inline constexpr const char* kBodyTone = "body_tone";
inline constexpr const char* kBodyDecay = "body_decay";

// Stick Chick / Transient
inline constexpr const char* kClickType = "click_type";
inline constexpr const char* kClickLevel = "click_level";
inline constexpr const char* kClickFreq = "click_freq";
inline constexpr const char* kKeyTracking = "key_tracking";

// Shimmer Saturation & Exciter
inline constexpr const char* kDistType = "dist_type";
inline constexpr const char* kDistDrive = "dist_drive";
inline constexpr const char* kDistTone = "dist_tone";
inline constexpr const char* kDistMix = "dist_mix";

// Dynamics: Compressor
inline constexpr const char* kCompThresh = "comp_thresh";
inline constexpr const char* kCompRatio = "comp_ratio";
inline constexpr const char* kCompAttack = "comp_attack";
inline constexpr const char* kCompRelease = "comp_release";
inline constexpr const char* kCompMakeup = "comp_makeup";
inline constexpr const char* kCompMix = "comp_mix";

// Dynamics: Limiter
inline constexpr const char* kLimiterCeiling = "limiter_ceiling";
inline constexpr const char* kLimiterRelease = "limiter_release";
inline constexpr const char* kLimiterEnabled = "limiter_enabled";

// Trance Shimmer Reverb & Choke Gate
inline constexpr const char* kReverbSize = "reverb_size";
inline constexpr const char* kReverbDecay = "reverb_decay";
inline constexpr const char* kReverbDamp = "reverb_damp";
inline constexpr const char* kReverbGate = "reverb_gate";
inline constexpr const char* kReverbMix = "reverb_mix";

// Reverse Swell & Sync
inline constexpr const char* kReverseMode = "reverse_mode";
inline constexpr const char* kReverseMix = "reverse_mix";

// Global / Master & Output EQ
inline constexpr const char* kLockIn = "lock_in";
inline constexpr const char* kStereoWidth = "stereo_width";
inline constexpr const char* kOutputGain = "output_gain";
inline constexpr const char* kEqLowFreq = "eq_low_freq";
inline constexpr const char* kEqLowDb = "eq_low_db";
inline constexpr const char* kEqMidFreq = "eq_mid_freq";
inline constexpr const char* kEqMidDb = "eq_mid_db";
inline constexpr const char* kEqHighFreq = "eq_high_freq";
inline constexpr const char* kEqHighDb = "eq_high_db";
inline constexpr const char* kPreset = "preset";
inline constexpr const char* kPresetBank = "preset_bank";
inline constexpr const char* kRollEnabled = "roll_enabled";
inline constexpr const char* kRollDivision = "roll_division";

inline constexpr int kEqLowMinMidi = suite::eq::kLowMinMidi;
inline constexpr int kEqLowMaxMidi = suite::eq::kLowMaxMidi;
inline constexpr int kEqMidMinMidi = suite::eq::kMidMinMidi;
inline constexpr int kEqMidMaxMidi = suite::eq::kMidMaxMidi;
inline constexpr int kEqHighMinMidi = suite::eq::kHighMinMidi;
inline constexpr int kEqHighMaxMidi = suite::eq::kHighMaxMidi;

[[nodiscard]] std::pair<int, int> eqBandMidiLimits(const juce::String& freqParamId) noexcept;

// The editor readouts use the same text as the parameters.
juce::String formatMs(float ms);
juce::String formatDb(float db);
juce::String formatHz(float hz);
float eqNoteToHz(int midiNote) noexcept;
int eqHzToNearestMidi(float hz, int minMidi, int maxMidi) noexcept;
juce::String formatEqNote(float hz, int minMidi, int maxMidi);
float parseEqNoteOrHz(const juce::String& text, int minMidi, int maxMidi);

// The MIDI monitor calls MIDI 60 "C3", as the DAW does.
inline constexpr int kMiddleCOctave = 3;

struct ParamRefs {
    const std::atomic<float>* preBursts = nullptr;
    const std::atomic<float>* preSpread = nullptr;
    const std::atomic<float>* preDecay = nullptr;
    const std::atomic<float>* preJitter = nullptr;
    const std::atomic<float>* flamSpread = nullptr;
    const std::atomic<float>* preLevel = nullptr;
    const std::atomic<float>* echoMix = nullptr;
    const std::atomic<float>* ampEnabled = nullptr;
    const std::atomic<float>* ampAttack = nullptr;
    const std::atomic<float>* ampDecay = nullptr;
    const std::atomic<float>* ampSustain = nullptr;
    const std::atomic<float>* ampRelease = nullptr;
    const std::atomic<float>* extraAirType = nullptr;
    const std::atomic<float>* noiseType = nullptr;
    const std::atomic<float>* noiseAttack = nullptr;
    const std::atomic<float>* noiseHold = nullptr;
    const std::atomic<float>* noiseDecay = nullptr;
    const std::atomic<float>* noiseCurve = nullptr;
    const std::atomic<float>* noiseHPF = nullptr;
    const std::atomic<float>* noiseLPF = nullptr;
    const std::atomic<float>* noiseStereoWidth = nullptr;
    const std::atomic<float>* noiseLevel = nullptr;
    const std::atomic<float>* hissColor = nullptr;
    const std::atomic<float>* hissDensity = nullptr;
    const std::atomic<float>* shakerGrain = nullptr;
    const std::atomic<float>* velocity = nullptr;
    const std::atomic<float>* bodyLevel = nullptr;
    const std::atomic<float>* bodyTone = nullptr;
    const std::atomic<float>* bodyDecay = nullptr;
    const std::atomic<float>* clickType = nullptr;
    const std::atomic<float>* clickLevel = nullptr;
    const std::atomic<float>* clickFreq = nullptr;
    const std::atomic<float>* keyTracking = nullptr;
    const std::atomic<float>* reverbSize = nullptr;
    const std::atomic<float>* reverbDecay = nullptr;
    const std::atomic<float>* reverbDamp = nullptr;
    const std::atomic<float>* reverbGate = nullptr;
    const std::atomic<float>* reverbMix = nullptr;
    const std::atomic<float>* distType = nullptr;
    const std::atomic<float>* distDrive = nullptr;
    const std::atomic<float>* distTone = nullptr;
    const std::atomic<float>* distMix = nullptr;
    const std::atomic<float>* compThresh = nullptr;
    const std::atomic<float>* compRatio = nullptr;
    const std::atomic<float>* compAttack = nullptr;
    const std::atomic<float>* compRelease = nullptr;
    const std::atomic<float>* compMakeup = nullptr;
    const std::atomic<float>* compMix = nullptr;
    const std::atomic<float>* limiterCeiling = nullptr;
    const std::atomic<float>* limiterRelease = nullptr;
    const std::atomic<float>* limiterEnabled = nullptr;
    const std::atomic<float>* reverseMode = nullptr;
    const std::atomic<float>* reverseMix = nullptr;
    const std::atomic<float>* eqLowFreq = nullptr;
    const std::atomic<float>* eqLowDb = nullptr;
    const std::atomic<float>* eqMidFreq = nullptr;
    const std::atomic<float>* eqMidDb = nullptr;
    const std::atomic<float>* eqHighFreq = nullptr;
    const std::atomic<float>* eqHighDb = nullptr;
    const std::atomic<float>* stereoWidth = nullptr;
    const std::atomic<float>* outputGain = nullptr;
    const std::atomic<float>* rollEnabled = nullptr;
    const std::atomic<float>* rollDivision = nullptr;

    explicit ParamRefs(const juce::AudioProcessorValueTreeState& apvts) noexcept;
};

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
openhatter::core::EngineSettings readSettings(const ParamRefs& refs,
                                     const MidiCcMapping* midiCc = nullptr) noexcept;
openhatter::core::EngineSettings readSettings(const juce::AudioProcessorValueTreeState& apvts,
                                     const MidiCcMapping* midiCc = nullptr);

} // namespace openhatter::params
