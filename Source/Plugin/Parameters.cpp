#include "Parameters.h"
#include "../suite/MidiCcMapping.h"
#include <optional>
#include <vector>

namespace openhatter::params {

namespace {

using FloatAttributes = juce::AudioParameterFloatAttributes;

float parseMs(const juce::String& text) {
    const auto trimmed = text.trim().toLowerCase();
    const float number = trimmed.getFloatValue();
    if (trimmed.endsWith("ms")) return number;
    if (trimmed.endsWith("s")) return number * 1000.0f;
    return number;
}

float parseHz(const juce::String& text) {
    const float number = text.getFloatValue();
    if (text.containsIgnoreCase("k")) return number * 1000.0f;
    return number;
}

juce::String formatPercent(float amount) {
    return juce::String(juce::roundToInt(amount * 100.0f)) + "%";
}

float parsePercent(const juce::String& text) {
    return text.getFloatValue() / 100.0f;
}

juce::String formatSignedPercent(float amount) {
    const int percent = juce::roundToInt(amount * 100.0f);
    return juce::String(percent > 0 ? "+" : "") + juce::String(percent) + "%";
}

juce::String formatRatio(float ratio) {
    return juce::String(ratio, 1) + ":1";
}

// At 0 ms the reverb gate stays open, so the display shows Off.
juce::String formatGate(float ms) {
    if (ms <= 0.0f) return "Off";
    return formatMs(ms);
}

float parseGate(const juce::String& text) {
    if (text.trim().equalsIgnoreCase("off")) return 0.0f;
    return parseMs(text);
}

FloatAttributes withText(std::function<juce::String(float)> format, std::function<float(const juce::String&)> parse) {
    return FloatAttributes()
        .withStringFromValueFunction([formatValue = std::move(format)](float value, int maximumLength) {
            const auto text = formatValue(value);
            if (maximumLength <= 0) return text;
            return text.substring(0, maximumLength);
        })
        .withValueFromStringFunction(std::move(parse));
}

} // namespace

juce::String formatMs(float ms) {
    if (ms <= 0.0f) return "0 ms";
    if (ms >= 999.5f) return juce::String(ms / 1000.0f, 2) + " s";
    if (ms >= 9.95f) return juce::String(juce::roundToInt(ms)) + " ms";
    return juce::String(ms, ms >= 0.995f ? 1 : 2) + " ms";
}

juce::String formatDb(float db) {
    const int tenths = juce::roundToInt(db * 10.0f);
    if (tenths == 0) return "0.0 dB";
    return juce::String(tenths > 0 ? "+" : "") + juce::String(static_cast<float>(tenths) / 10.0f, 1) + " dB";
}

juce::String formatHz(float hz) {
    if (hz >= 9995.0f) return juce::String(hz / 1000.0f, 1) + " kHz";
    if (hz >= 999.5f) return juce::String(hz / 1000.0f, 2) + " kHz";
    return juce::String(juce::roundToInt(hz)) + " Hz";
}

float eqNoteToHz(int midiNote) noexcept { return suite::eq::noteToHz(midiNote); }

int eqHzToNearestMidi(float hz, int minMidi, int maxMidi) noexcept {
    return suite::eq::nearestMidi(hz, minMidi, maxMidi);
}

juce::String formatEqNote(float hz, int minMidi, int maxMidi) {
    return suite::eq::formatNote(hz, minMidi, maxMidi);
}

std::pair<int, int> eqBandMidiLimits(const juce::String& freqParamId) noexcept {
    return suite::eq::bandLimits(freqParamId);
}

float parseEqNoteOrHz(const juce::String& text, int minMidi, int maxMidi) {
    return suite::eq::parseNoteOrHz(text, minMidi, maxMidi, [](const juce::String& trimmed) {
        return parseHz(trimmed);
    });
}

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout() {
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    const auto msText = withText(formatMs, parseMs);
    const auto hzText = withText(formatHz, parseHz);
    const auto percentText = withText(formatPercent, parsePercent);
    const auto signedPercentText = withText(formatSignedPercent, parsePercent);
    const auto parseNumber = [](const juce::String& text) { return text.getFloatValue(); };
    const auto dbText = withText(formatDb, parseNumber);

    // Stick Bounce / Pre-Chick Articulation
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{ kPreBursts, 1 }, "Stick Strikes", 1, 5, 1));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kPreSpread, 1 }, "Bounce Spread", juce::NormalisableRange<float>(2.0f, 45.0f, 0.1f), 8.0f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kPreDecay, 1 }, "Bounce Decay", juce::NormalisableRange<float>(2.0f, 35.0f, 0.1f), 6.0f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kPreJitter, 1 }, "Bounce Humanize", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.08f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kFlamSpread, 1 }, "Bounce Pan", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.35f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kPreLevel, 1 }, "Bounce Level", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.65f,
        percentText));

    // Tempo-synced echo
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEchoMix, 1 }, "Echo Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ kAmpEnabled, 1 }, "Hold Notes", false));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kAmpAttack, 1 }, "Amp Attack", juce::NormalisableRange<float>(0.05f, 20.0f, 0.05f), 0.35f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kAmpDecay, 1 }, "Amp Decay", juce::NormalisableRange<float>(1.0f, 600.0f, 1.0f, 0.35f), 72.0f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kAmpSustain, 1 }, "Amp Sustain", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.70f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kAmpRelease, 1 }, "Amp Release", juce::NormalisableRange<float>(0.0f, 20000.0f, 1.0f, 0.35f), 180.0f,
        msText));

    // Air Sizzle & Shimmer Hiss
    juce::StringArray noiseTypes{
        "909 Crisp",
        "Anjuna Silk",
        "Velvet Shimmer",
        "Lo-Fi Crunch",
        "808 Analog Metal",
        "Bronze Shimmer",
        "Trance Sizzle",
        "Spectral Wash"
    };
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ kNoiseType, 1 }, "Air Type", noiseTypes, 0));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseAttack, 1 }, "Air Attack", juce::NormalisableRange<float>(0.0f, 2500.0f, 0.1f, 0.30f), 1.5f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseHold, 1 }, "Air Hold", juce::NormalisableRange<float>(0.0f, 120.0f, 0.1f), 12.0f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseDecay, 1 }, "Air Decay", juce::NormalisableRange<float>(20.0f, 5000.0f, 1.0f, 0.38f), 420.0f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseCurve, 1 }, "Air Curve", juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), -0.35f,
        signedPercentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseHPF, 1 }, "Air High-pass", juce::NormalisableRange<float>(60.0f, 6000.0f, 1.0f, 0.35f), 480.0f,
        hzText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseLPF, 1 }, "Air Low-pass", juce::NormalisableRange<float>(1500.0f, 20000.0f, 1.0f, 0.35f), 16500.0f,
        hzText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseStereoWidth, 1 }, "Air Width", juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.2f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kNoiseLevel, 1 }, "Air Level", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.88f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kVelocity, 1 }, "Velocity", juce::NormalisableRange<float>(0.25f, 4.0f, 0.01f, 0.5f), 1.0f));

    // Spun Bronze Cymbal Body
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kBodyLevel, 1 }, "Body Level", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.55f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kBodyTone, 1 }, "Body Tone", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.45f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kBodyDecay, 1 }, "Body Decay", juce::NormalisableRange<float>(25.0f, 900.0f, 1.0f, 0.40f), 150.0f,
        msText));

    // Stick Chick / Transient
    juce::StringArray clickTypes{ "Crisp Stick", "Pedal Foot", "Laser Tick" };
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ kClickType, 1 }, "Stick Contact", clickTypes, 0));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kClickLevel, 1 }, "Stick Level", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.45f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kClickFreq, 1 }, "Stick Tone", juce::NormalisableRange<float>(1000.0f, 14000.0f, 10.0f, 0.35f), 6800.0f,
        hzText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kKeyTracking, 1 }, "Key Tracking", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 1.0f,
        percentText));

    // Shimmer Saturation & Exciter
    juce::StringArray distTypes{ "Tape Warmth", "Tube Sheen", "Hard Clip", "Crystal Exciter" };
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ kDistType, 1 }, "Exciter Type", distTypes, 0));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kDistDrive, 1 }, "Exciter Drive", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.08f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kDistTone, 1 }, "Exciter Sheen", juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), 0.15f,
        signedPercentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kDistMix, 1 }, "Exciter Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.15f,
        percentText));

    // Compressor
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompThresh, 1 }, "Comp Threshold", juce::NormalisableRange<float>(-40.0f, 0.0f, 0.5f), -14.0f,
        dbText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompRatio, 1 }, "Comp Ratio", juce::NormalisableRange<float>(1.0f, 20.0f, 0.1f), 3.5f,
        withText(formatRatio, parseNumber)));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompAttack, 1 }, "Comp Attack", juce::NormalisableRange<float>(0.1f, 50.0f, 0.1f, 0.35f), 4.0f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompRelease, 1 }, "Comp Release", juce::NormalisableRange<float>(10.0f, 500.0f, 1.0f, 0.35f), 65.0f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompMakeup, 1 }, "Comp Makeup", juce::NormalisableRange<float>(0.0f, 24.0f, 0.5f), 2.0f,
        dbText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kCompMix, 1 }, "Comp Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 1.0f,
        percentText));

    // Limiter
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kLimiterCeiling, 1 }, "Limiter Ceiling", juce::NormalisableRange<float>(-12.0f, 0.0f, 0.1f), -0.3f,
        dbText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kLimiterRelease, 1 }, "Limiter Release", juce::NormalisableRange<float>(5.0f, 100.0f, 0.5f), 20.0f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ kLimiterEnabled, 1 }, "Limiter", true));

    // Trance Shimmer Reverb & Choke Gate
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverbSize, 1 }, "Reverb Size", juce::NormalisableRange<float>(0.1f, 1.0f, 0.01f), 0.55f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverbDecay, 1 }, "Reverb Decay", juce::NormalisableRange<float>(50.0f, 2500.0f, 10.0f, 0.35f), 620.0f,
        msText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverbDamp, 1 }, "Reverb Damping", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.25f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverbGate, 1 }, "Reverb Gate", juce::NormalisableRange<float>(0.0f, 1500.0f, 5.0f), 320.0f,
        withText(formatGate, parseGate)));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverbMix, 1 }, "Reverb Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.24f,
        percentText));

    // Reverse & Sync
    juce::StringArray revModes{ "Off", "Beat End (Sync)", "Beat 4 Auto", "1/2 Beat", "1/4 Beat" };
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ kReverseMode, 1 }, "Reverse Sync", revModes, 0));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kReverseMix, 1 }, "Reverse Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f,
        percentText));

    // Global / Master
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ kLockIn, 1 }, "Lock In (WAV)", false));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kStereoWidth, 1 }, "Output Width", juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.15f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kOutputGain, 1 }, "Output Gain", juce::NormalisableRange<float>(-36.0f, 12.0f, 0.5f), 0.0f,
        dbText));
    const auto makeNoteRange = [](int minMidi, int maxMidi) {
        const float minHz = eqNoteToHz(minMidi);
        const float maxHz = eqNoteToHz(maxMidi);
        return juce::NormalisableRange<float>(
            minHz,
            maxHz,
            [minMidi, maxMidi](float, float, float proportion) {
                const float clamped = std::clamp(proportion, 0.0f, 1.0f);
                const int midi = juce::roundToInt(static_cast<float>(minMidi)
                    + clamped * static_cast<float>(maxMidi - minMidi));
                return eqNoteToHz(std::clamp(midi, minMidi, maxMidi));
            },
            [minMidi, maxMidi](float, float, float value) {
                const int midi = eqHzToNearestMidi(value, minMidi, maxMidi);
                return static_cast<float>(midi - minMidi) / static_cast<float>(maxMidi - minMidi);
            },
            [minMidi, maxMidi](float, float, float value) {
                return eqNoteToHz(eqHzToNearestMidi(value, minMidi, maxMidi));
            });
    };
    const auto makeNoteText = [](int minMidi, int maxMidi) {
        return FloatAttributes()
            .withStringFromValueFunction([minMidi, maxMidi](float hz, int) { return formatEqNote(hz, minMidi, maxMidi); })
            .withValueFromStringFunction([minMidi, maxMidi](const juce::String& text) { return parseEqNoteOrHz(text, minMidi, maxMidi); });
    };
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqLowFreq, 1 }, "Low EQ Freq", makeNoteRange(kEqLowMinMidi, kEqLowMaxMidi), eqNoteToHz(40),
        makeNoteText(kEqLowMinMidi, kEqLowMaxMidi)));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqLowDb, 1 }, "Low EQ Gain", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        dbText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqMidFreq, 1 }, "Mid EQ Freq", makeNoteRange(kEqMidMinMidi, kEqMidMaxMidi), eqNoteToHz(83),
        makeNoteText(kEqMidMinMidi, kEqMidMaxMidi)));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqMidDb, 1 }, "Mid EQ Gain", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        dbText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqHighFreq, 1 }, "High EQ Freq", makeNoteRange(kEqHighMinMidi, kEqHighMaxMidi), eqNoteToHz(118),
        makeNoteText(kEqHighMinMidi, kEqHighMaxMidi)));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kEqHighDb, 1 }, "High EQ Gain", juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        dbText));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ kRollEnabled, 1 }, "Roll Enabled", false));
    juce::StringArray rollDivisions{ "1/8", "1/16", "1/32" };
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ kRollDivision, 1 }, "Roll Division", rollDivisions, 1));
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{ kPreset, 1 }, "Preset Index", 0, 55, 0));

    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{ kPresetBank, 8 }, "Preset Bank", 0, 1, 0));
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ kExtraAirType, 8 }, "More Air Models",
        juce::StringArray{ "Off", "Pulse Stack", "Digital Metal", "Crash Splash", "Ride Bell", "Tambourine", "Cabasa" }, 0));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kHissColor, 9 }, "Air Color", juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), 0.0f,
        signedPercentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kHissDensity, 9 }, "Air Density", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.35f,
        percentText));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ kShakerGrain, 9 }, "Air Grain", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f,
        percentText));

    return { params.begin(), params.end() };
}

ParamRefs::ParamRefs(const juce::AudioProcessorValueTreeState& apvts) noexcept
    : preBursts(apvts.getRawParameterValue(kPreBursts)),
      preSpread(apvts.getRawParameterValue(kPreSpread)),
      preDecay(apvts.getRawParameterValue(kPreDecay)),
      preJitter(apvts.getRawParameterValue(kPreJitter)),
      flamSpread(apvts.getRawParameterValue(kFlamSpread)),
      preLevel(apvts.getRawParameterValue(kPreLevel)),
      echoMix(apvts.getRawParameterValue(kEchoMix)),
      ampEnabled(apvts.getRawParameterValue(kAmpEnabled)),
      ampAttack(apvts.getRawParameterValue(kAmpAttack)),
      ampDecay(apvts.getRawParameterValue(kAmpDecay)),
      ampSustain(apvts.getRawParameterValue(kAmpSustain)),
      ampRelease(apvts.getRawParameterValue(kAmpRelease)),
      extraAirType(apvts.getRawParameterValue(kExtraAirType)),
      noiseType(apvts.getRawParameterValue(kNoiseType)),
      noiseAttack(apvts.getRawParameterValue(kNoiseAttack)),
      noiseHold(apvts.getRawParameterValue(kNoiseHold)),
      noiseDecay(apvts.getRawParameterValue(kNoiseDecay)),
      noiseCurve(apvts.getRawParameterValue(kNoiseCurve)),
      noiseHPF(apvts.getRawParameterValue(kNoiseHPF)),
      noiseLPF(apvts.getRawParameterValue(kNoiseLPF)),
      noiseStereoWidth(apvts.getRawParameterValue(kNoiseStereoWidth)),
      noiseLevel(apvts.getRawParameterValue(kNoiseLevel)),
      hissColor(apvts.getRawParameterValue(kHissColor)),
      hissDensity(apvts.getRawParameterValue(kHissDensity)),
      shakerGrain(apvts.getRawParameterValue(kShakerGrain)),
      velocity(apvts.getRawParameterValue(kVelocity)),
      bodyLevel(apvts.getRawParameterValue(kBodyLevel)),
      bodyTone(apvts.getRawParameterValue(kBodyTone)),
      bodyDecay(apvts.getRawParameterValue(kBodyDecay)),
      clickType(apvts.getRawParameterValue(kClickType)),
      clickLevel(apvts.getRawParameterValue(kClickLevel)),
      clickFreq(apvts.getRawParameterValue(kClickFreq)),
      keyTracking(apvts.getRawParameterValue(kKeyTracking)),
      reverbSize(apvts.getRawParameterValue(kReverbSize)),
      reverbDecay(apvts.getRawParameterValue(kReverbDecay)),
      reverbDamp(apvts.getRawParameterValue(kReverbDamp)),
      reverbGate(apvts.getRawParameterValue(kReverbGate)),
      reverbMix(apvts.getRawParameterValue(kReverbMix)),
      distType(apvts.getRawParameterValue(kDistType)),
      distDrive(apvts.getRawParameterValue(kDistDrive)),
      distTone(apvts.getRawParameterValue(kDistTone)),
      distMix(apvts.getRawParameterValue(kDistMix)),
      compThresh(apvts.getRawParameterValue(kCompThresh)),
      compRatio(apvts.getRawParameterValue(kCompRatio)),
      compAttack(apvts.getRawParameterValue(kCompAttack)),
      compRelease(apvts.getRawParameterValue(kCompRelease)),
      compMakeup(apvts.getRawParameterValue(kCompMakeup)),
      compMix(apvts.getRawParameterValue(kCompMix)),
      limiterCeiling(apvts.getRawParameterValue(kLimiterCeiling)),
      limiterRelease(apvts.getRawParameterValue(kLimiterRelease)),
      limiterEnabled(apvts.getRawParameterValue(kLimiterEnabled)),
      reverseMode(apvts.getRawParameterValue(kReverseMode)),
      reverseMix(apvts.getRawParameterValue(kReverseMix)),
      eqLowFreq(apvts.getRawParameterValue(kEqLowFreq)),
      eqLowDb(apvts.getRawParameterValue(kEqLowDb)),
      eqMidFreq(apvts.getRawParameterValue(kEqMidFreq)),
      eqMidDb(apvts.getRawParameterValue(kEqMidDb)),
      eqHighFreq(apvts.getRawParameterValue(kEqHighFreq)),
      eqHighDb(apvts.getRawParameterValue(kEqHighDb)),
      stereoWidth(apvts.getRawParameterValue(kStereoWidth)),
      outputGain(apvts.getRawParameterValue(kOutputGain)),
      rollEnabled(apvts.getRawParameterValue(kRollEnabled)),
      rollDivision(apvts.getRawParameterValue(kRollDivision)) {}

openhatter::core::EngineSettings readSettings(const ParamRefs& refs,
                                     const MidiCcMapping* midiCc) noexcept {
    const auto valueOf = [midiCc](const std::atomic<float>* raw) noexcept {
        if (raw == nullptr) return 0.0f;
        if (midiCc != nullptr) return midiCc->valueFor(raw);
        return raw->load(std::memory_order_relaxed);
    };
    openhatter::core::EngineSettings s;
    if (midiCc != nullptr) {
        s.useLegacyCcVolume = !midiCc->hasMapping(7);
        s.useLegacyCcBrightness = !midiCc->hasMapping(74);
    }

    s.synth.preChickCount = static_cast<int>(valueOf(refs.preBursts));
    s.synth.preChickSpreadMs = valueOf(refs.preSpread);
    s.synth.preChickDecayMs = valueOf(refs.preDecay);
    s.synth.preChickJitter = valueOf(refs.preJitter);
    if (refs.flamSpread != nullptr) s.synth.preChickFlamSpread = valueOf(refs.flamSpread);
    s.synth.preChickLevel = valueOf(refs.preLevel);

    if (refs.echoMix != nullptr) s.effects.echoMix = valueOf(refs.echoMix);
    s.synth.fullAdsrEnabled = valueOf(refs.ampEnabled) > 0.5f;
    s.synth.ampAttackMs = valueOf(refs.ampAttack);
    s.synth.ampDecayMs = valueOf(refs.ampDecay);
    s.synth.ampSustain = valueOf(refs.ampSustain);
    s.synth.ampReleaseMs = valueOf(refs.ampRelease);

    const int extraAir = static_cast<int>(valueOf(refs.extraAirType));
    const int baseAir = static_cast<int>(valueOf(refs.noiseType));
    const int selectedAir = extraAir > 0 ? 7 + extraAir : baseAir;
    s.synth.noiseType = static_cast<openhatter::core::NoiseType>(std::clamp(selectedAir, 0, 13));
    s.synth.noiseAttackMs = valueOf(refs.noiseAttack);
    s.synth.noiseHoldMs = valueOf(refs.noiseHold);
    s.synth.noiseDecayMs = valueOf(refs.noiseDecay);
    s.synth.noiseCurve = valueOf(refs.noiseCurve);
    s.synth.noiseHPF = valueOf(refs.noiseHPF);
    s.synth.noiseLPF = valueOf(refs.noiseLPF);
    s.synth.noiseStereoWidth = valueOf(refs.noiseStereoWidth);
    s.synth.noiseLevel = valueOf(refs.noiseLevel);
    if (refs.hissColor != nullptr) s.synth.hissColor = valueOf(refs.hissColor);
    if (refs.hissDensity != nullptr) s.synth.hissDensity = valueOf(refs.hissDensity);
    if (refs.shakerGrain != nullptr) s.synth.shakerGrain = valueOf(refs.shakerGrain);
    s.synth.velocityCurve = valueOf(refs.velocity);
    if (refs.bodyLevel != nullptr) s.synth.bodyLevel = valueOf(refs.bodyLevel);
    if (refs.bodyTone != nullptr) s.synth.bodyTone = valueOf(refs.bodyTone);
    if (refs.bodyDecay != nullptr) s.synth.bodyDecayMs = valueOf(refs.bodyDecay);

    if (refs.clickType != nullptr) {
        s.synth.chickType = static_cast<openhatter::core::ChickType>(static_cast<int>(valueOf(refs.clickType)));
    }
    s.synth.chickLevel = valueOf(refs.clickLevel);
    s.synth.chickFreqHz = valueOf(refs.clickFreq);
    if (refs.keyTracking != nullptr) s.synth.keyTracking = valueOf(refs.keyTracking);

    s.synth.reverbSize = valueOf(refs.reverbSize);
    s.synth.reverbDecayMs = valueOf(refs.reverbDecay);
    s.synth.reverbDamp = valueOf(refs.reverbDamp);
    s.synth.reverbGateMs = valueOf(refs.reverbGate);
    s.synth.reverbMix = valueOf(refs.reverbMix);

    s.effects.distType = static_cast<openhatter::core::DistortionType>(static_cast<int>(valueOf(refs.distType)));
    s.effects.distDrive = valueOf(refs.distDrive);
    s.effects.distTone = valueOf(refs.distTone);
    s.effects.distMix = valueOf(refs.distMix);

    s.effects.compressor.thresholdDb = valueOf(refs.compThresh);
    s.effects.compressor.ratio = valueOf(refs.compRatio);
    s.effects.compressor.attackMs = valueOf(refs.compAttack);
    s.effects.compressor.releaseMs = valueOf(refs.compRelease);
    s.effects.compressor.makeupDb = valueOf(refs.compMakeup);
    s.effects.compressor.mix = valueOf(refs.compMix);

    s.effects.limiter.ceilingDb = valueOf(refs.limiterCeiling);
    s.effects.limiter.releaseMs = valueOf(refs.limiterRelease);
    s.effects.limiter.enabled = valueOf(refs.limiterEnabled) > 0.5f;

    s.effects.reverseMode = static_cast<openhatter::core::ReverseSyncMode>(static_cast<int>(valueOf(refs.reverseMode)));
    s.effects.reverseMix = valueOf(refs.reverseMix);

    s.effects.eq.lowFreqHz = valueOf(refs.eqLowFreq);
    s.effects.eq.lowGainDb = valueOf(refs.eqLowDb);
    s.effects.eq.midFreqHz = valueOf(refs.eqMidFreq);
    s.effects.eq.midGainDb = valueOf(refs.eqMidDb);
    s.effects.eq.highFreqHz = valueOf(refs.eqHighFreq);
    s.effects.eq.highGainDb = valueOf(refs.eqHighDb);
    s.effects.stereoWidth = valueOf(refs.stereoWidth);
    s.effects.outputGainDb = valueOf(refs.outputGain);
    s.rollEnabled = valueOf(refs.rollEnabled) > 0.5f;
    s.rollDivision = static_cast<int>(valueOf(refs.rollDivision));

    return s;
}

openhatter::core::EngineSettings readSettings(const juce::AudioProcessorValueTreeState& apvts,
                                     const MidiCcMapping* midiCc) {
    return readSettings(ParamRefs{ apvts }, midiCc);
}

} // namespace openhatter::params
