#include "Parameters.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Presets.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <functional>
#include <new>
#include <numeric>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace {
std::atomic<uint64_t> pluginCallbackAllocations { 0 };
thread_local bool countPluginCallbackAllocations = false;

void checkVisibleControls(juce::Component& component, juce::Component& editor,
                          std::vector<juce::Rectangle<int>>& targets) {
    for (auto* child : component.getChildren()) {
        if (!child->isVisible()) continue;
        if (auto* button = dynamic_cast<juce::TextButton*>(child)) {
            INFO(button->getButtonText());
            CHECK(button->getWidth() >= 40);
            CHECK(button->getHeight() >= 36);
            CHECK(button->getTooltip().isNotEmpty());
            const auto font = button->getLookAndFeel().getTextButtonFont(*button, button->getHeight());
            CHECK(font.getHeight() >= 14.0f);
            CHECK(juce::GlyphArrangement::getStringWidthInt(font, button->getButtonText()) <= button->getWidth() - 8);
        } else if (auto* box = dynamic_cast<juce::ComboBox*>(child)) {
            INFO(box->getName());
            CHECK(box->getHeight() >= 36);
            const auto font = box->getLookAndFeel().getComboBoxFont(*box);
            for (int item = 0; item < box->getNumItems(); ++item)
                CHECK(juce::GlyphArrangement::getStringWidthInt(font, box->getItemText(item)) <= box->getWidth() - 32);
        } else if (auto* title = dynamic_cast<juce::Label*>(child); title != nullptr && dynamic_cast<openhatter::ui::Knob*>(&component) != nullptr) {
            INFO(title->getText());
            const auto area = title->getBorderSize().subtractedFrom(title->getLocalBounds());
            CHECK(juce::GlyphArrangement::getStringWidth(title->getFont(), title->getText()) * title->getMinimumHorizontalScale()
                  <= static_cast<float>(area.getWidth()));
            continue;
        } else if (!dynamic_cast<juce::Slider*>(child)) {
            checkVisibleControls(*child, editor, targets);
            continue;
        }
        const auto bounds = editor.getLocalArea(child, child->getLocalBounds().toFloat()).toNearestIntEdges();
        REQUIRE(editor.getLocalBounds().contains(bounds));
        CHECK(std::none_of(targets.begin(), targets.end(), [&](const auto& other) { return other.intersects(bounds); }));
        targets.push_back(bounds);
    }
}

// Weights brightness by alpha, so 40% opacity reads as 40%.
float meanBrightness(juce::Component& control) {
    const auto image = control.createComponentSnapshot(control.getLocalBounds());
    const juce::Image::BitmapData pixels(image, juce::Image::BitmapData::readOnly);
    double sum = 0.0;
    std::ranges::for_each(std::views::iota(0, image.getHeight()), [&](int y) {
        std::ranges::for_each(std::views::iota(0, image.getWidth()), [&](int x) {
            const auto colour = pixels.getPixelColour(x, y);
            sum += colour.getBrightness() * colour.getFloatAlpha();
        });
    });
    return static_cast<float>(sum / (image.getWidth() * image.getHeight()));
}

void click(juce::Component& target) {
    const auto pos = target.getLocalBounds().getCentre().toFloat();
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(), pos,
        juce::ModifierKeys::leftButtonModifier, 1, 0, 0, 0, 0, &target, &target, now, pos, now, 1, false);
    target.mouseDown(event);
    target.mouseUp(event);
}

// Returns the descendants that pass the filter. visibleOnly skips hidden branches.
std::vector<juce::Component*> findAll(juce::Component& root, bool visibleOnly,
                                      const std::function<bool(juce::Component&)>& keep) {
    std::vector<juce::Component*> found;
    const std::function<void(juce::Component&)> walk = [&](juce::Component& parent) {
        std::ranges::for_each(parent.getChildren(), [&](juce::Component* child) {
            if (visibleOnly && !child->isVisible()) return;
            if (keep(*child)) found.push_back(child);
            walk(*child);
        });
    };
    walk(root);
    return found;
}

juce::Component* findOne(juce::Component& root, bool visibleOnly, const std::function<bool(juce::Component&)>& keep) {
    const auto found = findAll(root, visibleOnly, keep);
    REQUIRE(found.size() == 1);
    return found.front();
}

juce::TextButton* findButton(juce::Component& root, const juce::String& text) {
    const auto matches = findAll(root, true, [&](juce::Component& component) {
        auto* button = dynamic_cast<juce::TextButton*>(&component);
        return button != nullptr && button->getButtonText() == text;
    });
    if (matches.empty()) return nullptr;
    return dynamic_cast<juce::TextButton*>(matches.front());
}
}

void* operator new(std::size_t size) {
    if (countPluginCallbackAllocations)
        pluginCallbackAllocations.fetch_add(1, std::memory_order_relaxed);
    if (void* memory = std::malloc(size == 0 ? 1 : size))
        return memory;
    throw std::bad_alloc();
}

void* operator new[](std::size_t size) {
    if (countPluginCallbackAllocations)
        pluginCallbackAllocations.fetch_add(1, std::memory_order_relaxed);
    if (void* memory = std::malloc(size == 0 ? 1 : size))
        return memory;
    throw std::bad_alloc();
}

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

TEST_CASE("OpenHatterProcessor instantiates with valid parameters", "[plugin]") {
    OpenHatterProcessor processor;
    REQUIRE(processor.getName() == "openHatter");
    REQUIRE(processor.acceptsMidi());
    REQUIRE_FALSE(processor.producesMidi());

    REQUIRE(processor.parameters.getParameter(openhatter::params::kPreBursts) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kFlamSpread) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kClickType) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kNoiseType) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kVelocity) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kBodyLevel) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kBodyTone) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kBodyDecay) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kKeyTracking) != nullptr);
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kKeyTracking)->load() - 1.0f) < 0.001f);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kDistDrive) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kCompThresh) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kLimiterCeiling) != nullptr);
    REQUIRE(processor.parameters.getParameter(openhatter::params::kReverbMix) != nullptr);
}

TEST_CASE("OpenHatter echo control is automatable", "[plugin][parameters]") {
    OpenHatterProcessor processor;
    for (const auto* id : { openhatter::params::kEchoMix }) {
        auto* parameter = processor.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        CHECK(parameter->isAutomatable());
    }
}

TEST_CASE("Every float parameter reads back the text it displays", "[plugin][parameters][text]") {
    OpenHatterProcessor processor;
    std::ranges::for_each(processor.getParameters(), [](juce::AudioProcessorParameter* parameter) {
        auto* floatType = dynamic_cast<juce::AudioParameterFloat*>(parameter);
        if (floatType == nullptr) return;
        juce::RangedAudioParameter& floatParameter = *floatType;
        std::ranges::for_each(std::array{ 0.0f, 0.13f, 0.37f, 0.5f, 0.71f, 1.0f, floatParameter.getDefaultValue() },
            [&](float normalised) {
                const auto text = floatParameter.getText(normalised, 0);
                INFO(floatParameter.getName(64) << " shows " << text);
                const float readBack = floatParameter.getValueForText(text);
                CHECK(floatParameter.getText(readBack, 0) == text);
                const float shown = floatParameter.convertTo0to1(floatParameter.convertFrom0to1(normalised));
                // Whole-ms text moves a 2-35 ms range by up to 1.5%.
                CHECK(std::abs(readBack - shown) < 0.02f);
            });
    });
}

TEST_CASE("Readouts use one format per unit and accept typed units", "[plugin][parameters][text]") {
    namespace ids = openhatter::params;
    OpenHatterProcessor processor;
    const auto shown = [&](const char* id, float value) {
        auto* parameter = processor.parameters.getParameter(id);
        return parameter->getText(parameter->convertTo0to1(value), 0);
    };
    const auto typed = [&](const char* id, const char* entry) {
        auto* parameter = processor.parameters.getParameter(id);
        return parameter->convertFrom0to1(parameter->getValueForText(entry));
    };
    CHECK(shown(ids::kNoiseLevel, 0.86f) == "86%");
    CHECK(shown(ids::kNoiseCurve, -0.08f) == "-8%");
    CHECK(shown(ids::kNoiseCurve, 0.2f) == "+20%");
    CHECK(shown(ids::kNoiseLPF, 17000.0f) == "17.0 kHz");
    CHECK(shown(ids::kEqMidFreq, 987.77f) == "A5");
    CHECK(shown(ids::kEqLowFreq, 82.41f) == "E2");
    CHECK(shown(ids::kEqHighFreq, 7458.62f) == "A8");
    CHECK(shown(ids::kNoiseHPF, 850.0f) == "850 Hz");
    CHECK(shown(ids::kAmpAttack, 0.35f) == "0.35 ms");
    CHECK(shown(ids::kAmpAttack, 9.0f) == "9.0 ms");
    CHECK(shown(ids::kAmpDecay, 160.0f) == "160 ms");
    CHECK(shown(ids::kAmpRelease, 1200.0f) == "1.20 s");
    CHECK(shown(ids::kAmpRelease, 20000.0f) == "20.00 s");
    CHECK(shown(ids::kCompRatio, 2.5f) == "2.5:1");
    CHECK(shown(ids::kOutputGain, 3.0f) == "+3.0 dB");
    CHECK(shown(ids::kEqLowDb, 0.0f) == "0.0 dB");
    CHECK(shown(ids::kCompThresh, -14.0f) == "-14.0 dB");
    CHECK(shown(ids::kReverbGate, 0.0f) == "Off");

    CHECK(std::abs(typed(ids::kNoiseLPF, "17 kHz") - 17000.0f) < 1.0f);
    CHECK(std::abs(typed(ids::kNoiseLPF, "17k") - 17000.0f) < 1.0f);
    CHECK(std::abs(typed(ids::kNoiseLPF, "17000") - 17000.0f) < 1.0f);
    CHECK(std::abs(typed(ids::kNoiseLevel, "50%") - 0.5f) < 0.001f);
    CHECK(std::abs(typed(ids::kNoiseLevel, "50") - 0.5f) < 0.001f);
    CHECK(std::abs(typed(ids::kAmpRelease, "1.2 s") - 1200.0f) < 1.0f);
    CHECK(std::abs(typed(ids::kAmpRelease, "1200 ms") - 1200.0f) < 1.0f);
    CHECK(std::abs(typed(ids::kOutputGain, "+3 dB") - 3.0f) < 0.01f);
    CHECK(std::abs(typed(ids::kCompRatio, "4:1") - 4.0f) < 0.01f);
    CHECK(typed(ids::kReverbGate, "off") < 0.001f);

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* lowPass = dynamic_cast<juce::Slider*>(findOne(*editor, false, [](juce::Component& component) {
        return dynamic_cast<juce::Slider*>(&component) != nullptr && component.getComponentID() == ids::kNoiseLPF;
    }));
    CHECK(std::abs(lowPass->getValueFromText("17 kHz") - 17000.0) < 1.0);
    CHECK(lowPass->getTextFromValue(17000.0) == "17.0 kHz");
}

TEST_CASE("Control labels name the right controls and match the host names", "[plugin][ui][names]") {
    namespace ids = openhatter::params;
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto isBound = [&](juce::Component& component) {
        return (dynamic_cast<juce::Slider*>(&component) != nullptr || dynamic_cast<juce::ComboBox*>(&component) != nullptr)
            && processor.parameters.getParameter(component.getComponentID()) != nullptr;
    };
    const auto everyControl = findAll(*editor, false, isBound);
    REQUIRE(everyControl.size() == 60);
    std::ranges::for_each(everyControl, [&](juce::Component* control) {
        const auto hostName = processor.parameters.getParameter(control->getComponentID())->getName(64);
        INFO(control->getName() << " is " << hostName << " in the host");
        CHECK(hostName.containsIgnoreCase(control->getName()));
    });

    const auto editorBounds = [&](const char* id) {
        const auto match = std::ranges::find_if(everyControl, [&](juce::Component* control) {
            return control->getComponentID() == id;
        });
        REQUIRE(match != everyControl.end());
        return editor->getLocalArea(*match, (*match)->getLocalBounds());
    };
    CHECK(editorBounds(ids::kBodyLevel).getBottom() <= editorBounds(ids::kClickType).getY());
    CHECK(editorBounds(ids::kClickType).getBottom() <= editorBounds(ids::kPreBursts).getY());

    auto* detail = findButton(*editor, "Advanced controls");
    REQUIRE(detail != nullptr);
    click(*findButton(*editor, "Layers"));
    click(*detail);
    std::vector<juce::String> names;
    std::ranges::transform(findAll(*editor, true, isBound), std::back_inserter(names),
                           [](juce::Component* control) { return control->getName(); });
    REQUIRE(names.size() == 26);
    std::ranges::sort(names);
    CHECK(std::ranges::adjacent_find(names) == names.end());
}

TEST_CASE("Hold notes dims the air tail knobs and the one-shot release arc stops at its cap", "[plugin][ui][hold]") {
    namespace ids = openhatter::params;
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto slider = [&](const char* id) {
        return dynamic_cast<juce::Slider*>(findOne(*editor, false, [&](juce::Component& component) {
            return dynamic_cast<juce::Slider*>(&component) != nullptr && component.getComponentID() == id;
        }));
    };
    const auto badgeText = [&] {
        return dynamic_cast<juce::Label*>(findOne(*editor, false, [](juce::Component& component) {
            auto* label = dynamic_cast<juce::Label*>(&component);
            return label != nullptr && (label->getText() == "Held" || label->getText() == "One-shot");
        }))->getText();
    };
    auto* release = slider(ids::kAmpRelease);
    const auto releaseLimit = [&] {
        return static_cast<double>(release->getProperties()[openhatter::ui::kArcLimitProperty]);
    };
    const std::array tailIds{ ids::kNoiseAttack, ids::kNoiseHold, ids::kNoiseDecay, ids::kNoiseCurve };

    CHECK(badgeText() == "One-shot");
    CHECK(slider(ids::kNoiseDecay)->getParentComponent()->getAlpha() > 0.99f);
    CHECK(std::abs(releaseLimit() - release->valueToProportionOfLength(800.0)) < 1.0e-6);

    processor.parameters.getParameter(ids::kAmpEnabled)->setValueNotifyingHost(1.0f);
    CHECK(badgeText() == "Held");
    std::ranges::for_each(tailIds, [&](const char* id) {
        INFO(id);
        CHECK(slider(id)->getParentComponent()->getAlpha() < 0.5f);
        CHECK(slider(id)->getTooltip().contains("One-shot"));
    });
    CHECK(slider(ids::kBodyDecay)->getParentComponent()->getAlpha() > 0.99f);
    CHECK(releaseLimit() > 0.999);
}

TEST_CASE("Switched-off sections dim the controls they disable", "[plugin][ui][inactive]") {
    namespace ids = openhatter::params;
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto control = [&](const char* id) {
        return findOne(*editor, false, [&](juce::Component& component) { return component.getComponentID() == id; });
    };
    const auto set = [&](const char* id, float value) {
        auto* parameter = processor.parameters.getParameter(id);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    const std::array dependents{ ids::kLimiterCeiling, ids::kLimiterRelease, ids::kRollDivision, ids::kReverseMix };

    set(ids::kLimiterEnabled, 0.0f);
    set(ids::kRollEnabled, 0.0f);
    set(ids::kReverseMode, 0.0f);
    std::ranges::for_each(dependents, [&](const char* id) {
        INFO(id);
        CHECK(control(id)->getParentComponent()->getAlpha() < 0.5f);
    });
    auto* ceiling = dynamic_cast<juce::SettableTooltipClient*>(control(ids::kLimiterCeiling));
    REQUIRE(ceiling != nullptr);
    CHECK(ceiling->getTooltip().contains("Turn the limiter on"));

    set(ids::kLimiterEnabled, 1.0f);
    set(ids::kRollEnabled, 1.0f);
    set(ids::kReverseMode, 2.0f);
    std::ranges::for_each(dependents, [&](const char* id) {
        INFO(id);
        CHECK(control(id)->getParentComponent()->getAlpha() > 0.99f);
    });
}

TEST_CASE("Controls dim while the level they depend on is at zero", "[plugin][ui][inactive]") {
    namespace ids = openhatter::params;
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto control = [&](const char* id) {
        return findOne(*editor, false, [&](juce::Component& component) { return component.getComponentID() == id; });
    };
    const auto set = [&](const char* id, float value) {
        auto* parameter = processor.parameters.getParameter(id);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    const std::array<std::pair<const char*, std::vector<const char*>>, 6> levels{{
        { ids::kReverbMix, { ids::kReverbSize, ids::kReverbDecay, ids::kReverbDamp, ids::kReverbGate } },
        { ids::kDistMix, { ids::kDistType, ids::kDistDrive, ids::kDistTone } },
        { ids::kCompMix, { ids::kCompThresh, ids::kCompRatio, ids::kCompAttack, ids::kCompRelease, ids::kCompMakeup } },
        { ids::kReverseMode, { ids::kReverseMix } },
        { ids::kNoiseLevel, { ids::kNoiseDecay, ids::kNoiseCurve } },
        { ids::kBodyLevel, { ids::kBodyTone, ids::kBodyDecay } }
    }};
    std::ranges::for_each(levels, [&](const auto& level) {
        INFO(level.first);
        set(level.first, 0.0f);
        std::ranges::for_each(level.second, [&](const char* id) {
            INFO(id);
            CHECK(control(id)->getParentComponent()->getAlpha() < 0.5f);
        });
        set(level.first, 1.0f);
        std::ranges::for_each(level.second, [&](const char* id) {
            INFO(id);
            CHECK(control(id)->getParentComponent()->getAlpha() > 0.99f);
        });
    });

    set(ids::kAmpEnabled, 1.0f);
    set(ids::kNoiseLevel, 0.0f);
    const auto decayTip = dynamic_cast<juce::SettableTooltipClient*>(control(ids::kNoiseDecay))->getTooltip();
    CHECK(decayTip.contains("One-shot"));
    CHECK(decayTip.contains("Raise Air level"));
    set(ids::kAmpEnabled, 0.0f);
    CHECK(control(ids::kNoiseDecay)->getParentComponent()->getAlpha() < 0.5f);
    set(ids::kNoiseLevel, 0.5f);
    CHECK(control(ids::kNoiseDecay)->getParentComponent()->getAlpha() > 0.99f);
}

TEST_CASE("OpenHatter tempo-synced echo shapes output", "[plugin][dsp]") {
    OpenHatterProcessor dryProc, enhancedProc;
    dryProc.prepareToPlay(48000.0, 16000);
    enhancedProc.prepareToPlay(48000.0, 16000);
    for (const auto& [id, val] : { std::pair{openhatter::params::kEchoMix, 0.8f} }) {
        auto* param = enhancedProc.parameters.getParameter(id);
        REQUIRE(param != nullptr);
        param->setValueNotifyingHost(param->convertTo0to1(val));
    }
    juce::AudioBuffer<float> dryBuf(2, 16000), enhancedBuf(2, 16000);
    juce::MidiBuffer midi1, midi2;
    midi1.addEvent(juce::MidiMessage::noteOn(1, 66, 1.0f), 0);
    midi2.addEvent(juce::MidiMessage::noteOn(1, 66, 1.0f), 0);
    dryProc.processBlock(dryBuf, midi1);
    enhancedProc.processBlock(enhancedBuf, midi2);
    float lateDry = 0.0f, lateEnhanced = 0.0f;
    for (int i = 8000; i < 16000; ++i) {
        lateDry += std::abs(dryBuf.getSample(0, i));
        lateEnhanced += std::abs(enhancedBuf.getSample(0, i));
    }
    REQUIRE(lateEnhanced > lateDry + 1.0f);
}

TEST_CASE("OpenHatter echo maps to render settings and survives state restore", "[plugin][parameters]") {
    OpenHatterProcessor processor;
    const std::array<std::pair<const char*, float>, 1> values {{
        { openhatter::params::kEchoMix, 0.45f }
    }};
    for (const auto& [id, value] : values) {
        auto* parameter = processor.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    }

    const auto settings = openhatter::params::readSettings(processor.parameters);
    CHECK(std::abs(settings.effects.echoMix - 0.45f) < 0.011f);

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenHatterProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    for (const auto& [id, value] : values)
        CHECK(std::abs(restored.parameters.getRawParameterValue(id)->load() - value) < 0.011f);
}

TEST_CASE("OpenHatter presets reset the envelope unless the envelope section is locked", "[plugin][presets][preset_lock]") {
    OpenHatterProcessor processor;
    const auto setValue = [&processor](const char* id, float value) {
        auto* parameter = processor.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    setValue(openhatter::params::kAmpAttack, 14.0f);
    processor.setCurrentProgram(1);
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kAmpAttack)->load() - 0.15f) < 0.06f);

    processor.setParamLocked(openhatter::params::kAmpAttack, true);
    setValue(openhatter::params::kAmpAttack, 7.0f);
    processor.setCurrentProgram(2);
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kAmpAttack)->load() - 7.0f) < 0.1f);
}

TEST_CASE("OpenHatter exposes one velocity path and a straight roll", "[plugin][performance]") {
    OpenHatterProcessor processor;
    REQUIRE(processor.parameters.getParameter(openhatter::params::kVelocity) != nullptr);
    REQUIRE(processor.parameters.getParameter("velocity_air") == nullptr);
    REQUIRE(processor.parameters.getParameter("velocity_chick") == nullptr);
    REQUIRE(processor.parameters.getParameter("velocity_reverb") == nullptr);
    REQUIRE(processor.parameters.getParameter("midi_choke_note") == nullptr);
    REQUIRE(processor.parameters.getParameter("midi_choke_cc") == nullptr);
    REQUIRE(processor.parameters.getParameter("roll_enabled") != nullptr);
    REQUIRE(processor.parameters.getParameter("roll_division") != nullptr);
    REQUIRE(processor.parameters.getParameter("roll_swing") == nullptr);
    REQUIRE(processor.parameters.getParameter("roll_accent") == nullptr);
}

TEST_CASE("OpenHatter exposes opt-in Full ADSR with a 20-second release range", "[plugin][midi]") {
    OpenHatterProcessor processor;
    auto* enabled = processor.parameters.getParameter("amp_enabled");
    auto* release = processor.parameters.getParameter(openhatter::params::kAmpRelease);
    REQUIRE(enabled != nullptr);
    REQUIRE(release != nullptr);
    REQUIRE(std::abs(processor.parameters.getRawParameterValue("amp_enabled")->load()) < 0.001f);
    REQUIRE(std::abs(release->convertFrom0to1(0.0f)) < 0.001f);
    REQUIRE(std::abs(release->convertFrom0to1(1.0f) - 20000.0f) < 0.1f);
}

TEST_CASE("Full ADSR applies matching note-off at its exact MIDI sample offset", "[plugin][midi]") {
    OpenHatterProcessor processor;
    const auto setValue = [&processor](const char* id, float value) {
        auto* parameter = processor.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    setValue("amp_enabled", 1.0f);
    setValue(openhatter::params::kKeyTracking, 0.0f);
    setValue(openhatter::params::kAmpAttack, 0.05f);
    setValue(openhatter::params::kAmpDecay, 1.0f);
    setValue(openhatter::params::kAmpSustain, 1.0f);
    setValue(openhatter::params::kAmpRelease, 0.0f);
    setValue(openhatter::params::kReverbMix, 0.0f);
    setValue(openhatter::params::kEchoMix, 0.0f);
    setValue(openhatter::params::kDistMix, 0.0f);
    setValue(openhatter::params::kCompMix, 0.0f);
    setValue(openhatter::params::kLimiterEnabled, 0.0f);
    setValue(openhatter::params::kBodyLevel, 0.0f);
    setValue(openhatter::params::kPreLevel, 0.0f);
    setValue(openhatter::params::kNoiseDecay, 40.0f);
    setValue(openhatter::params::kOutputGain, -6.0f);
    processor.prepareToPlay(48000.0, 512);

    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 46, static_cast<juce::uint8>(110)), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 46), 128);
    processor.processBlock(buffer, midi);

    const auto* left = buffer.getReadPointer(0);
    const auto beforeNoteOff = std::max_element(left, left + 128, [](float lhs, float rhs) {
        return std::abs(lhs) < std::abs(rhs);
    });
    const auto afterNoteOff = std::max_element(left + 128, left + 512, [](float lhs, float rhs) {
        return std::abs(lhs) < std::abs(rhs);
    });
    REQUIRE(std::abs(*beforeNoteOff) > 0.001f);
    REQUIRE(std::abs(*afterNoteOff) < 1.0e-8f);
}

TEST_CASE("Full ADSR note-off matches both MIDI note and channel", "[plugin][midi]") {
    OpenHatterProcessor processor;
    OpenHatterProcessor reference;
    const auto setValue = [](OpenHatterProcessor& target, const char* id, float value) {
        auto* parameter = target.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    setValue(processor, "amp_enabled", 1.0f);
    setValue(processor, openhatter::params::kAmpAttack, 0.05f);
    setValue(processor, openhatter::params::kAmpDecay, 1.0f);
    setValue(processor, openhatter::params::kAmpSustain, 1.0f);
    setValue(processor, openhatter::params::kAmpRelease, 0.0f);
    setValue(processor, openhatter::params::kReverbMix, 0.0f);
    setValue(processor, openhatter::params::kDistMix, 0.0f);
    setValue(processor, openhatter::params::kCompMix, 0.0f);
    setValue(processor, openhatter::params::kLimiterEnabled, 0.0f);
    setValue(reference, "amp_enabled", 1.0f);
    setValue(reference, openhatter::params::kAmpAttack, 0.05f);
    setValue(reference, openhatter::params::kAmpDecay, 1.0f);
    setValue(reference, openhatter::params::kAmpSustain, 1.0f);
    setValue(reference, openhatter::params::kAmpRelease, 0.0f);
    setValue(reference, openhatter::params::kReverbMix, 0.0f);
    setValue(reference, openhatter::params::kDistMix, 0.0f);
    setValue(reference, openhatter::params::kCompMix, 0.0f);
    setValue(reference, openhatter::params::kLimiterEnabled, 0.0f);
    processor.prepareToPlay(48000.0, 512);
    reference.prepareToPlay(48000.0, 512);

    juce::AudioBuffer<float> buffer(2, 512);
    juce::AudioBuffer<float> referenceBuffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(2, 60, static_cast<juce::uint8>(110)), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 128);
    midi.addEvent(juce::MidiMessage::noteOff(2, 61), 128);
    juce::MidiBuffer referenceMidi;
    referenceMidi.addEvent(juce::MidiMessage::noteOn(2, 60, static_cast<juce::uint8>(110)), 0);
    processor.processBlock(buffer, midi);
    reference.processBlock(referenceBuffer, referenceMidi);

    REQUIRE(std::equal(buffer.getReadPointer(0) + 128, buffer.getReadPointer(0) + 512,
                       referenceBuffer.getReadPointer(0) + 128));
    REQUIRE(std::equal(buffer.getReadPointer(1) + 128, buffer.getReadPointer(1) + 512,
                       referenceBuffer.getReadPointer(1) + 128));

    // Releasing channel 1 leaves channel 2's same-pitch voice sounding until channel 2 releases.
    OpenHatterProcessor poly;
    setValue(poly, "amp_enabled", 1.0f);
    setValue(poly, openhatter::params::kAmpAttack, 0.05f);
    setValue(poly, openhatter::params::kAmpDecay, 1.0f);
    setValue(poly, openhatter::params::kAmpSustain, 1.0f);
    setValue(poly, openhatter::params::kAmpRelease, 0.0f);
    setValue(poly, openhatter::params::kReverbMix, 0.0f);
    setValue(poly, openhatter::params::kDistMix, 0.0f);
    setValue(poly, openhatter::params::kCompMix, 0.0f);
    setValue(poly, openhatter::params::kLimiterEnabled, 0.0f);
    poly.prepareToPlay(48000.0, 512);

    juce::AudioBuffer<float> polyBuffer(2, 512);
    juce::MidiBuffer polyMidi;
    polyMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
    polyMidi.addEvent(juce::MidiMessage::noteOn(2, 60, static_cast<juce::uint8>(110)), 64);
    polyMidi.addEvent(juce::MidiMessage::noteOff(1, 60), 128);
    polyMidi.addEvent(juce::MidiMessage::noteOff(2, 60), 256);
    poly.processBlock(polyBuffer, polyMidi);

    REQUIRE(polyBuffer.getMagnitude(0, 128, 128) > 0.001f);
    REQUIRE(polyBuffer.getMagnitude(0, 256, 256) < 1.0e-8f);
}

TEST_CASE("Pitch bend and sustain land on their sample at any block size", "[plugin][midi]") {
    const auto render = [](int blockSize) {
        OpenHatterProcessor processor;
        processor.prepareToPlay(48000.0, blockSize);
        std::vector<float> output;
        for (int done = 0; done < 8192; done += blockSize) {
            juce::AudioBuffer<float> buffer(2, blockSize);
            juce::MidiBuffer midi;
            for (int event = 0; event < 8192; event += 300) {
                if (event < done || event >= done + blockSize) continue;
                if (event == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
                midi.addEvent(juce::MidiMessage::pitchWheel(1, 8192 + event / 2), event - done);
                midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, event % 600 == 0 ? 127 : 0), event - done);
            }
            processor.processBlock(buffer, midi);
            output.insert(output.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + blockSize);
        }
        return output;
    };
    const auto small = render(64);
    const auto large = render(2048);
    float difference = 0.0f;
    for (size_t index = 0; index < small.size(); ++index)
        difference = std::max(difference, std::abs(small[index] - large[index]));
    CHECK(difference < 1.0e-4f);
}

TEST_CASE("Full ADSR holds through sustain and completes a 20-second release", "[plugin][midi]") {
    OpenHatterProcessor processor;
    const auto setValue = [&processor](const char* id, float value) {
        auto* parameter = processor.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    setValue("amp_enabled", 1.0f);
    setValue(openhatter::params::kAmpAttack, 0.05f);
    setValue(openhatter::params::kAmpDecay, 1.0f);
    setValue(openhatter::params::kAmpSustain, 1.0f);
    setValue(openhatter::params::kAmpRelease, 20000.0f);
    setValue(openhatter::params::kNoiseLevel, 1.0f);
    setValue(openhatter::params::kNoiseHPF, 100.0f);
    setValue(openhatter::params::kClickLevel, 0.0f);
    setValue(openhatter::params::kPreLevel, 0.0f);
    setValue(openhatter::params::kReverbMix, 0.0f);
    setValue(openhatter::params::kDistMix, 0.0f);
    setValue(openhatter::params::kCompMix, 0.0f);
    setValue(openhatter::params::kLimiterEnabled, 0.0f);
    processor.prepareToPlay(1000.0, 22000);

    juce::AudioBuffer<float> buffer(2, 22000);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(110)), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 69), 100);
    processor.processBlock(buffer, midi);

    const auto* left = buffer.getReadPointer(0);
    const auto duringRelease = std::max_element(left + 10000, left + 10200, [](float lhs, float rhs) {
        return std::abs(lhs) < std::abs(rhs);
    });
    const auto afterReleaseAndTail = std::max_element(left + 21000, left + 22000, [](float lhs, float rhs) {
        return std::abs(lhs) < std::abs(rhs);
    });
    REQUIRE(std::abs(*duringRelease) > 0.001f);
    REQUIRE(std::abs(*afterReleaseAndTail) < 1.0e-8f);
    REQUIRE(processor.getTailLengthSeconds() > 20.0);
}

TEST_CASE("A note-off sent while bypassed releases the held hat", "[plugin][midi]") {
    OpenHatterProcessor processor;
    const auto setValue = [&processor](const char* id, float value) {
        auto* parameter = processor.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    setValue(openhatter::params::kAmpEnabled, 1.0f);
    setValue(openhatter::params::kAmpSustain, 1.0f);
    setValue(openhatter::params::kAmpRelease, 0.0f);
    setValue(openhatter::params::kReverbMix, 0.0f);
    setValue(openhatter::params::kDistMix, 0.0f);
    setValue(openhatter::params::kCompMix, 0.0f);
    processor.prepareToPlay(48000.0, 1024);
    juce::AudioBuffer<float> buffer(2, 1024);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(110)), 0);
    processor.processBlock(buffer, midi);
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
    processor.processBlockBypassed(buffer, midi);
    CHECK(buffer.getMagnitude(0, 1024) == 0.0f);
    midi.clear();
    processor.processBlock(buffer, midi);
    processor.processBlock(buffer, midi);
    CHECK(buffer.getMagnitude(0, 1024) < 1.0e-7f);
}

TEST_CASE("MIDI note-off leaves the default one-shot output unchanged", "[plugin][midi]") {
    OpenHatterProcessor withNoteOff;
    OpenHatterProcessor withoutNoteOff;
    withNoteOff.prepareToPlay(48000.0, 256);
    withoutNoteOff.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> firstWith(2, 256);
    juce::AudioBuffer<float> firstWithout(2, 256);
    juce::MidiBuffer noteOn;
    noteOn.addEvent(juce::MidiMessage::noteOn(1, 46, static_cast<juce::uint8>(110)), 0);
    withNoteOff.processBlock(firstWith, noteOn);
    withoutNoteOff.processBlock(firstWithout, noteOn);

    juce::AudioBuffer<float> secondWith(2, 512);
    juce::AudioBuffer<float> secondWithout(2, 512);
    juce::MidiBuffer noteOff;
    noteOff.addEvent(juce::MidiMessage::noteOff(1, 46), 64);
    juce::MidiBuffer noMidi;
    withNoteOff.processBlock(secondWith, noteOff);
    withoutNoteOff.processBlock(secondWithout, noMidi);

    REQUIRE(std::equal(secondWith.getReadPointer(0), secondWith.getReadPointer(0) + 512,
                       secondWithout.getReadPointer(0)));
    REQUIRE(std::equal(secondWith.getReadPointer(1), secondWith.getReadPointer(1) + 512,
                       secondWithout.getReadPointer(1)));
}

TEST_CASE("Full ADSR audition remains a bounded one-shot preview", "[plugin][midi]") {
    OpenHatterProcessor processor;
    const auto setValue = [&processor](const char* id, float value) {
        auto* parameter = processor.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    setValue(openhatter::params::kAmpEnabled, 1.0f);
    setValue(openhatter::params::kAmpAttack, 1.0f);
    setValue(openhatter::params::kAmpDecay, 1.0f);
    setValue(openhatter::params::kAmpSustain, 1.0f);
    setValue(openhatter::params::kAmpRelease, 20000.0f);
    setValue(openhatter::params::kNoiseLevel, 1.0f);
    setValue(openhatter::params::kClickLevel, 0.0f);
    setValue(openhatter::params::kPreLevel, 0.0f);
    setValue(openhatter::params::kReverbMix, 0.0f);
    setValue(openhatter::params::kDistMix, 0.0f);
    setValue(openhatter::params::kCompMix, 0.0f);
    setValue(openhatter::params::kLimiterEnabled, 0.0f);
    setValue(openhatter::params::kRollEnabled, 1.0f);
    processor.prepareToPlay(48000.0, 96000);
    processor.triggerAudition();

    juce::AudioBuffer<float> buffer(2, 96000);
    juce::MidiBuffer noMidi;
    processor.processBlock(buffer, noMidi);

    float initialPeak = 0.0f;
    float latePeak = 0.0f;
    for (int sample = 0; sample < 128; ++sample)
        initialPeak = std::max(initialPeak, std::abs(buffer.getSample(0, sample)));
    for (int sample = 48000; sample < buffer.getNumSamples(); ++sample)
        latePeak = std::max(latePeak, std::abs(buffer.getSample(0, sample)));

    REQUIRE(initialPeak > 0.001f);
    REQUIRE(latePeak < 1.0e-8f);
}

TEST_CASE("Preview plays the C3 base hat before the first MIDI note", "[plugin][midi]") {
    CHECK(juce::MidiMessage::getMidiNoteName(60, true, true, openhatter::params::kMiddleCOctave) == "C3");
    const auto render = [](std::optional<int> note) {
        OpenHatterProcessor processor;
        processor.prepareToPlay(48000.0, 4096);
        juce::AudioBuffer<float> buffer(2, 4096);
        juce::MidiBuffer midi;
        if (note) midi.addEvent(juce::MidiMessage::noteOn(1, *note, 1.0f), 0);
        else processor.triggerAudition();
        processor.processBlock(buffer, midi);
        return std::vector<float>(buffer.getReadPointer(0), buffer.getReadPointer(0) + buffer.getNumSamples());
    };
    const auto preview = render(std::nullopt);
    REQUIRE(std::ranges::any_of(preview, [](float sample) { return std::abs(sample) > 0.001f; }));
    CHECK(preview == render(60));
    CHECK(preview != render(72));
}

TEST_CASE("MIDI note-off queueing adds no audio callback allocations", "[plugin][midi][realtime]") {
    OpenHatterProcessor processor;
    auto* adsr = processor.parameters.getParameter(openhatter::params::kAmpEnabled);
    REQUIRE(adsr != nullptr);
    adsr->setValueNotifyingHost(adsr->convertTo0to1(1.0f));
    processor.prepareToPlay(48000.0, 128);

    juce::AudioBuffer<float> startBuffer(2, 128);
    juce::MidiBuffer noteOn;
    noteOn.addEvent(juce::MidiMessage::noteOn(1, 46, static_cast<juce::uint8>(110)), 0);
    processor.processBlock(startBuffer, noteOn);

    juce::AudioBuffer<float> noteOffBuffer(2, 128);
    juce::AudioBuffer<float> noMidiBuffer(2, 128);
    juce::MidiBuffer noMidi;
    juce::MidiBuffer noteOff;
    noteOff.addEvent(juce::MidiMessage::noteOff(1, 46), 0);

    pluginCallbackAllocations.store(0, std::memory_order_relaxed);
    countPluginCallbackAllocations = true;
    processor.processBlock(noMidiBuffer, noMidi);
    countPluginCallbackAllocations = false;
    const auto noMidiAllocations = pluginCallbackAllocations.load(std::memory_order_relaxed);

    pluginCallbackAllocations.store(0, std::memory_order_relaxed);
    countPluginCallbackAllocations = true;
    processor.processBlock(noteOffBuffer, noteOff);
    countPluginCallbackAllocations = false;
    const auto noteOffAllocations = pluginCallbackAllocations.load(std::memory_order_relaxed);

    REQUIRE(noteOffAllocations == noMidiAllocations);
}

TEST_CASE("OpenHatter exposes independent stereo outputs for the sound layers", "[plugin][outputs]") {
    OpenHatterProcessor processor;
    REQUIRE(processor.getBusCount(false) == 4);
    REQUIRE(processor.getBus(false, 1)->getName() == "Air");
    REQUIRE(processor.getBus(false, 2)->getName() == "Chick");
    REQUIRE(processor.getBus(false, 3)->getName() == "Reverb");
}

TEST_CASE("OpenHatter routes audio to enabled stereo layer buses", "[plugin][outputs]") {
    OpenHatterProcessor processor;
    auto layout = processor.getBusesLayout();
    for (int bus = 1; bus < layout.outputBuses.size(); ++bus)
        layout.outputBuses.set(bus, juce::AudioChannelSet::stereo());
    REQUIRE(processor.setBusesLayout(layout));
    REQUIRE(processor.getTotalNumOutputChannels() == 8);
    processor.prepareToPlay(48000.0, 2048);

    juce::AudioBuffer<float> buffer(processor.getTotalNumOutputChannels(), 2048);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 46, static_cast<juce::uint8>(110)), 0);
    processor.processBlock(buffer, midi);

    for (int busIndex = 1; busIndex < 4; ++busIndex) {
        auto stem = processor.getBusBuffer(buffer, false, busIndex);
        float stemPeak = 0.0f;
        for (int channel = 0; channel < stem.getNumChannels(); ++channel)
            for (int sample = 0; sample < stem.getNumSamples(); ++sample)
                stemPeak = std::max(stemPeak, std::abs(stem.getSample(channel, sample)));
        INFO(processor.getBus(false, busIndex)->getName().toStdString());
        REQUIRE(stemPeak > 0.001f);
    }
}

TEST_CASE("OpenHatter air velocity curve shapes the response independently of the MIDI note velocity", "[plugin][performance]") {
    const auto renderPeak = [](float velocityCurve) {
        OpenHatterProcessor processor;
        const auto setValue = [&processor](const char* id, float value) {
            auto* parameter = processor.parameters.getParameter(id);
            REQUIRE(parameter != nullptr);
            parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        };
        setValue(openhatter::params::kVelocity, velocityCurve);
        setValue(openhatter::params::kNoiseLevel, 1.0f);
        setValue(openhatter::params::kClickLevel, 0.0f);
        setValue(openhatter::params::kPreLevel, 0.0f);
        setValue(openhatter::params::kReverbMix, 0.0f);
        setValue(openhatter::params::kCompMix, 0.0f);
        setValue(openhatter::params::kDistMix, 0.0f);
        setValue(openhatter::params::kLimiterEnabled, 0.0f);
        processor.prepareToPlay(48000.0, 2048);
        juce::AudioBuffer<float> buffer(2, 2048);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(64)), 0);
        processor.processBlock(buffer, midi);
        float peak = 0.0f;
        for (int channel = 0; channel < 2; ++channel)
            for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
                peak = std::max(peak, std::abs(buffer.getSample(channel, sample)));
        return peak;
    };

    const float linearResponse = renderPeak(1.0f);
    const float compressedResponse = renderPeak(2.0f);
    REQUIRE(linearResponse > 0.0f);
    REQUIRE(compressedResponse < linearResponse * 0.8f);
}

TEST_CASE("OpenHatter host-synced roll repeats the last MIDI hit while transport advances", "[plugin][performance]") {
    OpenHatterProcessor processor;
    auto* rollEnabled = processor.parameters.getParameter("roll_enabled");
    REQUIRE(rollEnabled != nullptr);
    rollEnabled->setValueNotifyingHost(rollEnabled->convertTo0to1(1.0f));
    auto* reverbMix = processor.parameters.getParameter(openhatter::params::kReverbMix);
    reverbMix->setValueNotifyingHost(reverbMix->convertTo0to1(0.0f));
    processor.prepareToPlay(48000.0, 512);

    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer firstHit;
    firstHit.addEvent(juce::MidiMessage::noteOn(1, 46, static_cast<juce::uint8>(110)), 0);
    processor.processBlock(buffer, firstHit);
    for (int block = 0; block < 48; ++block) {
        juce::MidiBuffer noEvents;
        processor.processBlock(buffer, noEvents);
    }

    REQUIRE(processor.displayTriggerCount.load() >= 4);
}

TEST_CASE("OpenHatterProcessor provides 56 EDM and trance factory presets", "[plugin]") {
    OpenHatterProcessor processor;
    REQUIRE(processor.getNumPrograms() == openhatter::presets::kFactoryProgramCount);

    for (int i = 0; i < processor.getNumPrograms(); ++i) {
        processor.setCurrentProgram(i);
        REQUIRE(processor.getCurrentProgram() == i);
        REQUIRE(processor.getProgramName(i).isNotEmpty());
    }
}

TEST_CASE("OpenHatter factory presets retain a clear broadband air layer", "[plugin][presets]") {
    OpenHatterProcessor processor;
    for (int i = 0; i < processor.getNumPrograms(); ++i) {
        processor.setCurrentProgram(i);
        INFO(processor.getProgramName(i).toStdString());
        const float level = processor.parameters.getRawParameterValue(openhatter::params::kNoiseLevel)->load();
        REQUIRE(level >= 0.70f);
        REQUIRE(level <= 1.0f);
    }
}

TEST_CASE("OpenHatterProcessor renders audio upon MIDI note-on", "[plugin]") {
    OpenHatterProcessor processor;
    processor.prepareToPlay(48000.0, 512);

    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 66, (juce::uint8)100), 0);

    processor.processBlock(buffer, midi);

    float maxSample = 0.0f;
    for (int ch = 0; ch < 2; ++ch) {
        for (int i = 0; i < 512; ++i) {
            maxSample = std::max(maxSample, std::abs(buffer.getSample(ch, i)));
        }
    }

    REQUIRE(maxSample > 0.0f);
    REQUIRE(processor.displayPeak.load() > 0.0f);
    REQUIRE(processor.displayTriggerCount.load() >= 1);
}

TEST_CASE("OpenHatterProcessor saves and restores state information", "[plugin]") {
    OpenHatterProcessor proc1;
    proc1.setCurrentProgram(12);
    const auto setValue = [&proc1](const char* id, float value) {
        auto* parameter = proc1.parameters.getParameter(id);
        REQUIRE(parameter != nullptr);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    setValue(openhatter::params::kVelocity, 2.4f);
    setValue(openhatter::params::kEchoMix, 0.4f);
    setValue("roll_enabled", 1.0f);
    setValue(openhatter::params::kAmpEnabled, 1.0f);
    setValue(openhatter::params::kAmpRelease, 20000.0f);

    juce::MemoryBlock block;
    proc1.getStateInformation(block);
    REQUIRE(block.getSize() > 0);

    OpenHatterProcessor proc2;
    proc2.setStateInformation(block.getData(), static_cast<int>(block.getSize()));

    const float p1 = proc1.parameters.getRawParameterValue(openhatter::params::kDistDrive)->load();
    const float p2 = proc2.parameters.getRawParameterValue(openhatter::params::kDistDrive)->load();
    REQUIRE(std::abs(p1 - p2) < 0.001f);
    REQUIRE(std::abs(proc2.parameters.getRawParameterValue(openhatter::params::kVelocity)->load() - 2.4f) < 0.02f);
    REQUIRE(std::abs(proc2.parameters.getRawParameterValue(openhatter::params::kEchoMix)->load() - 0.4f) < 0.011f);
    REQUIRE(proc2.parameters.getRawParameterValue("roll_enabled")->load() > 0.5f);
    REQUIRE(proc2.parameters.getRawParameterValue(openhatter::params::kAmpEnabled)->load() > 0.5f);
    REQUIRE(std::abs(proc2.parameters.getRawParameterValue(openhatter::params::kAmpRelease)->load() - 20000.0f) < 0.1f);
}

TEST_CASE("Earlier banks keep their saved sound across a second save", "[plugin][presets]") {
    OpenHatterProcessor processor;
    auto legacy = processor.parameters.copyState();
    legacy.setProperty("preset_catalog_version", 3, nullptr);
    legacy.setProperty("section_lock_1", true, nullptr);
    for (auto child : legacy) {
        if (child.getProperty("id") == openhatter::params::kNoiseDecay)
            child.setProperty("value", 419.0f, nullptr);
        if (child.getProperty("id") == openhatter::params::kAmpEnabled)
            child.setProperty("value", 1.0f, nullptr);
    }
    juce::MemoryBlock bytes;
    juce::AudioProcessor::copyXmlToBinary(*legacy.createXml(), bytes);
    processor.setStateInformation(bytes.getData(), static_cast<int>(bytes.getSize()));
    CHECK(processor.hasLegacySound());
    processor.getStateInformation(bytes);
    OpenHatterProcessor restored;
    restored.setStateInformation(bytes.getData(), static_cast<int>(bytes.getSize()));
    CHECK(restored.hasLegacySound());
    CHECK(std::abs(restored.parameters.getRawParameterValue(openhatter::params::kNoiseDecay)->load() - 419.0f) < .01f);
    CHECK(restored.parameters.getRawParameterValue(openhatter::params::kAmpEnabled)->load() > .5f);
    restored.setCurrentProgram(0);
    CHECK_FALSE(restored.hasLegacySound());
}

TEST_CASE("The cymbal SVG follows playback, seeks, stop and the internal beat", "[plugin][gui][beat]") {
    struct Host : juce::AudioPlayHead {
        PositionInfo position;
        juce::Optional<PositionInfo> getPosition() const override { return position; }
    } host;
    OpenHatterProcessor processor;
    processor.prepareToPlay(48000, 480);
    processor.setPlayHead(&host);
    juce::AudioBuffer<float> audio(2, 480);
    juce::MidiBuffer midi;
    const auto frame = [&](double ppq, double bpm, bool playing, float expected) {
        host.position.setPpqPosition(ppq);
        host.position.setBpm(bpm);
        host.position.setIsPlaying(playing);
        processor.processBlock(audio, midi);
        CHECK(std::abs(processor.displayBeatPhase.load() - expected) < .0001f);
        std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
        return editor->createComponentSnapshot({ 28, 196, 295, 146 });
    };
    const auto raised = frame(-2.52, 120.0, true, .50f);
    const auto closed = frame(14.24, 60.0, true, .25f);
    const auto stopped = frame(14.44, 90.0, false, 0.0f);
    const auto stoppedAfterSeek = frame(-5.72, 150.0, false, 0.0f);
    int changedPixels = 0, stoppedDifference = 0;
    for (int y = 0; y < raised.getHeight(); ++y) {
        for (int x = 0; x < raised.getWidth(); ++x) {
            changedPixels += raised.getPixelAt(x, y) != closed.getPixelAt(x, y);
            stoppedDifference += stopped.getPixelAt(x, y) != stoppedAfterSeek.getPixelAt(x, y);
        }
    }
    CHECK(changedPixels > 700);
    CHECK(stoppedDifference == 0);

    processor.setPlayHead(nullptr);
    OpenHatterProcessor unhosted;
    unhosted.prepareToPlay(48000, 480);
    unhosted.processBlock(audio, midi);
    CHECK(std::abs(unhosted.displayBeatPhase.load() - .023f) < .0001f);
}

TEST_CASE("Native editor browses, previews and edits held and one-shot hats", "[plugin][gui]") {
    OpenHatterProcessor processor;
    processor.prepareToPlay(48000.0, 512);
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(104)), 0);
    processor.processBlock(audio, midi);
    midi.clear();
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto find = [&](auto&& self, juce::Component& parent, const juce::String& name) -> juce::Component* {
        for (auto* child : parent.getChildren()) {
            if (!child->isVisible()) continue;
            if (auto* button = dynamic_cast<juce::TextButton*>(child); button && button->getButtonText() == name) return child;
            if (child->getName() == name || child->getComponentID() == name) return child;
            if (auto* found = self(self, *child, name)) return found;
        }
        return nullptr;
    };
    const auto click = [&](const char* name) {
        auto* target = find(find, *editor, name);
        INFO(name);
        REQUIRE(dynamic_cast<juce::TextButton*>(target) != nullptr);
        const auto pos = target->getLocalBounds().getCentre().toFloat();
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(), pos,
            juce::ModifierKeys::leftButtonModifier, 1, 0, 0, 0, 0, target, target, now, pos, now, 1, false);
        target->mouseDown(event);
        target->mouseUp(event);
    };
    const auto capture = [&](const char* page) {
        std::vector<juce::Rectangle<int>> targets;
        checkVisibleControls(*editor, *editor, targets);
        const auto image = editor->createComponentSnapshot(editor->getLocalBounds());
        REQUIRE(image.isValid());
        if (const auto* directory = std::getenv("OPENHATTER_CAPTURE_DIR")) {
            auto file = juce::File(directory).getChildFile(juce::String("openHatter-") + page + ".png");
            REQUIRE(file.deleteFile());
            auto stream = file.createOutputStream();
            REQUIRE(stream != nullptr);
            REQUIRE(juce::PNGImageFormat{}.writeImageToStream(image, *stream));
        }
    };

    capture("hat");
    auto* presets = dynamic_cast<juce::ComboBox*>(find(find, *editor, "Preset"));
    REQUIRE(presets != nullptr);
    CHECK(presets->getRootMenu()->getNumItems() == 10);
    presets->setSelectedId(openhatter::presets::kFactoryProgramCount, juce::sendNotificationSync);
    CHECK(processor.getCurrentProgram() == openhatter::presets::kFactoryProgramCount - 1);
    click("Next");
    CHECK(processor.getCurrentProgram() == 0);
    click("Next");
    CHECK(processor.getCurrentProgram() == 1);
    click("Previous");
    CHECK(processor.getCurrentProgram() == 0);
    click("Preview hat");
    processor.processBlock(audio, midi);
    CHECK(audio.getMagnitude(0, 512) > .05f);
    CHECK(processor.displayTriggerCount.load() == 2);
    click("Layers");
    CHECK(find(find, *editor, openhatter::params::kNoiseHold) == nullptr);
    click("Advanced controls");
    CHECK(find(find, *editor, openhatter::params::kNoiseHold) != nullptr);
    capture("detail");
    click("Hat");
    click("Hold notes");
    REQUIRE(processor.parameters.getRawParameterValue(openhatter::params::kAmpEnabled)->load() > .5f);
    for (auto [id, value] : { std::pair{ openhatter::params::kAmpAttack, 9.0f },
                              { openhatter::params::kAmpDecay, 160.0f }, { openhatter::params::kAmpSustain, .65f },
                              { openhatter::params::kAmpRelease, 20000.0f } }) {
        auto* slider = dynamic_cast<juce::Slider*>(find(find, *editor, id));
        REQUIRE(slider != nullptr);
        slider->setValue(value, juce::sendNotificationSync);
        CHECK(std::abs(processor.parameters.getRawParameterValue(id)->load() - value) < .01f);
    }
    capture("envelope");
    click("Layers");
    click("Advanced controls");
    capture("held");
    click("Hat");
    click("One-shot");
    CHECK(processor.parameters.getRawParameterValue(openhatter::params::kAmpEnabled)->load() < .5f);
    click("Pattern");
    click("Roll off");
    CHECK(processor.parameters.getRawParameterValue(openhatter::params::kRollEnabled)->load() > .5f);
    capture("performance");
    click("Effects");
    processor.setParamLocked(openhatter::params::kDistDrive, true);
    CHECK(processor.isParamLocked(openhatter::params::kDistDrive));
    capture("effects");
    click("Presets");
    capture("presets");
}

TEST_CASE("The look-and-feel dims disabled buttons, knobs and menus", "[plugin][ui]") {
    openhatter::ui::EdmLookAndFeel lookAndFeel;
    juce::TextButton button("Undo");
    juce::Slider knob(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox);
    juce::ComboBox menu;
    menu.addItem("909 Crisp", 1);
    menu.setSelectedId(1);
    const auto disabledShare = [&](juce::Component& control, juce::Rectangle<int> bounds) {
        control.setLookAndFeel(&lookAndFeel);
        control.setBounds(bounds);
        const float enabled = meanBrightness(control);
        control.setEnabled(false);
        const float disabled = meanBrightness(control);
        control.setLookAndFeel(nullptr);
        return disabled / enabled;
    };
    CHECK(disabledShare(button, { 120, 38 }) < 0.45f);
    CHECK(disabledShare(knob, { 90, 90 }) < 0.45f);
    CHECK(disabledShare(menu, { 160, 38 }) < 0.5f);
}

TEST_CASE("OpenHatter ADSR points drag interactively and update envelope knobs and parameters", "[plugin][gui][adsr]") {
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* envPanel = findOne(*editor, false, [](juce::Component& component) {
        return dynamic_cast<openhatter::ui::EnvelopePanel*>(&component) != nullptr;
    });
    REQUIRE(envPanel->isVisible());

    const auto plot = envPanel->getLocalBounds().reduced(40, 0).withTrimmedTop(96).withTrimmedBottom(154).toFloat();
    const auto getProp = [&](const char* id) {
        auto* p = processor.parameters.getParameter(id);
        REQUIRE(p != nullptr);
        return p->getValue();
    };
    const auto relA = getProp(openhatter::params::kAmpAttack);
    const auto relD = getProp(openhatter::params::kAmpDecay);
    const auto relS = getProp(openhatter::params::kAmpSustain);
    const auto relR = getProp(openhatter::params::kAmpRelease);

    const float attackX = plot.getX() + plot.getWidth() * (.04f + .20f * relA);
    const float releaseX = plot.getRight() - plot.getWidth() * (.08f + .20f * relR);
    const float sustainY = plot.getBottom() - plot.getHeight() * relS;

    const auto dragPoint = [&](juce::Point<float> from, juce::Point<float> to) {
        const auto now = juce::Time::getCurrentTime();
        const auto& mouse = juce::Desktop::getInstance().getMainMouseSource();
        envPanel->mouseDown(juce::MouseEvent(mouse, from, juce::ModifierKeys::leftButtonModifier,
                                             1, 0, 0, 0, 0, envPanel, envPanel, now, from, now, 1, false));
        envPanel->mouseDrag(juce::MouseEvent(mouse, to, juce::ModifierKeys::leftButtonModifier,
                                             1, 0, 0, 0, 0, envPanel, envPanel, now, from, now, 1, false));
        envPanel->mouseUp(juce::MouseEvent(mouse, to, juce::ModifierKeys{},
                                           1, 0, 0, 0, 0, envPanel, envPanel, now, from, now, 1, false));
    };

    dragPoint({ attackX, plot.getY() }, { plot.getX() + plot.getWidth() * .20f, plot.getY() });
    CHECK(getProp(openhatter::params::kAmpAttack) > 0.70f);

    const float newAttackX = plot.getX() + plot.getWidth() * (.04f + .20f * getProp(openhatter::params::kAmpAttack));
    dragPoint({ newAttackX + plot.getWidth() * (.10f + .20f * relD), sustainY },
              { newAttackX + plot.getWidth() * .26f, plot.getBottom() - plot.getHeight() * .35f });
    CHECK(getProp(openhatter::params::kAmpDecay) > 0.70f);
    CHECK(std::abs(getProp(openhatter::params::kAmpSustain) - 0.35f) < 0.05f);

    dragPoint({ releaseX, plot.getBottom() - plot.getHeight() * getProp(openhatter::params::kAmpSustain) },
              { plot.getRight() - plot.getWidth() * .24f, plot.getBottom() - plot.getHeight() * .55f });
    CHECK(getProp(openhatter::params::kAmpRelease) > 0.70f);
    CHECK(std::abs(getProp(openhatter::params::kAmpSustain) - 0.55f) < 0.05f);
}

TEST_CASE("All factory hats speak promptly with rich body and full tails", "[plugin][presets_audio]") {
    int upliftingCount = 0;
    int longHatCount = 0;
    int closedHatCount = 0;
    std::ranges::for_each(std::views::iota(0, openhatter::presets::kFactoryProgramCount), [&](int program) {
        OpenHatterProcessor processor;
        processor.setCurrentProgram(program);
        const auto name = processor.getProgramName(program);
        if (name.startsWith("Uplifting / ")) ++upliftingCount;
        const float noiseDecayMs = processor.parameters.getRawParameterValue(openhatter::params::kNoiseDecay)->load();
        const float noiseAttackMs = processor.parameters.getRawParameterValue(openhatter::params::kNoiseAttack)->load();
        const bool isRiser = noiseAttackMs >= 100.0f;
        if (noiseDecayMs >= 420.0f) ++longHatCount;
        if (noiseDecayMs <= 120.0f) ++closedHatCount;

        processor.prepareToPlay(48000.0, 512);
        juce::AudioBuffer<float> buffer(2, 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 66, static_cast<juce::uint8>(100)), 0);
        const int totalBlocks = std::clamp(static_cast<int>(std::ceil(processor.getTailLengthSeconds() * 48000.0 / 512.0)) + 24,
                                           48, 560);
        const int crestBlock = static_cast<int>(std::lround(noiseAttackMs * 48.0f / 512.0f));
        float peak = 0, attackPeak = 0, tailPeak = 0;
        double activeEnergy = 0;
        std::ranges::for_each(std::views::iota(0, totalBlocks), [&](int block) {
            processor.processBlock(buffer, midi);
            midi.clear();
            std::ranges::for_each(std::views::iota(0, 2), [&](int ch) {
                std::ranges::for_each(std::views::iota(0, 512), [&](int i) {
                    const float value = buffer.getSample(ch, i);
                    REQUIRE(std::isfinite(value));
                    peak = std::max(peak, std::abs(value));
                    if (block == 0) attackPeak = std::max(attackPeak, std::abs(value));
                    if (!isRiser && block < 4) activeEnergy += value * value;
                    if (isRiser && std::abs(block - crestBlock) <= 2) activeEnergy += value * value;
                    if (block >= totalBlocks - 6) tailPeak = std::max(tailPeak, std::abs(value));
                });
            });
        });
        // Loudness of the hit itself. A tight closed hat is quiet if this
        // window is stretched out to 170 ms, so the check stays on the attack
        // (or on the riser crest for one-shot reverse cymbals).
        const double rms = std::sqrt(activeEnergy / (2 * (isRiser ? 5 : 4) * 512));
        INFO(name.toStdString());
        CAPTURE(peak, attackPeak, rms, tailPeak, totalBlocks, noiseAttackMs);
        if (!isRiser) CHECK(attackPeak >= .25f);
        if (isRiser) CHECK(attackPeak < .15f);
        CHECK(peak >= .35f);
        CHECK(peak <= 1.0f);
        CHECK(rms >= .055);
        CHECK(tailPeak < .01f);
    });
    REQUIRE(upliftingCount == 24);
    REQUIRE(longHatCount >= 24);
    REQUIRE(closedHatCount >= 6);
}

TEST_CASE("Factory presets are level-matched, distinct and free of DC or clipping", "[plugin][presets_audio]") {
    struct Fingerprint {
        std::array<double, 6> bands{};
        double length = 0.0;
        float peakDb = -100.0f;
    };
    std::vector<Fingerprint> prints;
    std::vector<std::string> names;
    prints.reserve(openhatter::presets::kFactoryProgramCount);
    std::ranges::for_each(std::views::iota(0, openhatter::presets::kFactoryProgramCount), [&](int program) {
        OpenHatterProcessor processor;
        processor.setCurrentProgram(program);
        processor.prepareToPlay(48000.0, 256);
        juce::AudioBuffer<float> buffer(2, 256);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 66, static_cast<juce::uint8>(100)), 0);
        std::vector<float> mono;
        const float noiseAttackMs = processor.parameters.getRawParameterValue(openhatter::params::kNoiseAttack)->load();
        const bool isRiser = noiseAttackMs >= 100.0f;
        const int blocks = isRiser
            ? std::max(48, static_cast<int>(std::ceil((noiseAttackMs + 180.0f) * 48.0f / 256.0f)))
            : 48;
        mono.reserve(static_cast<size_t>(blocks * 256));
        float peak = 0.0f;
        double sum = 0.0;
        for (int block = 0; block < blocks; ++block) {
            processor.processBlock(buffer, midi);
            midi.clear();
            for (int i = 0; i < 256; ++i) {
                const float left = buffer.getSample(0, i);
                const float right = buffer.getSample(1, i);
                REQUIRE(std::isfinite(left));
                REQUIRE(std::isfinite(right));
                peak = std::max(peak, std::max(std::abs(left), std::abs(right)));
                const float mid = 0.5f * (left + right);
                mono.push_back(mid);
                sum += mid;
            }
        }
        const float peakDb = 20.0f * std::log10(std::max(peak, 1.0e-8f));
        INFO(processor.getProgramName(program).toStdString());
        CHECK(peakDb > -8.0f);
        CHECK(peakDb < -1.2f);
        CHECK(std::abs(sum / static_cast<double>(mono.size())) < 0.0015);

        constexpr int nfft = 1024;
        const int start = isRiser
            ? std::clamp(static_cast<int>(noiseAttackMs * 48.0f) - nfft / 2, 0, static_cast<int>(mono.size()) - nfft)
            : 480;
        std::array<double, 6> bands{};
        for (int k = 1; k < nfft / 2; k += 2) {
            double re = 0.0;
            double im = 0.0;
            for (int n = 0; n < nfft; ++n) {
                const double angle = 2.0 * 3.14159265358979323846 * k * n / nfft;
                const float sample = mono[static_cast<size_t>(start + n)];
                re += sample * std::cos(angle);
                im -= sample * std::sin(angle);
            }
            const double power = re * re + im * im;
            const double hz = k * 48000.0 / nfft;
            const int band = hz < 1000.0 ? 0 : hz < 2500.0 ? 1 : hz < 5000.0 ? 2 : hz < 8000.0 ? 3 : hz < 12000.0 ? 4 : 5;
            bands[static_cast<size_t>(band)] += power;
        }
        const double total = std::accumulate(bands.begin(), bands.end(), 0.0) + 1.0e-12;
        for (double& band : bands) band /= total;
        double envPeak = 0.0;
        for (float sample : mono) envPeak = std::max(envPeak, static_cast<double>(std::abs(sample)));
        int last = 0;
        for (int i = 0; i < static_cast<int>(mono.size()); ++i)
            if (std::abs(mono[static_cast<size_t>(i)]) > envPeak * 0.03) last = i;
        prints.push_back(Fingerprint{ bands, std::log(std::max(0.03, last / 48000.0)), peakDb });
        names.push_back(processor.getProgramName(program).toStdString());
    });

    double worst = -1.0;
    size_t worstA = 0;
    size_t worstB = 1;
    for (size_t i = 0; i < prints.size(); ++i) {
        for (size_t j = i + 1; j < prints.size(); ++j) {
            constexpr double lengthWeight = 0.9;
            double dot = prints[i].length * lengthWeight * prints[j].length * lengthWeight;
            double ni = prints[i].length * lengthWeight * prints[i].length * lengthWeight;
            double nj = prints[j].length * lengthWeight * prints[j].length * lengthWeight;
            for (size_t b = 0; b < 6; ++b) {
                dot += prints[i].bands[b] * prints[j].bands[b];
                ni += prints[i].bands[b] * prints[i].bands[b];
                nj += prints[j].bands[b] * prints[j].bands[b];
            }
            const double similarity = dot / (std::sqrt(ni * nj) + 1.0e-12);
            if (similarity > worst) {
                worst = similarity;
                worstA = i;
                worstB = j;
            }
        }
    }
    // Copies land on 1. Two hats can share a hiss family and still differ in
    // length, stick and shell, so the bar sits just under a duplicate.
    INFO(names[worstA] + " ~ " + names[worstB]);
    CHECK(worst < 0.99995);
}

TEST_CASE("Most factory hats stay noisy instead of ringing like a bell", "[plugin][presets_audio][tone]") {
    // Peakiness is the strongest bin between 900 Hz and 12 kHz divided by the
    // median bin, measured on the tail. A sustaining partial stack scores high.
    // A quiet tail (the hat already finished) is not a bell.
    int ringing = 0;
    int noisy = 0;
    std::ranges::for_each(std::views::iota(0, openhatter::presets::kFactoryProgramCount), [&](int program) {
        OpenHatterProcessor processor;
        processor.setCurrentProgram(program);
        processor.prepareToPlay(48000.0, 256);
        juce::AudioBuffer<float> buffer(2, 256);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 66, static_cast<juce::uint8>(100)), 0);
        std::vector<float> mono;
        mono.reserve(8000);
        for (int block = 0; block < 32; ++block) {
            processor.processBlock(buffer, midi);
            midi.clear();
            for (int i = 0; i < buffer.getNumSamples(); ++i)
                mono.push_back(0.5f * (buffer.getSample(0, i) + buffer.getSample(1, i)));
        }
        const int start = static_cast<int>(48000 * 0.05);
        const int end = static_cast<int>(48000 * 0.16);
        double energy = 0.0;
        for (int i = start; i < end; ++i)
            energy += static_cast<double>(mono[static_cast<size_t>(i)]) * mono[static_cast<size_t>(i)];
        const double rms = std::sqrt(energy / static_cast<double>(end - start));
        const auto name = processor.getProgramName(program).toStdString();
        if (20.0 * std::log10(rms + 1.0e-12) < -42.0) {
            ++noisy;
            return;
        }
        constexpr int nfft = 2048;
        const auto window = [](int n) {
            return 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * n / 2047.0);
        };
        std::vector<double> mag(nfft / 2 + 1, 0.0);
        int frames = 0;
        for (int pos = start; pos + nfft <= end; pos += nfft / 2) {
            for (int k = 0; k <= nfft / 2; ++k) {
                double re = 0.0;
                double im = 0.0;
                for (int n = 0; n < nfft; ++n) {
                    const double angle = 2.0 * 3.14159265358979323846 * k * n / nfft;
                    const double sample = mono[static_cast<size_t>(pos + n)] * window(n);
                    re += sample * std::cos(angle);
                    im -= sample * std::sin(angle);
                }
                mag[static_cast<size_t>(k)] += std::sqrt(re * re + im * im);
            }
            ++frames;
        }
        REQUIRE(frames > 0);
        std::vector<double> band;
        for (int k = 0; k <= nfft / 2; ++k) {
            const double hz = k * 48000.0 / nfft;
            if (hz >= 900.0 && hz <= 12000.0)
                band.push_back(mag[static_cast<size_t>(k)] / frames);
        }
        std::sort(band.begin(), band.end());
        const double median = band[band.size() / 2] + 1.0e-12;
        const double peak = *std::max_element(band.begin(), band.end());
        const double peakiness = peak / median;
        INFO(name + " peakiness " + std::to_string(peakiness));
        if (peakiness >= 14.0) ++ringing;
        else ++noisy;
    });
    // Dedicated Ride Bell presets ring on purpose while >92% of the bank stays noisy.
    CHECK(ringing <= 10);
    CHECK(noisy >= openhatter::presets::kFactoryProgramCount - 10);
}

TEST_CASE("The high shelf reaches down to A6", "[effects][eq]") {
    // At its corner an RBJ shelf has half its gain: +6 dB of a +12 dB boost.
    openhatter::core::ThreeBandEq eq;
    eq.prepare(48000.0);
    const openhatter::core::ThreeBandEqSettings settings{ 80.0f, 0.0f, 1000.0f, 0.0f, 1760.0f, 12.0f };
    double inSum = 0.0;
    double outSum = 0.0;
    std::ranges::for_each(std::views::iota(0, 9600), [&](int i) {
        const float x = 0.1f * std::sin(2.0f * 3.14159265f * 1760.0f * static_cast<float>(i) / 48000.0f);
        float left = x;
        float right = x;
        eq.process(left, right, settings);
        if (i >= 4800) {
            inSum += static_cast<double>(x) * x;
            outSum += static_cast<double>(left) * left;
        }
    });
    CHECK_THAT(10.0 * std::log10(outSum / inSum), WithinAbs(6.0, 0.1));
}

TEST_CASE("OpenHatter exposes 3-band EQ with glide and Output controls on the main page", "[plugin][ui][eq]") {
    openhatter::core::ThreeBandEq eqHigh, eqCut;
    eqHigh.prepare(48000.0);
    eqCut.prepare(48000.0);
    const openhatter::core::ThreeBandEqSettings boost{ 80.0f, 0.0f, 1000.0f, 0.0f, 4000.0f, 12.0f };
    const openhatter::core::ThreeBandEqSettings cut{ 80.0f, 0.0f, 1000.0f, 0.0f, 4000.0f, -12.0f };
    double rmsBoost = 0.0;
    double rmsCut = 0.0;
    std::ranges::for_each(std::views::iota(0, 4800), [&](int i) {
        const float x = 0.25f * std::sin(2.0f * 3.14159265f * 8000.0f * static_cast<float>(i) / 48000.0f);
        float bL = x;
        float bR = x;
        eqHigh.process(bL, bR, boost);
        float cL = x;
        float cR = x;
        eqCut.process(cL, cR, cut);
        if (i >= 2400) {
            rmsBoost += static_cast<double>(bL) * bL;
            rmsCut += static_cast<double>(cL) * cL;
        }
    });
    REQUIRE(10.0 * std::log10(rmsBoost / rmsCut) > 20.0);

    OpenHatterProcessor processor;
    std::ranges::for_each(std::array<const char*, 6>{
        "eq_low_freq", "eq_low_db", "eq_mid_freq", "eq_mid_db", "eq_high_freq", "eq_high_db"},
        [&](const char* id) { REQUIRE(processor.parameters.getParameter(id) != nullptr); });

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* outputPanel = findOne(*editor, false, [](juce::Component& component) {
        return dynamic_cast<openhatter::ui::OutputPanel*>(&component) != nullptr;
    });
    CHECK(outputPanel->isVisible());

    const auto findById = [](auto&& self, juce::Component& parent, const juce::String& id) -> juce::Component* {
        if (parent.getComponentID() == id) return &parent;
        for (auto* child : parent.getChildren()) {
            if (auto* match = self(self, *child, id)) return match;
        }
        return nullptr;
    };
    std::ranges::for_each(std::array<const char*, 8>{
        "eq_low_db", "eq_mid_db", "eq_high_db", "stereo_width",
        "output_gain", "limiter_ceiling", "limiter_release", "limiter_enabled"},
        [&](const char* id) {
            auto* control = findById(findById, *outputPanel, id);
            REQUIRE(control != nullptr);
            CHECK(control->isVisible());
        });

    CHECK(findOne(*editor, false, [](juce::Component& component) {
        return dynamic_cast<juce::ComboBox*>(&component) != nullptr && component.getName() == "Preset";
    })->isVisible());
}

namespace {

void gesture(juce::RangedAudioParameter& parameter, float plain) {
    parameter.beginChangeGesture();
    parameter.setValueNotifyingHost(parameter.convertTo0to1(plain));
    parameter.endChangeGesture();
}

} // namespace

TEST_CASE("Parameter edits undo and redo as grouped gestures", "[plugin][undo]") {
    OpenHatterProcessor processor;
    auto* gain = processor.parameters.getParameter(openhatter::params::kOutputGain);
    auto* decay = processor.parameters.getParameter(openhatter::params::kNoiseDecay);
    REQUIRE(gain != nullptr);
    REQUIRE(decay != nullptr);
    const float gain0 = processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load();
    const float decay0 = processor.parameters.getRawParameterValue(openhatter::params::kNoiseDecay)->load();

    gain->beginChangeGesture();
    decay->beginChangeGesture();
    gain->setValueNotifyingHost(gain->convertTo0to1(4.0f));
    decay->setValueNotifyingHost(decay->convertTo0to1(400.0f));
    decay->endChangeGesture();
    gain->endChangeGesture();

    gesture(*gain, -6.0f);
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() + 6.0f) < 0.05f);

    processor.undo();
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() - 4.0f) < 0.05f);
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kNoiseDecay)->load() - 400.0f) < 0.5f);
    processor.undo();
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() - gain0) < 0.05f);
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kNoiseDecay)->load() - decay0) < 0.5f);
    processor.redo();
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() - 4.0f) < 0.05f);
    CHECK(processor.canRedo());
}

TEST_CASE("Editor shortcuts and buttons undo parameter changes", "[plugin][undo][gui]") {
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* gain = processor.parameters.getParameter(openhatter::params::kOutputGain);
    REQUIRE(gain != nullptr);
    const float original = processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load();
    gesture(*gain, 5.0f);
    REQUIRE(editor->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 'z')));
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() - original) < 0.05f);
    REQUIRE(editor->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 'z')));
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() - 5.0f) < 0.05f);

    auto* undo = findButton(*editor, "Undo");
    REQUIRE(undo != nullptr);
    click(*undo);
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() - original) < 0.05f);
}

TEST_CASE("A/B compare restores full sound and parameter locks", "[plugin][ab]") {
    OpenHatterProcessor processor;
    auto* gain = processor.parameters.getParameter(openhatter::params::kOutputGain);
    REQUIRE(gain != nullptr);
    gain->setValueNotifyingHost(gain->convertTo0to1(3.5f));
    processor.setParamLocked(openhatter::params::kAmpAttack, true);
    processor.copyAbSlot(0, 1);
    gain->setValueNotifyingHost(gain->convertTo0to1(-8.0f));
    processor.setParamLocked(openhatter::params::kAmpAttack, false);
    processor.selectAbSlot(1);
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() - 3.5f) < 0.05f);
    CHECK(processor.isParamLocked(openhatter::params::kAmpAttack));
    processor.selectAbSlot(0);
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load() + 8.0f) < 0.05f);
    CHECK_FALSE(processor.isParamLocked(openhatter::params::kAmpAttack));
}

TEST_CASE("Each A/B slot keeps its own undo history", "[plugin][undo][ab]") {
    OpenHatterProcessor processor;
    auto* gain = processor.parameters.getParameter(openhatter::params::kOutputGain);
    REQUIRE(gain != nullptr);
    const auto gainNow = [&] { return processor.parameters.getRawParameterValue(openhatter::params::kOutputGain)->load(); };
    const float start = gainNow();

    gesture(*gain, 3.0f);
    processor.selectAbSlot(1);
    CHECK_FALSE(processor.canUndo());
    gesture(*gain, -6.0f);
    REQUIRE(processor.canUndo());
    processor.undo();
    CHECK(std::abs(gainNow() - start) < 0.05f);
    CHECK_FALSE(processor.canUndo());
    CHECK(processor.canRedo());

    processor.selectAbSlot(0);
    CHECK(std::abs(gainNow() - 3.0f) < 0.05f);
    REQUIRE(processor.canUndo());
    CHECK_FALSE(processor.canRedo());
    processor.undo();
    CHECK(std::abs(gainNow() - start) < 0.05f);

    processor.copyAbSlot(0, 1);
    processor.selectAbSlot(1);
    CHECK_FALSE(processor.canUndo());
    CHECK_FALSE(processor.canRedo());

    juce::MemoryBlock session;
    processor.getStateInformation(session);
    OpenHatterProcessor restored;
    restored.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    REQUIRE(restored.abSlot() == 1);
    gesture(*restored.parameters.getParameter(openhatter::params::kOutputGain), 2.0f);
    restored.selectAbSlot(0);
    CHECK_FALSE(restored.canUndo());
    restored.selectAbSlot(1);
    CHECK(restored.canUndo());
}

TEST_CASE("Drag export uses the locked hit and otherwise renders a fresh WAV", "[plugin][wav]") {
    OpenHatterProcessor processor;
    processor.prepareToPlay(48000.0, 512);
    auto fresh = processor.exportHatWav();
    REQUIRE(fresh.getSize() > 44);
    CHECK(std::memcmp(fresh.getData(), "RIFF", 4) == 0);
    CHECK_FALSE(processor.isHatLockedIn());

    auto* decay = processor.parameters.getParameter(openhatter::params::kNoiseDecay);
    auto* lock = processor.parameters.getParameter(openhatter::params::kLockIn);
    REQUIRE(decay != nullptr);
    REQUIRE(lock != nullptr);
    const auto fingerprint = [](const juce::MemoryBlock& block) {
        uint32_t hash = 2166136261u;
        const auto* bytes = static_cast<const uint8_t*>(block.getData());
        for (size_t i = 0; i < block.getSize(); ++i)
            hash = (hash ^ bytes[i]) * 16777619u;
        return std::pair<size_t, uint32_t>{ block.getSize(), hash };
    };
    decay->setValueNotifyingHost(decay->convertTo0to1(80.0f));
    auto shorter = processor.exportHatWav();
    CHECK(shorter.getSize() > 44);
    CHECK(fingerprint(shorter) != fingerprint(fresh));

    lock->setValueNotifyingHost(1.0f);
    auto locked = processor.exportHatWav();
    CHECK(processor.isHatLockedIn());
    decay->setValueNotifyingHost(decay->convertTo0to1(900.0f));
    auto stillLocked = processor.exportHatWav();
    CHECK(fingerprint(stillLocked) == fingerprint(locked));

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenHatterProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(restored.isHatLockedIn());
    CHECK(fingerprint(restored.exportHatWav()) == fingerprint(locked));

    lock->setValueNotifyingHost(0.0f);
    auto unlocked = processor.exportHatWav();
    CHECK_FALSE(processor.isHatLockedIn());
    CHECK(unlocked.getSize() > 44);
    CHECK(fingerprint(unlocked) != fingerprint(locked));
}

TEST_CASE("The Output strip meters peaks after Output gain in signal order", "[plugin][ui][meter]") {
    namespace ids = openhatter::params;
    OpenHatterProcessor processor;
    processor.prepareToPlay(48000.0, 512);
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 66, static_cast<juce::uint8>(127)), 0);
    processor.processBlock(audio, midi);
    const float loudest = std::max(audio.getMagnitude(0, 0, 512), audio.getMagnitude(1, 0, 512));
    REQUIRE(loudest > 0.01f);
    auto* gain = processor.parameters.getParameter(ids::kOutputGain);
    gain->setValueNotifyingHost(gain->convertTo0to1(-36.0f));
    midi.clear();
    processor.processBlock(audio, midi);
    CHECK(std::abs(processor.displayPeak.exchange(0.0f) - loudest) < 1.0e-6f);
    CHECK(processor.displayPeak.load() < 1.0e-9f);

    std::atomic<float> source{ 0.0f };
    openhatter::ui::PeakMeter meter(source);
    meter.pushPeak(1.2f, 1000.0);
    CHECK(meter.isClipped());
    CHECK(std::abs(meter.heldDb() - 1.584f) < 0.01f);
    meter.pushPeak(0.1f, 1900.0);
    CHECK(std::abs(meter.heldDb() - 1.584f) < 0.01f);
    meter.pushPeak(0.1f, 2100.0);
    CHECK(std::abs(meter.heldDb() + 20.0f) < 0.01f);
    click(meter);
    CHECK_FALSE(meter.isClipped());

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto leftEdge = [&](auto matches) {
        auto* found = findOne(*editor, true, matches);
        return editor->getLocalArea(found, found->getLocalBounds()).getX();
    };
    const auto byId = [&](const char* id) {
        return leftEdge([id](juce::Component& component) { return component.getComponentID() == id; });
    };
    const std::array order{ byId(ids::kStereoWidth), byId(ids::kEqLowDb), byId(ids::kEqMidDb), byId(ids::kEqHighDb),
                            byId(ids::kLimiterEnabled), byId(ids::kLimiterCeiling), byId(ids::kLimiterRelease),
                            byId(ids::kOutputGain),
                            leftEdge([](juce::Component& component) {
                                return dynamic_cast<openhatter::ui::PeakMeter*>(&component) != nullptr;
                            }) };
    CHECK(std::ranges::is_sorted(order, std::less_equal<>()));
    auto* ceiling = findOne(*editor, true, [](juce::Component& component) {
        return component.getComponentID() == ids::kLimiterCeiling;
    });
    CHECK(ceiling->getName() == "Limiter ceiling");
}

TEST_CASE("Every control has a tooltip and a spoken title, and knobs take keyboard focus", "[plugin][ui][a11y]") {
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto controls = findAll(*editor, false, [](juce::Component& component) {
        return dynamic_cast<juce::Slider*>(&component) != nullptr || dynamic_cast<juce::ComboBox*>(&component) != nullptr
            || dynamic_cast<juce::Button*>(&component) != nullptr;
    });
    REQUIRE(controls.size() == 89);
    std::ranges::for_each(controls, [](juce::Component* control) {
        INFO(control->getName() << " " << control->getComponentID());
        // JUCE speaks a button's text when the button has no title.
        auto* button = dynamic_cast<juce::Button*>(control);
        CHECK((control->getTitle().isNotEmpty() || (button != nullptr && button->getButtonText().isNotEmpty())));
        auto* tooltip = dynamic_cast<juce::SettableTooltipClient*>(control);
        REQUIRE(tooltip != nullptr);
        CHECK(tooltip->getTooltip().isNotEmpty());
        CHECK((dynamic_cast<juce::Slider*>(control) == nullptr || control->getWantsKeyboardFocus()));
    });
    std::vector<juce::String> sliderTitles;
    std::ranges::transform(findAll(*editor, false, [](juce::Component& component) {
        return dynamic_cast<juce::Slider*>(&component) != nullptr;
    }), std::back_inserter(sliderTitles), [](juce::Component* slider) { return slider->getTitle(); });
    std::ranges::sort(sliderTitles);
    CHECK(std::ranges::adjacent_find(sliderTitles) == sliderTitles.end());
    auto* copy = findButton(*editor, "A to B");
    REQUIRE(copy != nullptr);
    CHECK(copy->getTitle() == "Copy A to B");
}

TEST_CASE("The EQ frequency ring takes keyboard focus and speaks its frequency", "[plugin][ui][a11y]") {
    namespace ids = openhatter::params;
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto slider = [&](const char* id) {
        return dynamic_cast<juce::Slider*>(findOne(*editor, false, [&](juce::Component& component) {
            return dynamic_cast<juce::Slider*>(&component) != nullptr && component.getComponentID() == id;
        }));
    };
    auto* ring = slider(ids::kEqLowFreq);
    CHECK(ring->getTitle() == "Low EQ frequency");
    CHECK(ring->getWantsKeyboardFocus());
    CHECK(ring->getTextFromValue(ring->getValue()) == "F#2");

    const auto frequency = [&] { return processor.parameters.getRawParameterValue(ids::kEqLowFreq)->load(); };
    const float start = frequency();
    CHECK(ring->keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
    const float semitone = frequency() - start;
    CHECK(semitone > 0.0f);
    CHECK(processor.canUndo());
    CHECK(ring->keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    CHECK(std::abs(frequency() - start) < 0.05f);
    CHECK(ring->keyPressed(juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::shiftModifier, 0)));
    CHECK(frequency() > start + semitone * 2.0f);

    slider(ids::kEqLowDb)->setValue(3.0, juce::sendNotificationSync);
    CHECK(std::abs(processor.parameters.getRawParameterValue(ids::kEqLowDb)->load() - 3.0f) < 0.01f);
    CHECK(findAll(*editor, false, [](juce::Component& component) {
        auto* label = dynamic_cast<juce::Label*>(&component);
        return label != nullptr && label->getText() == "+3.0 dB";
    }).size() == 1);
}

TEST_CASE("Tabs and Escape close the preset browser", "[plugin][ui][browser]") {
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto shown = [&](auto isType) { return !findAll(*editor, true, isType).empty(); };
    const auto isBrowser = [](juce::Component& component) {
        return dynamic_cast<suite::PresetBrowser*>(&component) != nullptr;
    };
    const auto isEffects = [](juce::Component& component) {
        return dynamic_cast<openhatter::ui::EffectsPanel*>(&component) != nullptr;
    };
    auto* presets = findButton(*editor, "Presets");
    REQUIRE(presets != nullptr);

    click(*presets);
    REQUIRE(shown(isBrowser));
    click(*findButton(*editor, "Effects"));
    CHECK_FALSE(shown(isBrowser));
    CHECK(shown(isEffects));
    CHECK_FALSE(presets->getToggleState());

    click(*presets);
    REQUIRE(shown(isBrowser));
    CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    CHECK_FALSE(shown(isBrowser));
    CHECK(shown(isEffects));

    click(*presets);
    auto* search = dynamic_cast<juce::TextEditor*>(findOne(*editor, true, [](juce::Component& component) {
        return dynamic_cast<juce::TextEditor*>(&component) != nullptr && component.getName() == "Preset search";
    }));
    REQUIRE(search->onEscapeKey != nullptr);
    search->onEscapeKey();
    CHECK_FALSE(shown(isBrowser));
}

TEST_CASE("The header names the loaded preset and marks edits per slot and session", "[plugin][presets][name]") {
    namespace ids = openhatter::params;
    OpenHatterProcessor processor;
    auto* decay = processor.parameters.getParameter(ids::kNoiseDecay);
    const auto edit = [&](float ms) { decay->setValueNotifyingHost(decay->convertTo0to1(ms)); };
    const auto factory = processor.getProgramName(3);
    processor.setCurrentProgram(3);
    CHECK(processor.presetDisplayName() == factory);
    edit(300.0f);
    CHECK(processor.presetDisplayName() == factory + " *");

    processor.loadUserPreset(processor.currentPresetTree(), "Room Hat");
    CHECK(processor.presetDisplayName() == "Room Hat");
    edit(500.0f);
    CHECK(processor.presetDisplayName() == "Room Hat *");
    processor.setLoadedPreset("Room Hat 2");
    CHECK(processor.presetDisplayName() == "Room Hat 2");

    edit(600.0f);
    processor.copyAbSlot(0, 1);
    processor.setCurrentProgram(5);
    processor.selectAbSlot(1);
    CHECK(processor.presetDisplayName() == "Room Hat 2 *");
    processor.selectAbSlot(0);
    CHECK(processor.presetDisplayName() == processor.getProgramName(5));

    edit(700.0f);
    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenHatterProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(restored.presetDisplayName() == processor.getProgramName(5) + " *");

    std::unique_ptr<juce::AudioProcessorEditor> editor(restored.createEditor());
    auto* box = dynamic_cast<juce::ComboBox*>(findOne(*editor, true, [](juce::Component& component) {
        return dynamic_cast<juce::ComboBox*>(&component) != nullptr && component.getName() == "Preset";
    }));
    CHECK(box->getText() == processor.getProgramName(5) + " *");
}

TEST_CASE("The editor opens at its design size and resizes without a fixed aspect", "[plugin][ui][resize]") {
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* constrainer = editor->getConstrainer();
    REQUIRE(constrainer != nullptr);
    CHECK(std::abs(constrainer->getFixedAspectRatio()) < 1.0e-9);
    CHECK(constrainer->getMinimumWidth() == 900);
    CHECK(constrainer->getMinimumHeight() == 700);
    CHECK(constrainer->getMaximumWidth() == 1600);
    CHECK(constrainer->getMaximumHeight() == 1280);
    CHECK(editor->getWidth() == 1080);
    CHECK(editor->getHeight() == 960);

    auto* preview = findButton(*editor, "Preview hat");
    REQUIRE(preview != nullptr);
    editor->setSize(1400, 900);
    const auto placed = editor->getLocalArea(preview, preview->getLocalBounds());
    CHECK(editor->getLocalBounds().contains(placed));
    CHECK(processor.editorSize() == juce::Point<int>(1400, 900));

    OpenHatterProcessor freeAspect;
    freeAspect.setEditorSize(1480, 1120);
    CHECK(freeAspect.editorSize() == juce::Point<int>(1480, 1120));
    juce::MemoryBlock session;
    freeAspect.getStateInformation(session);
    OpenHatterProcessor restored;
    restored.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    CHECK(restored.editorSize() == juce::Point<int>(1480, 1120));
}

TEST_CASE("User presets load through parameter locks and the editor size is part of the session", "[plugin][presets][resize]") {
    OpenHatterProcessor processor;
    processor.setParamLocked(openhatter::params::kNoiseDecay, true);
    auto* decay = processor.parameters.getParameter(openhatter::params::kNoiseDecay);
    REQUIRE(decay != nullptr);
    decay->setValueNotifyingHost(decay->convertTo0to1(180.0f));
    auto tree = processor.currentPresetTree();
    decay->setValueNotifyingHost(decay->convertTo0to1(900.0f));
    processor.loadUserPreset(tree, "Saved Hat");
    CHECK(processor.activeUserPreset() == "Saved Hat");
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kNoiseDecay)->load() - 900.0f) < 0.5f);

    processor.setParamLocked(openhatter::params::kNoiseDecay, false);
    processor.loadUserPreset(tree, "Saved Hat");
    CHECK(std::abs(processor.parameters.getRawParameterValue(openhatter::params::kNoiseDecay)->load() - 180.0f) < 0.5f);

    processor.setEditorSize(1400, 980);
    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenHatterProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(restored.editorSize() == juce::Point<int>(1400, 980));
    CHECK(restored.activeUserPreset() == "Saved Hat");

    std::unique_ptr<juce::AudioProcessorEditor> editor(restored.createEditor());
    CHECK(editor->getWidth() == 1400);
    CHECK(editor->getHeight() == 980);
    CHECK(editor->isResizable());

    editor->setSize(OpenHatterProcessor::kEditorMinWidth, OpenHatterProcessor::kEditorMinHeight);
    std::vector<juce::Rectangle<int>> compact;
    checkVisibleControls(*editor, *editor, compact);
    editor->setSize(1600, 1200);
    std::vector<juce::Rectangle<int>> wide;
    checkVisibleControls(*editor, *editor, wide);

    auto* presets = findButton(*editor, "Presets");
    REQUIRE(presets != nullptr);
    click(*presets);
    std::vector<juce::Rectangle<int>> browser;
    checkVisibleControls(*editor, *editor, browser);
    auto* search = [&]() -> juce::TextEditor* {
        const auto walk = [&](auto&& self, juce::Component& parent) -> juce::TextEditor* {
            for (auto* child : parent.getChildren()) {
                if (!child->isVisible()) continue;
                if (auto* field = dynamic_cast<juce::TextEditor*>(child); field && field->getName() == "Preset search")
                    return field;
                if (auto* nested = self(self, *child)) return nested;
            }
            return nullptr;
        };
        return walk(walk, *editor);
    }();
    REQUIRE(search != nullptr);
    suite::PresetBrowser* presetBrowser = nullptr;
    const auto findBrowser = [&](auto&& self, juce::Component& parent) -> void {
        if (presetBrowser != nullptr) return;
        if (auto* candidate = dynamic_cast<suite::PresetBrowser*>(&parent)) presetBrowser = candidate;
        for (auto* child : parent.getChildren())
            if (child->isVisible()) self(self, *child);
    };
    findBrowser(findBrowser, *editor);
    REQUIRE(presetBrowser != nullptr);
    search->setText("Euphoria", false);
    presetBrowser->refresh();
    CHECK(presetBrowser->rowCount() >= 1);
    CHECK(presetBrowser->rowCount() < restored.getNumPrograms());
}

TEST_CASE("Every RangedAudioParameter can be locked, persists across state restore, and survives preset loads",
          "[plugin][presets][param_lock]") {
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* hatEditor = dynamic_cast<OpenHatterEditor*>(editor.get());
    REQUIRE(hatEditor != nullptr);

    // Capture a distinct user preset from program 2 before mutating and locking parameters.
    OpenHatterProcessor presetSource;
    presetSource.setCurrentProgram(2);
    const auto userPresetTree = presetSource.currentPresetTree();

    std::vector<std::pair<juce::String, float>> lockedValues;
    for (auto* rawParam : processor.getParameters()) {
        auto* param = dynamic_cast<juce::RangedAudioParameter*>(rawParam);
        REQUIRE(param != nullptr);
        const auto id = param->getParameterID();
        INFO("Parameter: " << id);
        CHECK(hatEditor->canLockParameterInUi(id));
        CHECK_FALSE(processor.isParamLocked(id));

        const float current = param->getValue();
        const float target = current < 0.5f ? 0.85f : 0.15f;
        param->setValueNotifyingHost(param->convertTo0to1(param->convertFrom0to1(target)));
        const float actual = param->getValue();

        processor.setParamLocked(id, true);
        CHECK(processor.isParamLocked(id));
        lockedValues.emplace_back(id, actual);
    }
    REQUIRE(lockedValues.size() == static_cast<size_t>(processor.getParameters().size()));

    // Verify unified right/alt-click menu has "Lock Param" with check state + MIDI Learn + MIDI Unlearn + MIDI CC + Value.
    auto* firstParam = dynamic_cast<juce::RangedAudioParameter*>(processor.getParameters().getFirst());
    REQUIRE(firstParam != nullptr);
    processor.midiCc.assignCc(firstParam->getParameterID(), 127);
    const auto lockedMenu = hatEditor->buildLockMenuForParam(firstParam->getParameterID());
    CHECK(lockedMenu.getNumItems() == 5);
    juce::PopupMenu::MenuItemIterator it(lockedMenu);
    REQUIRE(it.next());
    CHECK(it.getItem().text == "Lock Param");
    CHECK(it.getItem().isTicked);
    REQUIRE(it.next());
    CHECK(it.getItem().text == "MIDI Learn");
    REQUIRE(it.next());
    CHECK(it.getItem().text == "MIDI Unlearn (CC 127)");
    REQUIRE(it.next());
    CHECK(it.getItem().text == "MIDI CC");
    REQUIRE(it.getItem().subMenu);
    CHECK(it.getItem().subMenu->getNumItems() == 130);
    juce::PopupMenu::MenuItemIterator cc(*it.getItem().subMenu);
    bool highestChecked = false;
    while (cc.next()) {
        if (cc.getItem().text == "CC 127") highestChecked = cc.getItem().isTicked;
    }
    CHECK(highestChecked);
    REQUIRE(it.next());
    CHECK(it.getItem().text == "Value");
    REQUIRE(it.getItem().subMenu);
    CHECK(it.getItem().subMenu->getNumItems() > 0);

    // Verify MIDI Learn captures CC 0-119 through processBlock while ignoring CC 120-127.
    processor.prepareToPlay(48000.0, 128);
    juce::AudioBuffer<float> learnAudio(2, 128);
    processor.midiCc.startLearn(firstParam->getParameterID());
    CHECK(processor.midiCc.isLearning(firstParam->getParameterID()));
    juce::MidiBuffer stopMidi;
    stopMidi.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 0);
    processor.processBlock(learnAudio, stopMidi);
    CHECK(processor.midiCc.isLearning(firstParam->getParameterID()));
    juce::MidiBuffer learnMidi;
    learnMidi.addEvent(juce::MidiMessage::controllerEvent(1, 74, 127), 0);
    processor.processBlock(learnAudio, learnMidi);
    CHECK_FALSE(processor.midiCc.isLearning());
    CHECK(processor.midiCc.assignment(firstParam->getParameterID()) == 74);
    CHECK(processor.midiCc.flushHostNotification());
    processor.midiCc.assignCc(firstParam->getParameterID(), 127);

    // Verify all locks survive getStateInformation / setStateInformation.
    juce::MemoryBlock state;
    processor.getStateInformation(state);
    OpenHatterProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));

    for (const auto& [id, expected] : lockedValues) {
        INFO("Restored parameter: " << id);
        CHECK(restored.isParamLocked(id));
        auto* param = restored.parameters.getParameter(id);
        REQUIRE(param != nullptr);
        CHECK(std::abs(param->getValue() - expected) < 1e-4f);
    }

    // Verify all locked parameters are preserved across factory and user preset loads.
    restored.setCurrentProgram(1);
    for (const auto& [id, expected] : lockedValues) {
        INFO("After setCurrentProgram(1): " << id);
        auto* param = restored.parameters.getParameter(id);
        REQUIRE(param != nullptr);
        CHECK(std::abs(param->getValue() - expected) < 1e-4f);
    }

    restored.loadUserPreset(userPresetTree, "Locked Test");
    for (const auto& [id, expected] : lockedValues) {
        INFO("After loadUserPreset: " << id);
        auto* param = restored.parameters.getParameter(id);
        REQUIRE(param != nullptr);
        CHECK(std::abs(param->getValue() - expected) < 1e-4f);
    }

    restored.unlockAllLocks();
    CHECK_FALSE(restored.hasAnyLock());
    for (const auto& [id, _] : lockedValues)
        CHECK_FALSE(restored.isParamLocked(id));
}

TEST_CASE("EQ bands snap to chromatic notes across two octaves", "[plugin][eq][notes]") {
    namespace params = openhatter::params;
    OpenHatterProcessor processor;

    auto checkBand = [&](const char* id, int minMidi, int maxMidi, const char* lowName, const char* midName,
                         const char* highName, const char* parsedName) {
        auto* param = processor.parameters.getParameter(id);
        REQUIRE(param != nullptr);
        REQUIRE(maxMidi - minMidi == 24);
        REQUIRE(param->getText(0.0f, 16) == lowName);
        REQUIRE(param->getText(0.5f, 16) == midName);
        REQUIRE(param->getText(1.0f, 16) == highName);

        const float parsedNorm = param->getValueForText(parsedName);
        REQUIRE(param->getText(parsedNorm, 16) == parsedName);
        const float hz = param->convertFrom0to1(parsedNorm);
        const float snapped = param->getNormalisableRange().snapToLegalValue(hz * 1.01f);
        REQUIRE_THAT(snapped, WithinAbs(hz, 0.01f));
    };

    checkBand(params::kEqLowFreq, params::kEqLowMinMidi, params::kEqLowMaxMidi, "A0", "A1", "A2", "G#1");
    checkBand(params::kEqMidFreq, params::kEqMidMinMidi, params::kEqMidMaxMidi, "A3", "A4", "A5", "G#4");
    checkBand(params::kEqHighFreq, params::kEqHighMinMidi, params::kEqHighMaxMidi, "A6", "A7", "A8", "G#7");
    const auto noteMenu = suite::eq::noteMenu(params::kEqLowMinMidi, params::kEqLowMaxMidi, 28, 1);
    CHECK(noteMenu.getNumItems() == params::kEqLowMaxMidi - params::kEqLowMinMidi + 1);
    CHECK(suite::eq::midiFromNoteItem(8, 1, params::kEqLowMinMidi, params::kEqLowMaxMidi) == 28);
    CHECK_FALSE(suite::eq::midiFromNoteItem(0, 1, params::kEqLowMinMidi, params::kEqLowMaxMidi).has_value());
}

TEST_CASE("EQ note entry keeps the octave when an accidental crosses it", "[plugin][eq][notes]") {
    CHECK(suite::eq::parseNoteMidi("Cb2") == 35);
    CHECK(suite::eq::parseNoteMidi("B#1") == 36);
    CHECK(suite::eq::parseNoteMidi("C#2") == 37);
}

TEST_CASE("OpenHatter restores and renders MIDI CC output gain at the event sample", "[plugin][midi-cc]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenHatterProcessor reference, mapped;
    constexpr int blockSize = 4096;
    constexpr int offset = 512;
    for (auto* processor : { &reference, &mapped }) {
        processor->setRateAndBufferSizeDetails(48000.0, blockSize);
        processor->prepareToPlay(48000.0, blockSize);
    }

    juce::MemoryBlock state;
    reference.getStateInformation(state);
    const auto legacyState = state;
    auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    REQUIRE(xml != nullptr);
    auto* mappings = xml->createNewChildElement("MidiCcMappings");
    auto* binding = mappings->createNewChildElement("Mapping");
    binding->setAttribute("id", "output_gain");
    binding->setAttribute("cc", 0);
    juce::AudioProcessor::copyXmlToBinary(*xml, state);
    mapped.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    const auto* hostGain = mapped.parameters.getRawParameterValue("output_gain");
    REQUIRE(hostGain != nullptr);
    const float hostValue = hostGain->load();

    juce::AudioBuffer<float> expected(2, blockSize), actual(2, blockSize);
    juce::MidiBuffer notes, controls;
    notes.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    controls = notes;
    controls.addEvent(juce::MidiMessage::controllerEvent(9, 0, 0), offset);
    reference.processBlock(expected, notes);
    mapped.processBlock(actual, controls);
    REQUIRE(expected.getMagnitude(0, offset) > 0.0f);
    REQUIRE(expected.getMagnitude(offset, blockSize - offset) > 0.0f);
    CHECK_THAT(actual.getMagnitude(0, offset), WithinAbs(expected.getMagnitude(0, offset), 1.0e-6f));
    // The gain ramps for 5 ms (240 samples) after the event.
    constexpr int ramp = 240;
    CHECK(actual.getMagnitude(offset + ramp, blockSize - offset - ramp)
          < expected.getMagnitude(offset + ramp, blockSize - offset - ramp) * 0.05f);
    CHECK_THAT(hostGain->load(), WithinAbs(hostValue, 1.0e-6f));

    mapped.getStateInformation(state);
    xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    REQUIRE(xml != nullptr);
    const auto* savedMappings = xml->getChildByName("MidiCcMappings");
    REQUIRE(savedMappings != nullptr);
    const auto* savedBinding = savedMappings->getChildByName("Mapping");
    REQUIRE(savedBinding != nullptr);
    CHECK(savedBinding->getStringAttribute("id") == "output_gain");
    CHECK(savedBinding->getIntAttribute("cc", -1) == 0);

    auto* gainParameter = mapped.parameters.getParameter("output_gain");
    REQUIRE(gainParameter != nullptr);
    gainParameter->setValueNotifyingHost(gainParameter->convertTo0to1(-6.0f));
    CHECK_THAT(mapped.midiCc.valueFor("output_gain"), WithinAbs(-6.0f, 1.0e-6f));

    juce::MidiBuffer fixedVolume;
    fixedVolume.addEvent(juce::MidiMessage::controllerEvent(1, 7, 0), 0);
    mapped.processBlock(actual, fixedVolume);
    CHECK(actual.getMagnitude(0, blockSize) < 1.0e-6f);

    mapped.setStateInformation(legacyState.getData(), static_cast<int>(legacyState.getSize()));
    CHECK(mapped.midiCc.assignment("output_gain") == -1);

    mapped.midiCc.assignCc("output_gain", 7);
    fixedVolume.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    mapped.processBlock(actual, fixedVolume);
    CHECK(actual.getMagnitude(0, blockSize) > 1.0e-6f);
}

TEST_CASE("OpenHatter saves the MIDI Lock In assignment without the live capture", "[plugin][midi-cc]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenHatterProcessor processor, restored;
    const auto* lock = openhatter::params::kLockIn;
    processor.midiCc.assignCc(lock, 20);
    REQUIRE(processor.midiCc.applyCc(20, 127));
    processor.serviceLockIn();
    REQUIRE(processor.displayLockedIn.load());

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(restored.midiCc.assignment(lock) == 20);
    CHECK_FALSE(restored.displayLockedIn.load());
}

TEST_CASE("OpenHatter context click keeps the current MIDI value", "[plugin][midi-cc]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* slider = findOne(*editor, true, [](juce::Component& child) {
        return child.getComponentID() == openhatter::params::kOutputGain
            && dynamic_cast<juce::Slider*>(&child) != nullptr;
    });
    REQUIRE(slider != nullptr);
    processor.midiCc.assignCc(openhatter::params::kOutputGain, 9);
    REQUIRE(processor.midiCc.applyCc(9, 0));

    const auto pos = slider->getLocalBounds().getCentre().toFloat();
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent rightClick(juce::Desktop::getInstance().getMainMouseSource(), pos,
        juce::ModifierKeys::rightButtonModifier, 1, 0, 0, 0, 0, slider, slider, now, pos, now, 1, false);
    slider->mouseDown(rightClick);
    slider->mouseUp(rightClick);
    CHECK_THAT(processor.midiCc.valueFor(openhatter::params::kOutputGain), WithinAbs(-36.0f, 1.0e-6f));

    using openhatter::ui::DualEqKnob;
    const char* frequency = openhatter::params::kEqLowFreq;
    auto* eq = dynamic_cast<DualEqKnob*>(findOne(*editor, false, [frequency](juce::Component& child) {
        auto* knob = dynamic_cast<DualEqKnob*>(&child);
        return knob != nullptr && knob->freqId() == frequency;
    }));
    REQUIRE(eq != nullptr);
    eq->setSize(200, 120);
    auto* parameter = processor.parameters.getParameter(frequency);
    REQUIRE(parameter != nullptr);
    REQUIRE(parameter->getDefaultValue() > 0.0f);
    parameter->setValueNotifyingHost(0.0f);
    const juce::Point<float> ring(68.0f, 69.0f);
    const juce::MouseEvent rightDoubleClick(juce::Desktop::getInstance().getMainMouseSource(), ring,
        juce::ModifierKeys::rightButtonModifier, 1, 0, 0, 0, 0, eq, eq, now, ring, now, 2, false);
    eq->mouseDoubleClick(rightDoubleClick);
    CHECK_THAT(parameter->getValue(), WithinAbs(0.0f, 1.0e-6f));
}

TEST_CASE("Expanded hat presets preserve old automation ranges and recall their program", "[plugin][presets][expansion]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenHatterProcessor source;
    REQUIRE(source.getNumPrograms() == openhatter::presets::kFactoryProgramCount);
    REQUIRE(source.parameters.getParameter(openhatter::params::kPreset)->getNumSteps() == 56);
    REQUIRE(source.parameters.getParameter(openhatter::params::kNoiseType)->getNumSteps() == 8);
    source.setCurrentProgram(120);
    REQUIRE(source.getCurrentProgram() == 120);
    const auto name = source.getProgramName(120);
    juce::MemoryBlock state;
    source.getStateInformation(state);
    OpenHatterProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    REQUIRE(restored.getCurrentProgram() == 120);
    REQUIRE(restored.presetDisplayName() == name);
}

TEST_CASE("Old hat sessions reset new selectors even after loading the expanded bank", "[plugin][presets][expansion]") {
    OpenHatterProcessor processor;
    auto old = processor.parameters.copyState();
    old.setProperty("preset_catalog_version", 7, nullptr);
    old.removeChild(old.getChildWithProperty("id", openhatter::params::kExtraAirType), nullptr);
    old.removeChild(old.getChildWithProperty("id", openhatter::params::kPresetBank), nullptr);
    processor.setCurrentProgram(60);
    REQUIRE(processor.parameters.getRawParameterValue(openhatter::params::kExtraAirType)->load() > 0.0f);
    juce::MemoryBlock bytes;
    juce::AudioProcessor::copyXmlToBinary(*old.createXml(), bytes);
    processor.setStateInformation(bytes.getData(), static_cast<int>(bytes.getSize()));
    CHECK(processor.getCurrentProgram() == 0);
    CHECK_THAT(processor.parameters.getRawParameterValue(openhatter::params::kExtraAirType)->load(), WithinAbs(0.0f, 1.0e-6f));
    CHECK_THAT(processor.parameters.getRawParameterValue(openhatter::params::kPresetBank)->load(), WithinAbs(0.0f, 1.0e-6f));
}

TEST_CASE("MIDI action triggers preview at its controller sample and survives a session", "[plugin][midi][actions]") {
    OpenHatterProcessor source;
    source.midiCc.assignActionCc("preview", 35);
    source.prepareToPlay(48000.0, 512);
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 35, 127), 128);
    source.processBlock(audio, midi);
    CHECK_THAT(audio.getMagnitude(0, 0, 128), WithinAbs(0.0f, 1.0e-6f));
    CHECK(audio.getMagnitude(0, 128, 384) > 0.01f);
    juce::MemoryBlock state;
    source.getStateInformation(state);
    OpenHatterProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(restored.midiCc.actionAssignment("preview") == 35);
}

TEST_CASE("MIDI action buttons fire once per press with the editor closed", "[plugin][midi][actions]") {
    OpenHatterProcessor processor;
    processor.midiCc.assignActionCc("next", 37);
    processor.prepareToPlay(48000.0, 128);
    juce::AudioBuffer<float> audio(2, 128);
    const auto send = [&](int cc, int value) {
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::controllerEvent(1, cc, value), 0);
        processor.processBlock(audio, midi);
        processor.dispatchMidiActions();
    };
    send(37, 127);
    CHECK(processor.getCurrentProgram() == 1);
    send(37, 127);
    CHECK(processor.getCurrentProgram() == 1);
    send(37, 0);
    send(37, 127);
    CHECK(processor.getCurrentProgram() == 2);
}

TEST_CASE("Every editor button has a MIDI-controllable parameter or action", "[plugin][midi][actions][ui]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto buttons = findAll(*editor, false, [](juce::Component& component) {
        return dynamic_cast<juce::TextButton*>(&component) != nullptr;
    });
    REQUIRE(buttons.size() > 20);
    for (auto* button : buttons) {
        const auto action = button->getProperties().getWithDefault("midiActionId", "").toString();
        const auto lockParam = button->getProperties().getWithDefault("lockParamId", "").toString();
        const auto id = button->getComponentID();
        INFO(button->getName() << " action=" << action << " parameter=" << id);
        const bool assignable = (action.isNotEmpty() && processor.midiCc.hasAction(action))
            || (lockParam.isNotEmpty() && processor.parameters.getParameter(lockParam) != nullptr)
            || (id.isNotEmpty() && processor.parameters.getParameter(id) != nullptr);
        CHECK(assignable);
    }
}

TEST_CASE("preset_bank MIDI mapping and host automation stay consistent and respect locks", "[plugin][midi][actions][expansion]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenHatterProcessor processor;
    processor.midiCc.assignCc(openhatter::params::kPresetBank, 20);
    processor.prepareToPlay(48000.0, 128);
    juce::AudioBuffer<float> audio(2, 128);

    // MIDI CC switches preset_bank to 1 -> loads program 56.
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 20, 127), 0);
    processor.processBlock(audio, midi);
    processor.dispatchMidiActions();
    CHECK(processor.getCurrentProgram() == 56);
    CHECK_THAT(processor.parameters.getRawParameterValue(openhatter::params::kPresetBank)->load(), WithinAbs(1.0f, 1.0e-6f));

    // Host automation of preset_bank back to 0 loads program 0.
    auto* bankParam = processor.parameters.getParameter(openhatter::params::kPresetBank);
    REQUIRE(bankParam != nullptr);
    bankParam->setValueNotifyingHost(0.0f);
    processor.dispatchMidiActions();
    CHECK(processor.getCurrentProgram() == 0);

    // Host automation of preset + preset_bank loads program 61 (bank 1, slot 5).
    auto* presetParam = processor.parameters.getParameter(openhatter::params::kPreset);
    REQUIRE(presetParam != nullptr);
    presetParam->setValueNotifyingHost(presetParam->convertTo0to1(5.0f));
    bankParam->setValueNotifyingHost(1.0f);
    processor.dispatchMidiActions();
    CHECK(processor.getCurrentProgram() == 61);

    // Locking preset_bank prevents MIDI/host preset switching from changing program.
    processor.setParamLocked(openhatter::params::kPresetBank, true);
    juce::MidiBuffer backToZero;
    backToZero.addEvent(juce::MidiMessage::controllerEvent(1, 20, 0), 0);
    processor.processBlock(audio, backToZero);
    processor.dispatchMidiActions();
    CHECK(processor.getCurrentProgram() == 61);
}

TEST_CASE("Old user presets, A/B, undo, and right-clicks behave cleanly with expanded air and actions", "[plugin][midi][actions][expansion]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenHatterProcessor processor;
    processor.setCurrentProgram(60);
    REQUIRE(processor.parameters.getRawParameterValue(openhatter::params::kExtraAirType)->load() > 0.5f);

    // Old user preset tree without extra_air_type must reset extra_air_type to Off (0).
    auto oldUserPreset = processor.currentPresetTree();
    oldUserPreset.removeChild(oldUserPreset.getChildWithProperty("id", openhatter::params::kExtraAirType), nullptr);
    processor.loadUserPreset(oldUserPreset, "Legacy User");
    CHECK_THAT(processor.parameters.getRawParameterValue(openhatter::params::kExtraAirType)->load(), WithinAbs(0.0f, 1.0e-6f));
    CHECK(processor.activeUserPreset() == "Legacy User");

    // Undo restores program 60 and its extra_air_type without clobbering MIDI CC assignments.
    processor.midiCc.assignActionCc("undo", 40);
    processor.midiCc.assignActionCc("save", 41);
    processor.undo();
    CHECK(processor.getCurrentProgram() == 60);
    CHECK(processor.parameters.getRawParameterValue(openhatter::params::kExtraAirType)->load() > 0.5f);
    CHECK(processor.midiCc.actionAssignment("undo") == 40);

    // A/B switching preserves bank, extra_air_type, and MIDI CC mappings.
    processor.selectAbSlot(1);
    processor.setCurrentProgram(93);
    CHECK(processor.getCurrentProgram() == 93);
    processor.selectAbSlot(0);
    CHECK(processor.getCurrentProgram() == 60);
    CHECK(processor.midiCc.actionAssignment("undo") == 40);

    // Disabled / hidden browser buttons do not fire via performMidiAction; right-clicking PeakMeter keeps clip latched.
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* hatEditor = dynamic_cast<OpenHatterEditor*>(editor.get());
    REQUIRE(hatEditor != nullptr);
    CHECK(hatEditor->performMidiAction("save")); // Browser closed: safely ignored.
    processor.redo();
    CHECK_FALSE(processor.canRedo());
    CHECK(hatEditor->performMidiAction("redo")); // Disabled button: safely does nothing.
    CHECK(processor.getCurrentProgram() == 60);

    auto* meter = dynamic_cast<openhatter::ui::PeakMeter*>(findOne(*editor, false, [](juce::Component& c) {
        return dynamic_cast<openhatter::ui::PeakMeter*>(&c) != nullptr;
    }));
    REQUIRE(meter != nullptr);
    meter->pushPeak(1.5f, 100.0);
    REQUIRE(meter->isClipped());
    const auto pos = meter->getLocalBounds().getCentre().toFloat();
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent rightClick(juce::Desktop::getInstance().getMainMouseSource(), pos,
        juce::ModifierKeys::rightButtonModifier, 1, 0, 0, 0, 0, meter, meter, now, pos, now, 1, false);
    meter->mouseDown(rightClick);
    CHECK(meter->isClipped());
}

TEST_CASE("All pages and views pass layout bounds checks at min, default, and max sizes", "[plugin][ui][layout]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    const auto findBtn = [&](const char* name) -> juce::TextButton* {
        auto* comp = findOne(*editor, false, [&](juce::Component& c) {
            auto* b = dynamic_cast<juce::TextButton*>(&c);
            return b != nullptr && (b->getButtonText() == name || b->getName() == name);
        });
        return dynamic_cast<juce::TextButton*>(comp);
    };
    const auto click = [&](const char* name) {
        auto* b = findBtn(name);
        INFO(name);
        REQUIRE(b != nullptr);
        juce::Component* target = b;
        const auto pos = target->getLocalBounds().getCentre().toFloat();
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent ev(juce::Desktop::getInstance().getMainMouseSource(), pos,
            juce::ModifierKeys::leftButtonModifier, 1, 0, 0, 0, 0, target, target, now, pos, now, 1, false);
        target->mouseDown(ev);
        target->mouseUp(ev);
    };
    const std::array<std::pair<int, int>, 3> sizes{{
        { OpenHatterProcessor::kEditorMinWidth, OpenHatterProcessor::kEditorMinHeight },
        { OpenHatterProcessor::kEditorWidth, OpenHatterProcessor::kEditorHeight },
        { OpenHatterProcessor::kEditorMaxWidth, OpenHatterProcessor::kEditorMaxHeight }
    }};
    for (const auto& [w, h] : sizes) {
        editor->setSize(w, h);
        for (const bool advanced : { false, true }) {
            auto* detail = findBtn("Advanced controls");
            REQUIRE(detail != nullptr);
            if (detail->getToggleState() != advanced) click("Advanced controls");
            for (const char* tab : { "Hat", "Layers", "Pattern", "Effects" }) {
                click(tab);
                INFO("size=" << w << "x" << h << " advanced=" << advanced << " tab=" << tab);
                std::vector<juce::Rectangle<int>> targets;
                checkVisibleControls(*editor, *editor, targets);
                if (const auto* dir = std::getenv("OPENHATTER_LAYOUT_CAPTURE_DIR")) {
                    const auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f);
                    REQUIRE(image.isValid());
                    auto file = juce::File(dir).getChildFile(
                        juce::String(tab) + "-" + (advanced ? "adv" : "ess") + "-" + juce::String(w) + "x" + juce::String(h) + ".png");
                    file.deleteFile();
                    if (auto stream = file.createOutputStream())
                        juce::PNGImageFormat{}.writeImageToStream(image, *stream);
                }
            }
        }
        click("Presets");
        INFO("size=" << w << "x" << h << " presets");
        std::vector<juce::Rectangle<int>> browserTargets;
        checkVisibleControls(*editor, *editor, browserTargets);
        if (const auto* dir = std::getenv("OPENHATTER_LAYOUT_CAPTURE_DIR")) {
            const auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f);
            REQUIRE(image.isValid());
            auto file = juce::File(dir).getChildFile(juce::String("Presets-") + juce::String(w) + "x" + juce::String(h) + ".png");
            file.deleteFile();
            if (auto stream = file.createOutputStream())
                juce::PNGImageFormat{}.writeImageToStream(image, *stream);
        }
        click("Presets");
        if (const auto* dir = std::getenv("OPENHATTER_LAYOUT_CAPTURE_DIR")) {
            click("Library");
            const auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 2.0f);
            REQUIRE(image.isValid());
            auto file = juce::File(dir).getChildFile(juce::String("Library-") + juce::String(w) + "x" + juce::String(h) + ".png");
            file.deleteFile();
            if (auto stream = file.createOutputStream())
                juce::PNGImageFormat{}.writeImageToStream(image, *stream);
            click("Library");
        }
    }
}

TEST_CASE("Restored toggles report exactly on or off", "[plugin][state]") {
    OpenHatterProcessor processor;
    std::vector<juce::AudioProcessorParameter*> toggles;
    for (auto* parameter : processor.getParameters())
        if (dynamic_cast<juce::AudioParameterBool*>(parameter) != nullptr) toggles.push_back(parameter);
    REQUIRE_FALSE(toggles.empty());
    for (auto* toggle : toggles) toggle->setValueNotifyingHost(1.0f);
    juce::MemoryBlock saved;
    processor.getStateInformation(saved);
    for (auto* toggle : toggles) toggle->setValueNotifyingHost(0.6f);
    processor.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    for (auto* toggle : toggles) CHECK(toggle->getValue() == 1.0f);
}

TEST_CASE("Extended Settings hides buttons that have no callback", "[suite][settings]") {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto visibleButtons = [](const ::suite::ExtendedSettingsDialog::Callbacks& callbacks) {
        ::suite::ExtendedSettingsDialog dialog({}, nullptr, nullptr, {}, callbacks);
        juce::StringArray texts;
        const auto visit = [&texts](auto&& self, juce::Component& parent) -> void {
            for (auto* child : parent.getChildren()) {
                if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr && button->isVisible())
                    texts.add(button->getButtonText());
                self(self, *child);
            }
        };
        for (auto* child : dialog.getChildren())
            if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(child))
                for (int index = 0; index < tabs->getNumTabs(); ++index) visit(visit, *tabs->getTabContentComponent(index));
        return texts;
    };
    const auto none = visibleButtons({});
    for (const char* text : { "Load Scala (.scl)...", "Load Keyboard Map (.kbm)...", "Load AnaMark (.tun)...",
                              "Reset to 12-TET", "Save CC Profile", "Load CC Profile" }) {
        CAPTURE(text);
        CHECK_FALSE(none.contains(text));
    }
    ::suite::ExtendedSettingsDialog::Callbacks callbacks;
    callbacks.onResetTuning = [] {};
    callbacks.onLoadCcProfile = [](const juce::File&) {};
    const auto some = visibleButtons(callbacks);
    CHECK(some.contains("Reset to 12-TET"));
    CHECK(some.contains("Load CC Profile"));
}

TEST_CASE("The Guide tab names only file types the editor accepts", "[suite][settings]") {
    juce::ScopedJuceInitialiser_GUI gui;
    ::suite::ExtendedSettingsDialog dialog({}, nullptr, nullptr, {}, {});
    juce::String guide;
    for (auto* child : dialog.getChildren())
        if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(child))
            for (auto* text : tabs->getTabContentComponent(tabs->getNumTabs() - 1)->getChildren())
                if (auto* box = dynamic_cast<juce::TextEditor*>(text)) guide = box->getText();
    REQUIRE(guide.contains("Drag & Drop"));
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* target = dynamic_cast<juce::FileDragAndDropTarget*>(editor.get());
    REQUIRE(target != nullptr);
    juce::StringArray words;
    words.addTokens(guide, " ,\n", "");
    int types = 0;
    for (const auto& word : words) {
        if (!word.startsWithChar('.') || word.length() < 2) continue;
        CAPTURE(word);
        CHECK(target->isInterestedInFileDrag({ "/tmp/sound" + word }));
        ++types;
    }
    CHECK(types >= 3);
}

TEST_CASE("The reported tail covers the echo at the slowest tempo", "[plugin][tail]") {
    struct Host : juce::AudioPlayHead {
        PositionInfo position;
        juce::Optional<PositionInfo> getPosition() const override { return position; }
    } host;
    host.position.setBpm(40.0);
    OpenHatterProcessor processor;
    processor.parameters.getParameter(openhatter::params::kEchoMix)->setValueNotifyingHost(1.0f);
    processor.setRateAndBufferSizeDetails(48000, 4800);
    processor.prepareToPlay(48000, 4800);
    processor.setPlayHead(&host);
    juce::AudioBuffer<float> audio(2, 4800);
    juce::MidiBuffer midi;
    // One block first, so that the plugin knows the host tempo.
    processor.processBlock(audio, midi);
    const double tail = processor.getTailLengthSeconds();
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    float loudest = 0.0f;
    float afterTail = 0.0f;
    for (int block = 0; block < static_cast<int>((tail + 1.0) * 10.0); ++block) {
        processor.processBlock(audio, midi);
        midi.clear();
        loudest = std::max(loudest, audio.getMagnitude(0, 4800));
        if (block >= static_cast<int>(std::ceil(tail * 10.0))) afterTail = std::max(afterTail, audio.getMagnitude(0, 4800));
    }
    processor.setPlayHead(nullptr);
    CAPTURE(tail);
    REQUIRE(loudest > 0.05f);
    CHECK(afterTail < 0.001f);
}

TEST_CASE("Program 0 keeps its level and tone at every sample rate", "[plugin][rate]") {
    constexpr std::array<std::pair<int, double>, 3> notes{ { { 36, 0.0 }, { 60, 0.4 }, { 84, 0.8 } } };
    const auto render = [&notes](double rate) {
        OpenHatterProcessor processor;
        processor.setCurrentProgram(0);
        processor.prepareToPlay(rate, 512);
        const int total = static_cast<int>(rate * 1.2);
        std::vector<float> left;
        for (int done = 0; done < total; done += 512) {
            const int count = std::min(512, total - done);
            juce::AudioBuffer<float> block(2, count);
            block.clear();
            juce::MidiBuffer midi;
            for (const auto& [note, seconds] : notes) {
                const int offset = static_cast<int>(rate * seconds) - done;
                if (offset >= 0 && offset < count)
                    midi.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(100)), offset);
            }
            processor.processBlock(block, midi);
            left.insert(left.end(), block.getReadPointer(0), block.getReadPointer(0) + count);
        }
        return left;
    };
    // The full level, and the level above 6 kHz for the tone.
    const auto levelsDb = [](const std::vector<float>& audio, double rate) {
        juce::IIRFilter highpass;
        highpass.setCoefficients(juce::IIRCoefficients::makeHighPass(rate, 6000.0));
        double all = 0.0;
        double high = 0.0;
        for (const float sample : audio) {
            const float upper = highpass.processSingleSampleRaw(sample);
            all += sample * sample;
            high += upper * upper;
        }
        const auto count = static_cast<double>(audio.size());
        return std::pair{ 10.0 * std::log10(all / count), 10.0 * std::log10(high / count) };
    };
    const auto [referenceDb, referenceHighDb] = levelsDb(render(48000.0), 48000.0);
    for (const double rate : { 44100.0, 96000.0, 192000.0 }) {
        const auto [levelDb, highDb] = levelsDb(render(rate), rate);
        INFO("rate " << rate << ": " << levelDb << " dB, " << highDb << " dB above 6 kHz; at 48 kHz "
             << referenceDb << " dB and " << referenceHighDb << " dB");
        CHECK(std::abs(levelDb - referenceDb) < 0.3);
        CHECK(std::abs(highDb - referenceHighDb) < 0.3);
    }
}

TEST_CASE("Extended Settings shows only the settings openHatter reads", "[suite][settings]") {
    juce::ScopedJuceInitialiser_GUI gui;
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* bar = findOne(*editor, true, [](juce::Component& c) { return dynamic_cast<::suite::SuiteBar*>(&c) != nullptr; });
    dynamic_cast<::suite::SuiteBar*>(bar)->onSettings();
    auto* dialog = findOne(*editor, true, [](juce::Component& c) {
        return dynamic_cast<::suite::ExtendedSettingsDialog*>(&c) != nullptr;
    });
    juce::StringArray shown;
    for (auto* child : dialog->getChildren())
        if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(child)) {
            shown.addArray(tabs->getTabNames());
            for (int tab = 0; tab < tabs->getNumTabs(); ++tab)
                for (auto* control : tabs->getTabContentComponent(tab)->getChildren()) {
                    if (!control->isVisible()) continue;
                    if (auto* button = dynamic_cast<juce::Button*>(control)) shown.add(button->getButtonText());
                    if (auto* label = dynamic_cast<juce::Label*>(control)) shown.add(label->getText());
                }
        }
    REQUIRE(shown.contains("Velocity Curve:"));
    REQUIRE(shown.contains("Show Docked Bottom Hover Parameter Bar"));
    for (const char* unread : {
             "Zero-Latency Mode (0-sample lookahead)",
             "Realtime Quality:",
             "Offline Render Quality:",
             "HW Safety Buffer:",
             "Turbo MIDI (vs Authentic 31.25 kbps UART)",
             "CPU Multicore Processing",
             "OpenGL UI Acceleration (restart editor)",
             "Aftertouch Curve:",
             "Enable MPE (Per-Note Bend / Slide CC74 / Pressure)",
             "Assignable Macros (1-8):",
             "Master A4 (Hz):",
             "Fine Tune (cents):",
             "Polyphony Limit (0=Def):",
             "Vintage Drift:",
             "Voice Steal Priority:",
             "Mono Note Priority:",
             "Stereo Voice Spread:",
             "Authentic Hardware DAC Character",
             "Enable Mouse Scroll-Wheel on Knobs",
             "Show Tooltips",
             "Show On-Screen Keyboard",
             "Post-FX" }) {
        CAPTURE(unread);
        CHECK_FALSE(shown.contains(unread));
    }
}

TEST_CASE("All four tabs in Essential and Advanced mode fit without label truncation across min, default, and max bounds",
          "[plugin][ui][layout]") {
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor != nullptr);

    for (const auto [w, h] : std::array<std::pair<int, int>, 3>{ { { 900, 700 }, { 1080, 960 }, { 1600, 1280 } } }) {
        editor->setSize(w, h);
        for (const bool advanced : { false, true }) {
            auto* advBtn = findButton(*editor, "Advanced controls");
            REQUIRE(advBtn != nullptr);
            if (advBtn->getToggleState() != advanced)
                click(*advBtn);
            for (const char* tabName : { "Hat", "Layers", "Pattern", "Effects" }) {
                CAPTURE(w, h, advanced, tabName);
                auto* tab = findButton(*editor, tabName);
                REQUIRE(tab != nullptr);
                click(*tab);
                std::vector<juce::Rectangle<int>> targets;
                checkVisibleControls(*editor, *editor, targets);
                if (juce::String(tabName) == "Hat" && w == 900) {
                    const auto knobLabels = findAll(*editor, true, [](juce::Component& c) {
                        auto* lbl = dynamic_cast<juce::Label*>(&c);
                        return lbl != nullptr && dynamic_cast<openhatter::ui::Knob*>(c.getParentComponent()) != nullptr;
                    });
                    for (auto* comp : knobLabels) {
                        auto* lbl = dynamic_cast<juce::Label*>(comp);
                        const auto area = lbl->getBorderSize().subtractedFrom(lbl->getLocalBounds());
                        INFO(lbl->getText() << " width=" << area.getWidth());
                        CHECK(juce::GlyphArrangement::getStringWidth(lbl->getFont(), lbl->getText())
                              <= static_cast<float>(area.getWidth()) + 1.0f);
                    }
                }
            }
        }
    }
}

TEST_CASE("Value submenu includes direct entry actions and 0.0 dB while Alt-drag on Drag WAV never exports",
          "[plugin][ui][menus][drag]") {
    OpenHatterProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto* hatEditor = dynamic_cast<OpenHatterEditor*>(editor.get());
    REQUIRE(hatEditor != nullptr);

    const auto menu = hatEditor->buildLockMenuForParam(openhatter::params::kOutputGain);
    CHECK(menu.getNumItems() == 4);
    juce::PopupMenu::MenuItemIterator top(menu);
    const juce::PopupMenu* valueSub = nullptr;
    bool hasMidiLearn = false;
    while (top.next()) {
        if (top.getItem().text == "MIDI Learn")
            hasMidiLearn = true;
        if (top.getItem().text == "Value")
            valueSub = top.getItem().subMenu.get();
    }
    CHECK(hasMidiLearn);
    REQUIRE(valueSub != nullptr);
    juce::StringArray valueTexts;
    juce::PopupMenu::MenuItemIterator sub(*valueSub);
    while (sub.next())
        valueTexts.add(sub.getItem().text);
    CHECK(valueTexts.contains("Default"));
    CHECK(valueTexts.contains("Enter Value..."));
    CHECK(valueTexts.contains("Copy"));
    CHECK(valueTexts.contains("Paste"));
    CHECK(valueTexts.contains("0.0 dB"));

    int exported = 0;
    suite::WavDragButton dragBtn([&] {
        ++exported;
        return juce::File();
    });
    dragBtn.setBounds(0, 0, 96, 36);
    const auto now = juce::Time::getCurrentTime();
    const auto altMods = juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier;
    const juce::MouseEvent down(juce::Desktop::getInstance().getMainMouseSource(), { 10.0f, 10.0f }, altMods,
                                1, 0, 0, 0, 0, &dragBtn, &dragBtn, now, { 10.0f, 10.0f }, now, 1, false);
    const juce::MouseEvent drag(juce::Desktop::getInstance().getMainMouseSource(), { 32.0f, 10.0f }, altMods,
                                1, 0, 0, 0, 0, &dragBtn, &dragBtn, now, { 10.0f, 10.0f }, now, 1, false);
    dragBtn.mouseDown(down);
    dragBtn.mouseDrag(drag);
    dragBtn.mouseUp(drag);
    CHECK(exported == 0);
}

TEST_CASE("Every parameter round-trips formatted text, parses plain zero, and ignores Cmd+Z during active text edits",
          "[plugin][parameters][keyboard]") {
    OpenHatterProcessor processor;
    const std::array<float, 5> stops{ 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
    std::ranges::for_each(processor.getParameters(), [&](juce::AudioProcessorParameter* rawParam) {
        auto* param = dynamic_cast<juce::RangedAudioParameter*>(rawParam);
        REQUIRE(param != nullptr);
        CAPTURE(param->getParameterID());
        const auto defText = param->getText(param->getDefaultValue(), 64);
        CHECK(param->getText(param->getValueForText(defText), 64) == defText);
        std::ranges::for_each(stops, [&](float stop) {
            const auto text = param->getText(stop, 64);
            CAPTURE(stop, text);
            CHECK(param->getText(param->getValueForText(text), 64) == text);
        });
    });

    const auto textAfterParse = [&](const char* id, const juce::String& input) {
        auto* param = processor.parameters.getParameter(id);
        REQUIRE(param != nullptr);
        return param->getText(param->getValueForText(input), 64);
    };
    CHECK(textAfterParse(openhatter::params::kOutputGain, "0") == "0.0 dB");
    CHECK(textAfterParse(openhatter::params::kOutputGain, "-6") == "-6.0 dB");
    CHECK(textAfterParse(openhatter::params::kEqLowDb, "0") == "0.0 dB");
    CHECK(textAfterParse(openhatter::params::kLimiterCeiling, "0") == "0.0 dB");
    CHECK(textAfterParse(openhatter::params::kNoiseLevel, "50%") == "50%");
    CHECK(textAfterParse(openhatter::params::kNoiseCurve, "0") == "0%");
    CHECK(textAfterParse(openhatter::params::kNoiseHPF, "100 Hz") == "100 Hz");
    CHECK(textAfterParse(openhatter::params::kNoiseLPF, "1.5 kHz") == "1.50 kHz");
    CHECK(textAfterParse(openhatter::params::kReverbGate, "Off") == "Off");
    CHECK(textAfterParse(openhatter::params::kReverbGate, "0") == "Off");
    CHECK(textAfterParse(openhatter::params::kEqLowFreq, "Cb2") == "B1");
    CHECK(textAfterParse(openhatter::params::kEqLowFreq, "100 Hz") == "G2");

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor != nullptr);
    auto* gain = processor.parameters.getParameter(openhatter::params::kOutputGain);
    REQUIRE(gain != nullptr);
    const auto initialText = gain->getText(gain->getValue(), 64);
    gain->beginChangeGesture();
    gain->setValueNotifyingHost(gain->convertTo0to1(-7.5f));
    gain->endChangeGesture();

    juce::Label inlineEdit;
    inlineEdit.setEditable(true);
    inlineEdit.setBounds(0, 0, 40, 20);
    editor->addAndMakeVisible(inlineEdit);
    inlineEdit.showEditor();
    REQUIRE(inlineEdit.isBeingEdited());
    CHECK_FALSE(editor->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 'z')));
    CHECK(gain->getText(gain->getValue(), 64) == "-7.5 dB");

    inlineEdit.hideEditor(true);
    CHECK(editor->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 'z')));
    CHECK(gain->getText(gain->getValue(), 64) == initialText);

    gain->setValueNotifyingHost(gain->getDefaultValue());
    const float defaultGainDb = gain->convertFrom0to1(gain->getDefaultValue());
    processor.midiCc.assignCc(openhatter::params::kOutputGain, 21);
    REQUIRE(processor.midiCc.applyCc(21, 127));
    REQUIRE(processor.midiCc.overrideFor(openhatter::params::kOutputGain).has_value());
    REQUIRE(processor.midiCc.resetParamToDefault(openhatter::params::kOutputGain));
    CHECK_FALSE(processor.midiCc.overrideFor(openhatter::params::kOutputGain).has_value());
    CHECK(juce::approximatelyEqual(processor.midiCc.valueFor(openhatter::params::kOutputGain), defaultGainDb));

    juce::Slider* gainSlider = nullptr;
    const auto findGainSlider = [&](const auto& self, juce::Component& parent) -> void {
        if (gainSlider != nullptr) return;
        std::ranges::for_each(parent.getChildren(), [&](juce::Component* child) {
            if (gainSlider != nullptr) return;
            if (auto* s = dynamic_cast<juce::Slider*>(child);
                s != nullptr && s->getComponentID() == openhatter::params::kOutputGain) {
                gainSlider = s;
                return;
            }
            self(self, *child);
        });
    };
    findGainSlider(findGainSlider, *editor);
    REQUIRE(gainSlider != nullptr);
    REQUIRE(processor.midiCc.applyCc(21, 127));
    refreshMidiCcControl(*gainSlider, openhatter::params::kOutputGain, processor.parameters, processor.midiCc);
    REQUIRE(processor.midiCc.overrideFor(openhatter::params::kOutputGain).has_value());
    gainSlider->setValue(static_cast<double>(defaultGainDb), juce::sendNotificationSync);
    CHECK_FALSE(processor.midiCc.overrideFor(openhatter::params::kOutputGain).has_value());
}

TEST_CASE("Expanded cymbal and shaker air models, air tone/grain controls, and 5-second crash tails work allocation-free",
          "[plugin][dsp][cymbals][realtime]") {
    namespace ids = openhatter::params;
    OpenHatterProcessor processor;

    auto* extraAir = dynamic_cast<juce::AudioParameterChoice*>(processor.parameters.getParameter(ids::kExtraAirType));
    REQUIRE(extraAir != nullptr);
    REQUIRE(extraAir->choices == juce::StringArray{
        "Off", "Pulse Stack", "Digital Metal", "Crash Splash", "Ride Bell", "Tambourine", "Cabasa"
    });

    auto* airDecay = processor.parameters.getParameter(ids::kNoiseDecay);
    auto* airColor = processor.parameters.getParameter(ids::kHissColor);
    auto* airDensity = processor.parameters.getParameter(ids::kHissDensity);
    auto* airGrain = processor.parameters.getParameter(ids::kShakerGrain);
    REQUIRE(airDecay != nullptr);
    REQUIRE(airColor != nullptr);
    REQUIRE(airDensity != nullptr);
    REQUIRE(airGrain != nullptr);

    CHECK_THAT(airDecay->convertFrom0to1(1.0f), WithinAbs(5000.0f, 0.01f));
    CHECK(airDecay->getText(1.0f, 32) == "5.00 s");
    CHECK(airDecay->getText(airDecay->getValueForText("4.25 s"), 32) == "4.25 s");
    CHECK(airColor->getText(airColor->convertTo0to1(-0.45f), 32) == "-45%");
    CHECK(airColor->getText(airColor->getValueForText("+45%"), 32) == "+45%");
    CHECK(airDensity->getText(airDensity->getDefaultValue(), 32) == "35%");
    CHECK(airDensity->getText(airDensity->getValueForText("72%"), 32) == "72%");
    CHECK(airGrain->getText(airGrain->getDefaultValue(), 32) == "0%");
    CHECK(airGrain->getText(airGrain->getValueForText("64%"), 32) == "64%");

    const auto setPlain = [&](const char* id, float plain) {
        auto* p = processor.parameters.getParameter(id);
        REQUIRE(p != nullptr);
        p->setValueNotifyingHost(p->convertTo0to1(plain));
    };

    // Verify readSettings maps all 6 extra air choices to NoiseType 8..13 and reads Color, Density, and Grain.
    setPlain(ids::kHissColor, 0.42f);
    setPlain(ids::kHissDensity, 0.78f);
    setPlain(ids::kShakerGrain, 0.55f);
    std::ranges::for_each(std::views::iota(1, 7), [&](int choiceIdx) {
        setPlain(ids::kExtraAirType, static_cast<float>(choiceIdx));
        const auto mapped = openhatter::params::readSettings(processor.parameters);
        CHECK(static_cast<int>(mapped.synth.noiseType) == 7 + choiceIdx);
        CHECK_THAT(mapped.synth.hissColor, WithinAbs(0.42f, 0.011f));
        CHECK_THAT(mapped.synth.hissDensity, WithinAbs(0.78f, 0.011f));
        CHECK_THAT(mapped.synth.shakerGrain, WithinAbs(0.55f, 0.011f));
    });

    // Verify zero real-time heap allocations across all 14 air models (0..13) with grain active.
    processor.prepareToPlay(48000.0, 512);
    juce::AudioBuffer<float> warmBuffer(2, 512);
    juce::MidiBuffer warmMidi;
    warmMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
    processor.processBlock(warmBuffer, warmMidi);
    warmMidi.clear();
    pluginCallbackAllocations.store(0, std::memory_order_relaxed);
    countPluginCallbackAllocations = true;
    processor.processBlock(warmBuffer, warmMidi);
    countPluginCallbackAllocations = false;
    const auto baselineAllocs = pluginCallbackAllocations.load(std::memory_order_relaxed);

    juce::AudioBuffer<float> blockBuffer(2, 512);
    std::ranges::for_each(std::views::iota(0, 14), [&](int modelIdx) {
        const bool isExtra = modelIdx >= 8;
        const int baseChoice = isExtra ? 0 : modelIdx;
        const int extraChoice = isExtra ? (modelIdx - 7) : 0;
        setPlain(ids::kNoiseType, static_cast<float>(baseChoice));
        setPlain(ids::kExtraAirType, static_cast<float>(extraChoice));
        setPlain(ids::kNoiseDecay, 420.0f);
        setPlain(ids::kShakerGrain, 0.50f);

        juce::MidiBuffer noteOn;
        noteOn.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
        pluginCallbackAllocations.store(0, std::memory_order_relaxed);
        countPluginCallbackAllocations = true;
        processor.processBlock(blockBuffer, noteOn);
        countPluginCallbackAllocations = false;
        const auto modelAllocs = pluginCallbackAllocations.load(std::memory_order_relaxed);

        CAPTURE(modelIdx, modelAllocs, baselineAllocs);
        CHECK(modelAllocs == baselineAllocs);
        CHECK(blockBuffer.getMagnitude(0, 512) > 0.005f);
    });

    // Verify a 4000 ms CrashSplash hit rings past 2.5 seconds cleanly through OpenHatterProcessor.
    OpenHatterProcessor crashProc;
    const auto setCrashParam = [&](const char* id, float plain) {
        auto* p = crashProc.parameters.getParameter(id);
        REQUIRE(p != nullptr);
        p->setValueNotifyingHost(p->convertTo0to1(plain));
    };
    setCrashParam(ids::kExtraAirType, 3.0f);
    setCrashParam(ids::kNoiseDecay, 4000.0f);
    setCrashParam(ids::kNoiseLevel, 0.9f);
    setCrashParam(ids::kHissDensity, 0.7f);
    setCrashParam(ids::kShakerGrain, 0.0f);
    setCrashParam(ids::kReverbMix, 0.0f);
    setCrashParam(ids::kEchoMix, 0.0f);
    crashProc.prepareToPlay(48000.0, 1024);
    CHECK(crashProc.getTailLengthSeconds() > 4.0);

    juce::AudioBuffer<float> crashBuf(2, 1024);
    juce::MidiBuffer hitMidi;
    hitMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(112)), 0);
    float peakAfterTwoPointSixSec = 0.0f;
    std::ranges::for_each(std::views::iota(0, 160), [&](int blockIdx) {
        crashProc.processBlock(crashBuf, hitMidi);
        hitMidi.clear();
        if (blockIdx >= 125)
            peakAfterTwoPointSixSec = std::max(peakAfterTwoPointSixSec, crashBuf.getMagnitude(0, 1024));
    });
    CHECK(peakAfterTwoPointSixSec > 0.008f);

    // Verify UI bounds and labels for Color, Density, Grain, and More air models at minimum 900x700 size.
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    REQUIRE(editor != nullptr);
    editor->setSize(900, 700);
    auto* layersBtn = findButton(*editor, "Layers");
    auto* advBtn = findButton(*editor, "Advanced controls");
    REQUIRE(layersBtn != nullptr);
    REQUIRE(advBtn != nullptr);
    click(*layersBtn);
    if (!advBtn->getToggleState()) click(*advBtn);

    std::vector<juce::Rectangle<int>> targets;
    checkVisibleControls(*editor, *editor, targets);
    std::ranges::for_each(std::array<std::pair<const char*, const char*>, 3>{{
        { ids::kHissColor, "Color" },
        { ids::kHissDensity, "Density" },
        { ids::kShakerGrain, "Grain" }
    }}, [&](const auto& spec) {
        auto* control = findOne(*editor, true, [&](juce::Component& comp) {
            return comp.getComponentID() == spec.first;
        });
        CHECK(control->getName() == spec.second);
        CHECK(editor->getLocalBounds().contains(editor->getLocalArea(control, control->getLocalBounds())));
    });
}
