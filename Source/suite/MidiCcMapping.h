#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <unordered_map>
#include <vector>

// MIDI changes the runtime value. The host parameter retains its value and automation.
class MidiCcMapping {
public:
    struct MappingInfo {
        juce::String paramId;
        juce::String paramName;
        int cc = -1;
        float minNorm = 0.0f;
        float maxNorm = 1.0f;
        bool invert = false;
        float curve = 0.0f;
        bool locked = false;
    };

    explicit MidiCcMapping(juce::AudioProcessorValueTreeState& state) : processor_(state.processor) {
        for (auto* parameter : state.processor.getParameters()) {
            auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);
            if (ranged == nullptr) continue;
            auto* raw = state.getRawParameterValue(ranged->paramID);
            if (raw == nullptr) continue;
            auto entry = std::make_unique<Entry>(*ranged, *raw);
            byId_.emplace(ranged->paramID, entry.get());
            byRaw_.emplace(raw, entry.get());
            entries_.push_back(std::move(entry));
        }
        for (const auto& [id, title] : std::array<std::pair<const char*, const char*>, 23>{{
            {"preview", "Preview hat"}, {"previous", "Previous preset"}, {"next", "Next preset"},
            {"undo", "Undo"}, {"redo", "Redo"}, {"slotA", "Slot A"}, {"slotB", "Slot B"},
            {"copyA", "Copy A to B"}, {"copyB", "Copy B to A"}, {"presets", "Preset browser"},
            {"favorites", "Favorites"}, {"save", "Save preset"}, {"rename", "Rename preset"}, {"delete", "Delete preset"},
            {"export", "Export WAV"}, {"pageHat", "Hat page"}, {"pageLayers", "Layers page"},
            {"pagePattern", "Pattern page"}, {"pageEffects", "Effects page"}, {"advanced", "Advanced controls"},
            {"panic", "MIDI Panic"}, {"library", "Patch Library"}, {"settings", "Extended Settings"}
        }}) {
            auto action = std::make_unique<Action>();
            action->id = id;
            action->title = title;
            actions_.push_back(std::move(action));
        }
    }

    ~MidiCcMapping() {
        learnBanner_.reset();
    }

    static constexpr int kLearnMenuItem = 9999;
    static constexpr int kUnlearnMenuItem = 9998;

    void startLearn(juce::StringRef id, juce::Component* anchor = nullptr) {
        learnActionIndex_.store(-1, std::memory_order_release);
        lastLearnedParamIndex_.store(-1, std::memory_order_relaxed);
        lastLearnedActionIndex_.store(-1, std::memory_order_relaxed);
        lastLearnedCc_.store(-1, std::memory_order_relaxed);
        learnHostDirty_.store(false, std::memory_order_relaxed);
        for (size_t i = 0; i < entries_.size(); ++i) {
            if (entries_[i]->parameter.paramID != id) continue;
            learnIndex_.store(static_cast<int>(i), std::memory_order_release);
            ensureLearnBanner(anchor);
            return;
        }
        cancelLearn();
    }

    void startActionLearn(juce::StringRef id, juce::Component* anchor = nullptr) {
        learnIndex_.store(-1, std::memory_order_release);
        lastLearnedParamIndex_.store(-1, std::memory_order_relaxed);
        lastLearnedActionIndex_.store(-1, std::memory_order_relaxed);
        lastLearnedCc_.store(-1, std::memory_order_relaxed);
        learnHostDirty_.store(false, std::memory_order_relaxed);
        for (size_t i = 0; i < actions_.size(); ++i) {
            if (actions_[i]->id != id) continue;
            learnActionIndex_.store(static_cast<int>(i), std::memory_order_release);
            ensureLearnBanner(anchor);
            return;
        }
        cancelLearn();
    }

    void cancelLearn() {
        learnIndex_.store(-1, std::memory_order_release);
        learnActionIndex_.store(-1, std::memory_order_release);
        if (learnBanner_ != nullptr && juce::MessageManager::existsAndIsCurrentThread())
            learnBanner_->dismiss();
    }

    bool isLearning() const noexcept {
        return learnIndex_.load(std::memory_order_acquire) >= 0
            || learnActionIndex_.load(std::memory_order_acquire) >= 0;
    }

    bool isLearning(juce::StringRef id) const noexcept {
        const int idx = learnIndex_.load(std::memory_order_acquire);
        if (idx < 0 || idx >= static_cast<int>(entries_.size())) return false;
        return entries_[static_cast<size_t>(idx)]->parameter.paramID == id;
    }

    bool isLearningAction(juce::StringRef id) const noexcept {
        const int idx = learnActionIndex_.load(std::memory_order_acquire);
        if (idx < 0 || idx >= static_cast<int>(actions_.size())) return false;
        return actions_[static_cast<size_t>(idx)]->id == id;
    }

    juce::String learningParamId() const {
        const int idx = learnIndex_.load(std::memory_order_acquire);
        if (idx >= 0 && idx < static_cast<int>(entries_.size()))
            return entries_[static_cast<size_t>(idx)]->parameter.paramID;
        const int aIdx = learnActionIndex_.load(std::memory_order_acquire);
        if (aIdx >= 0 && aIdx < static_cast<int>(actions_.size()))
            return actions_[static_cast<size_t>(aIdx)]->id;
        return {};
    }

    juce::String learningDisplayName() const {
        const int idx = learnIndex_.load(std::memory_order_acquire);
        if (idx >= 0 && idx < static_cast<int>(entries_.size()))
            return entries_[static_cast<size_t>(idx)]->parameter.getName(64);
        const int aIdx = learnActionIndex_.load(std::memory_order_acquire);
        if (aIdx >= 0 && aIdx < static_cast<int>(actions_.size()))
            return actions_[static_cast<size_t>(aIdx)]->title;
        return {};
    }

    bool consumeLearned(juce::String& outName, int& outCc) {
        if (!learnHostDirty_.exchange(false, std::memory_order_acq_rel)) return false;
        outCc = lastLearnedCc_.load(std::memory_order_relaxed);
        const int pIdx = lastLearnedParamIndex_.exchange(-1, std::memory_order_relaxed);
        const int aIdx = lastLearnedActionIndex_.exchange(-1, std::memory_order_relaxed);
        if (pIdx >= 0 && pIdx < static_cast<int>(entries_.size()))
            outName = entries_[static_cast<size_t>(pIdx)]->parameter.getName(64);
        if (aIdx >= 0 && aIdx < static_cast<int>(actions_.size()))
            outName = actions_[static_cast<size_t>(aIdx)]->title;
        rebuildMappedMask();
        processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
        return true;
    }

    bool flushHostNotification() {
        juce::String ignoredName;
        int ignoredCc = -1;
        return consumeLearned(ignoredName, ignoredCc);
    }

    void assignActionCc(juce::StringRef id, int cc) noexcept {
        if (auto* action = findAction(id)) {
            action->cc.store(std::clamp(cc, -1, 127));
            action->pressed.store(false);
            rebuildMappedMask();
        }
    }
    int actionAssignment(juce::StringRef id) const noexcept {
        if (auto* action = findAction(id)) return action->cc.load();
        return -1;
    }
    bool hasAction(juce::StringRef id) const noexcept { return findAction(id) != nullptr; }
    bool takePreview() noexcept { return previewPending_.exchange(false); }
    bool popAction(juce::String& id) noexcept {
        const auto read = actionRead_.load(std::memory_order_relaxed);
        if (read == actionWrite_.load(std::memory_order_acquire)) return false;
        id = actions_[actionQueue_[read % actionQueue_.size()]]->id;
        actionRead_.store(read + 1, std::memory_order_release);
        return true;
    }
    void showActionMenu(juce::String id, juce::Component& anchor) {
        if (findAction(id) == nullptr) return;
        juce::PopupMenu menu;
        const int selected = actionAssignment(id);
        const bool learning = isLearningAction(id);
        menu.addItem(131, learning ? "Cancel MIDI Learn" : "MIDI Learn", true, learning);
        if (selected >= 0) menu.addItem(132, "MIDI Unlearn (CC " + juce::String(selected) + ")");
        menu.addSeparator();
        menu.addItem(1, "Unassigned", true, selected < 0);
        for (int cc = 0; cc < 128; ++cc) menu.addItem(cc + 2, "CC " + juce::String(cc), true, selected == cc);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
            [this, id, safe = juce::Component::SafePointer<juce::Component>(&anchor)](int result) {
                if (safe == nullptr || result <= 0) return;
                if (result == 131) {
                    if (isLearningAction(id)) { cancelLearn(); return; }
                    startActionLearn(id, safe.getComponent());
                    return;
                }
                if (result == 132) {
                    if (actionAssignment(id) != -1) {
                        assignActionCc(id, -1);
                        processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
                    }
                    return;
                }
                if (result < 1 || result > 129) return;
                const int cc = result - 2;
                if (actionAssignment(id) == cc) return;
                assignActionCc(id, cc);
                processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
            });
    }

    float valueFor(const std::atomic<float>* raw) const noexcept {
        if (raw == nullptr) return 0.0f;
        if (!hasAnyOverride_.load(std::memory_order_relaxed))
            return raw->load(std::memory_order_relaxed);
        const auto found = byRaw_.find(raw);
        if (found != byRaw_.end()) {
            return found->second->effectiveValue();
        }
        return raw->load(std::memory_order_relaxed);
    }

    float valueFor(juce::StringRef id) const noexcept {
        if (const auto* entry = find(id))
            return entry->effectiveValue();
        return 0.0f;
    }

    std::optional<float> overrideFor(juce::StringRef id) const noexcept {
        if (const auto* entry = find(id)) {
            const float value = entry->binding.load().value;
            if (std::isfinite(value)) return value;
        }
        return std::nullopt;
    }

    void assignCc(juce::StringRef id, int cc) noexcept {
        if (auto* entry = find(id)) {
            entry->binding.store({ std::clamp(cc, -1, 127), kUnsetValue });
            rebuildMappedMask();
        }
    }

    int assignment(juce::StringRef id) const noexcept {
        if (const auto* entry = find(id))
            return entry->binding.load().cc;
        return -1;
    }

    bool hasMapping(int cc) const noexcept {
        if (cc < 0 || cc > 127) return false;
        const auto mask = cc < 64
            ? mappedCcLo_.load(std::memory_order_relaxed)
            : mappedCcHi_.load(std::memory_order_relaxed);
        return ((mask >> (cc & 63)) & 1ULL) != 0ULL;
    }

    bool applyCc(int cc, int value) noexcept {
        if (cc < 0 || cc > 127) return false;
        // Channel mode messages (CC 120-127) are sent by DAWs on transport stop, so MIDI Learn ignores them.
        if (cc < 120 && learnIndex_.load(std::memory_order_relaxed) >= 0) {
            const int learnIdx = learnIndex_.exchange(-1, std::memory_order_acq_rel);
            if (learnIdx >= 0 && learnIdx < static_cast<int>(entries_.size())) {
                entries_[static_cast<size_t>(learnIdx)]->binding.store({ cc, kUnsetValue });
                markMappedBit(cc);
                lastLearnedActionIndex_.store(-1, std::memory_order_relaxed);
                lastLearnedParamIndex_.store(learnIdx, std::memory_order_relaxed);
                lastLearnedCc_.store(cc, std::memory_order_relaxed);
                learnHostDirty_.store(true, std::memory_order_release);
            }
        }
        if (cc < 120 && learnActionIndex_.load(std::memory_order_relaxed) >= 0) {
            const int actIdx = learnActionIndex_.exchange(-1, std::memory_order_acq_rel);
            if (actIdx >= 0 && actIdx < static_cast<int>(actions_.size())) {
                actions_[static_cast<size_t>(actIdx)]->cc.store(cc, std::memory_order_release);
                actions_[static_cast<size_t>(actIdx)]->pressed.store(false, std::memory_order_relaxed);
                markMappedBit(cc);
                lastLearnedParamIndex_.store(-1, std::memory_order_relaxed);
                lastLearnedActionIndex_.store(actIdx, std::memory_order_relaxed);
                lastLearnedCc_.store(cc, std::memory_order_relaxed);
                learnHostDirty_.store(true, std::memory_order_release);
            }
        }
        const float normalized = static_cast<float>(std::clamp(value, 0, 127)) / 127.0f;
        bool applied = false;
        for (const auto& entry : entries_) {
            auto binding = entry->binding.load();
            if (binding.cc != cc) continue;
            const float mapped = entry->parameter.convertFrom0to1(normalized);
            if (entry->binding.compare_exchange_strong(binding, { cc, mapped })) {
                hasAnyOverride_.store(true, std::memory_order_relaxed);
                applied = true;
            }
        }
        for (size_t index = 0; index < actions_.size(); ++index) {
            auto& action = *actions_[index];
            if (action.cc.load(std::memory_order_relaxed) != cc) continue;
            const bool high = value >= 64;
            const bool wasHigh = action.pressed.exchange(high, std::memory_order_relaxed);
            if (!high || wasHigh) continue;
            applied = true;
            if (index == 0) { previewPending_.store(true); continue; }
            const auto write = actionWrite_.load(std::memory_order_relaxed);
            if (write - actionRead_.load(std::memory_order_acquire) >= actionQueue_.size()) continue;
            actionQueue_[write % actionQueue_.size()] = static_cast<unsigned>(index);
            actionWrite_.store(write + 1, std::memory_order_release);
        }
        return applied;
    }

    void clearOverrideFor(juce::StringRef id) noexcept {
        if (auto* entry = find(id))
            entry->clearOverride();
    }

    void clearPerformance() noexcept {
        for (const auto& entry : entries_)
            entry->clearOverride();
        hasAnyOverride_.store(false, std::memory_order_relaxed);
    }

    std::vector<MappingInfo> allMappings(bool assignedOnly = false) const {
        std::vector<MappingInfo> out;
        out.reserve(entries_.size());
        for (const auto& e : entries_) {
            const int cc = e->binding.load().cc;
            if (assignedOnly && cc < 0) continue;
            out.push_back({ e->parameter.paramID, e->parameter.getName(96), cc, 0.0f, 1.0f, false, 0.0f, false });
        }
        return out;
    }

    bool saveProfile(const juce::File& file) const {
        juce::ValueTree root("OpenAMCcProfile");
        writeState(root);
        auto xml = root.createXml();
        if (xml == nullptr) return false;
        file.getParentDirectory().createDirectory();
        return xml->writeTo(file);
    }

    bool loadProfile(const juce::File& file) {
        auto xml = juce::XmlDocument::parse(file);
        if (xml == nullptr) return false;
        const auto tree = juce::ValueTree::fromXml(*xml);
        if (!tree.isValid()) return false;
        restoreState(tree);
        processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
        return true;
    }

    void writeState(juce::ValueTree& state) const {
        if (auto previous = state.getChildWithName("MidiCcMappings"); previous.isValid())
            state.removeChild(previous, nullptr);
        juce::ValueTree mappings("MidiCcMappings");
        for (const auto& entry : entries_) {
            const int cc = entry->binding.load().cc;
            if (cc < 0) continue;
            juce::ValueTree mapping("Mapping");
            mapping.setProperty("id", entry->parameter.paramID, nullptr);
            mapping.setProperty("cc", cc, nullptr);
            mappings.appendChild(mapping, nullptr);
        }
        for (const auto& action : actions_) {
            const int cc = action->cc.load();
            if (cc < 0) continue;
            juce::ValueTree mapping("Action");
            mapping.setProperty("id", action->id, nullptr);
            mapping.setProperty("cc", cc, nullptr);
            mappings.appendChild(mapping, nullptr);
        }
        if (mappings.getNumChildren() != 0)
            state.appendChild(mappings, nullptr);
    }

    void restoreState(const juce::ValueTree& state) {
        for (const auto& entry : entries_)
            entry->binding.store({ -1, kUnsetValue });
        hasAnyOverride_.store(false, std::memory_order_relaxed);
        for (const auto& action : actions_) { action->cc.store(-1); action->pressed.store(false); }
        rebuildMappedMask();
        for (const auto& mapping : state.getChildWithName("MidiCcMappings")) {
            const bool isAction = mapping.hasType("Action");
            if (!isAction && !mapping.hasType("Mapping")) continue;
            const int cc = mapping.getProperty("cc", -1);
            if (cc < 0 || cc > 127) continue;
            const auto id = mapping.getProperty("id").toString();
            if (isAction) {
                assignActionCc(id, cc);
                continue;
            }
            assignCc(id, cc);
        }
    }

    void addMenuItems(juce::PopupMenu& menu, juce::StringRef id, int firstId = 10000) const {
        const int selected = assignment(id);
        const bool learning = isLearning(id);
        menu.addItem(firstId - 1, learning ? "Cancel MIDI Learn" : "MIDI Learn", true, learning);
        menu.addItem(firstId, "Unassigned", true, selected == -1);
        menu.addSeparator();
        for (int cc = 0; cc <= 127; ++cc)
            menu.addItem(firstId + cc + 1, "CC " + juce::String(cc), true, selected == cc);
    }

    bool applyMenuItem(juce::StringRef id, int selection, int firstId = 10000, juce::Component* anchor = nullptr) {
        if (selection == firstId - 1) {
            if (isLearning(id)) { cancelLearn(); return true; }
            startLearn(id, anchor);
            return true;
        }
        if (selection < firstId || selection > firstId + 128) return false;
        auto* entry = find(id);
        if (entry == nullptr) return false;
        const int cc = selection - firstId - 1;
        if (entry->binding.load().cc != cc) {
            entry->binding.store({ cc, kUnsetValue });
            rebuildMappedMask();
            processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
        }
        return true;
    }

    void addValueMenuItems(juce::PopupMenu& menu, juce::StringRef id, std::vector<float>& values,
                           int firstId = 20000) const {
        values.clear();
        const auto* entry = find(id);
        if (entry == nullptr) return;
        auto& parameter = entry->parameter;
        const auto range = parameter.getNormalisableRange();
        const float currentNorm = parameter.convertTo0to1(entry->effectiveValue());

        auto addValue = [&](float norm) {
            const int itemId = firstId + static_cast<int>(values.size());
            values.push_back(norm);
            menu.addItem(itemId, parameter.getText(norm, 64), true, std::fabs(currentNorm - norm) < 1e-4f);
        };

        const bool isInt = dynamic_cast<juce::AudioParameterInt*>(&parameter) != nullptr
                           || dynamic_cast<juce::AudioParameterChoice*>(&parameter) != nullptr
                           || dynamic_cast<juce::AudioParameterBool*>(&parameter) != nullptr;
        const bool discreteFloat = !isInt && range.interval >= 1.0f && range.skew == 1.0f
                                   && (range.end - range.start) <= 32.0f * range.interval;
        if (isInt || discreteFloat) {
            const int lo = juce::roundToInt(range.start);
            const int hi = juce::roundToInt(range.end);
            const int count = hi - lo + 1;
            if (discreteFloat) {
                const int step = std::max(1, juce::roundToInt(range.interval));
                const int steps = (hi - lo) / step + 1;
                std::ranges::for_each(std::views::iota(0, steps), [&](int i) {
                    addValue(parameter.convertTo0to1(static_cast<float>(lo + i * step)));
                });
                return;
            }
            if (count <= 32) {
                std::ranges::for_each(std::views::iota(lo, hi + 1), [&](int v) {
                    addValue(parameter.convertTo0to1(static_cast<float>(v)));
                });
                return;
            }
            if (count <= 260) {
                const int step = count <= 130 ? 5 : 10;
                const int anchor = (lo == 0 && hi == 254) ? 127 : 0;
                int prev = lo - 1;
                auto pushInt = [&](int v) {
                    v = juce::jlimit(lo, hi, v);
                    if (v <= prev) return;
                    addValue(parameter.convertTo0to1(static_cast<float>(v)));
                    prev = v;
                };
                pushInt(lo);
                const int firstDisp = static_cast<int>(std::ceil(static_cast<double>(lo - anchor) / static_cast<double>(step))) * step;
                const int ticks = std::max(0, (hi - anchor - firstDisp + step - 1) / step);
                std::ranges::for_each(std::views::iota(0, ticks), [&](int i) {
                    pushInt(anchor + firstDisp + i * step);
                });
                pushInt(hi);
                return;
            }
        }
        std::vector<float> presets;
        presets.reserve(22);
        std::ranges::for_each(std::views::iota(0, 21), [&](int i) {
            presets.push_back(static_cast<float>(i) / 20.0f);
        });
        if (range.start < 0.0f && range.end > 0.0f) {
            const float zeroNorm = parameter.convertTo0to1(0.0f);
            const bool hasZero = std::ranges::any_of(presets, [zeroNorm](float v) {
                return std::fabs(v - zeroNorm) < 1e-3f;
            });
            if (!hasZero)
                presets.insert(std::ranges::upper_bound(presets, zeroNorm), zeroNorm);
        }
        std::ranges::for_each(presets, addValue);
    }

    bool hasCopiedValue() const noexcept { return hasCopiedNorm_; }

    bool resetParamToDefault(juce::StringRef id) {
        auto* entry = find(id);
        if (entry == nullptr) return false;
        entry->clearOverride();
        entry->parameter.beginChangeGesture();
        entry->parameter.setValueNotifyingHost(entry->parameter.getDefaultValue());
        entry->parameter.endChangeGesture();
        return true;
    }

    bool copyParamValue(juce::StringRef id) {
        const auto* entry = find(id);
        if (entry == nullptr) return false;
        copiedNorm_ = entry->parameter.convertTo0to1(entry->effectiveValue());
        hasCopiedNorm_ = true;
        return true;
    }

    bool pasteParamValue(juce::StringRef id) {
        if (!hasCopiedNorm_) return false;
        auto* entry = find(id);
        if (entry == nullptr) return false;
        entry->clearOverride();
        entry->parameter.beginChangeGesture();
        entry->parameter.setValueNotifyingHost(copiedNorm_);
        entry->parameter.endChangeGesture();
        return true;
    }

    void promptDirectValueEntry(juce::String id, juce::Component& anchor) {
        auto* entry = find(id);
        if (entry == nullptr) return;
        const float curNorm = entry->parameter.convertTo0to1(entry->effectiveValue());
        const auto curText = entry->parameter.getText(curNorm, 64);
        auto* aw = new juce::AlertWindow("Enter Value: " + entry->parameter.getName(64),
                                         "Current: " + curText,
                                         juce::MessageBoxIconType::NoIcon, &anchor);
        aw->addTextEditor("val", curText, "Value:");
        aw->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
        aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        aw->enterModalState(true,
            juce::ModalCallbackFunction::create([this, aw, paramId = std::move(id),
                                                 safe = juce::Component::SafePointer<juce::Component>(&anchor)](int res) {
                if (res != 1 || safe == nullptr) return;
                auto* e = find(paramId);
                if (e == nullptr) return;
                const auto txt = aw->getTextEditorContents("val").trim();
                if (txt.isEmpty()) return;
                const float parsed = e->parameter.getValueForText(txt);
                const auto rng = e->parameter.getNormalisableRange();
                const float fallback = e->parameter.convertTo0to1(std::clamp(txt.getFloatValue(), rng.start, rng.end));
                const float parsedNorm = std::isfinite(parsed) ? std::clamp(parsed, 0.0f, 1.0f) : fallback;
                e->clearOverride();
                e->parameter.beginChangeGesture();
                e->parameter.setValueNotifyingHost(parsedNorm);
                e->parameter.endChangeGesture();
            }),
            true);
    }

    bool applyValueMenuItem(juce::StringRef id, int selection, const std::vector<float>& values,
                            int firstId = 20000) {
        const int index = selection - firstId;
        if (index < 0 || index >= static_cast<int>(values.size())) return false;
        auto* entry = find(id);
        if (entry == nullptr) return false;
        entry->clearOverride();
        entry->parameter.beginChangeGesture();
        entry->parameter.setValueNotifyingHost(values[static_cast<size_t>(index)]);
        entry->parameter.endChangeGesture();
        return true;
    }

    void showMenu(juce::String id, juce::Component& anchor) {
        juce::PopupMenu menu;
        const bool learning = isLearning(id);
        const int assigned = assignment(id);
        menu.addItem(kLearnMenuItem, learning ? "Cancel MIDI Learn" : "MIDI Learn", true, learning);
        if (assigned >= 0) menu.addItem(kUnlearnMenuItem, "MIDI Unlearn (CC " + juce::String(assigned) + ")");
        menu.addSeparator();
        addMenuItems(menu, id, 10000);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
            [this, paramId = std::move(id), safe = juce::Component::SafePointer<juce::Component>(&anchor)](int selection) {
                if (safe == nullptr || selection == 0) return;
                if (selection == kLearnMenuItem) {
                    if (isLearning(paramId)) { cancelLearn(); return; }
                    startLearn(paramId, safe.getComponent());
                    return;
                }
                if (selection == kUnlearnMenuItem) {
                    if (assignment(paramId) != -1) {
                        assignCc(paramId, -1);
                        processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
                    }
                    return;
                }
                applyMenuItem(paramId, selection, 10000, safe.getComponent());
            });
    }

    void showAllParametersMenu(juce::Component& anchor) {
        juce::PopupMenu menu;
        int option = 1;
        for (const auto& entry : entries_) {
            auto label = entry->parameter.getName(128);
            if (isLearning(entry->parameter.paramID)) label += " (LEARNING...)";
            else if (const int cc = entry->binding.load().cc; cc >= 0) label += " (CC " + juce::String(cc) + ")";
            menu.addItem(option++, label);
        }
        juce::PopupMenu actions;
        for (size_t index = 0; index < actions_.size(); ++index) {
            auto label = actions_[index]->title;
            if (isLearningAction(actions_[index]->id)) label += " (LEARNING...)";
            else if (const int cc = actions_[index]->cc.load(); cc >= 0) label += " (CC " + juce::String(cc) + ")";
            actions.addItem(1000 + static_cast<int>(index), label);
        }
        menu.addSubMenu("Button actions", actions);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
            [this, safe = juce::Component::SafePointer<juce::Component>(&anchor)](int selection) {
                if (safe == nullptr) return;
                if (selection >= 1000 && static_cast<size_t>(selection - 1000) < actions_.size())
                    showActionMenu(actions_[static_cast<size_t>(selection - 1000)]->id, *safe);
                else if (selection > 0 && selection <= static_cast<int>(entries_.size()))
                    showMenu(entries_[static_cast<size_t>(selection - 1)]->parameter.paramID, *safe);
            });
    }

private:
    struct Action {
        juce::String id, title;
        std::atomic<int> cc{-1};
        std::atomic<bool> pressed{false};
    };
    Action* findAction(juce::StringRef id) const noexcept {
        for (const auto& action : actions_) if (action->id == id) return action.get();
        return nullptr;
    }
    std::vector<std::unique_ptr<Action>> actions_;
    std::array<unsigned, 256> actionQueue_{};
    std::atomic<unsigned> actionRead_{0}, actionWrite_{0};
    std::atomic<bool> previewPending_{false};
    static constexpr float kUnsetValue = std::numeric_limits<float>::quiet_NaN();

    struct Binding {
        int cc = -1;
        float value = kUnsetValue;
    };

    static_assert(std::atomic<Binding>::is_always_lock_free);

    struct Entry final : juce::AudioProcessorParameter::Listener {
        Entry(juce::RangedAudioParameter& param, const std::atomic<float>& host)
            : parameter(param), raw(host) {
            parameter.addListener(this);
        }
        ~Entry() override { parameter.removeListener(this); }

        void parameterValueChanged(int, float) override { clearOverride(); }
        void parameterGestureChanged(int, bool starting) override {
            if (starting) clearOverride();
        }

        void clearOverride() noexcept {
            auto previous = binding.load();
            while (std::isfinite(previous.value)
                && !binding.compare_exchange_weak(previous, { previous.cc, kUnsetValue })) {}
        }

        float effectiveValue() const noexcept {
            const float value = binding.load().value;
            return std::isfinite(value) ? value : raw.load();
        }

        juce::RangedAudioParameter& parameter;
        const std::atomic<float>& raw;
        std::atomic<Binding> binding{ Binding{} };
    };

    void rebuildMappedMask() noexcept {
        std::uint64_t lo = 0;
        std::uint64_t hi = 0;
        for (const auto& entry : entries_) {
            const int cc = entry->binding.load(std::memory_order_relaxed).cc;
            if (cc >= 0 && cc < 64) lo |= (1ULL << cc);
            else if (cc >= 64 && cc < 128) hi |= (1ULL << (cc - 64));
        }
        for (const auto& action : actions_) {
            const int cc = action->cc.load(std::memory_order_relaxed);
            if (cc >= 0 && cc < 64) lo |= (1ULL << cc);
            else if (cc >= 64 && cc < 128) hi |= (1ULL << (cc - 64));
        }
        mappedCcLo_.store(lo, std::memory_order_relaxed);
        mappedCcHi_.store(hi, std::memory_order_relaxed);
    }

    Entry* find(juce::StringRef id) const noexcept {
        const auto found = byId_.find(id);
        return found != byId_.end() ? found->second : nullptr;
    }

    void markMappedBit(int cc) noexcept {
        if (cc >= 0 && cc < 64) {
            mappedCcLo_.fetch_or(1ULL << cc, std::memory_order_release);
            return;
        }
        if (cc >= 64 && cc < 128)
            mappedCcHi_.fetch_or(1ULL << (cc - 64), std::memory_order_release);
    }

    class LearnBanner final : public juce::Component,
                              private juce::ComponentListener,
                              private juce::KeyListener,
                              private juce::Timer {
    public:
        explicit LearnBanner(MidiCcMapping& owner) : owner_(owner) {
            setInterceptsMouseClicks(true, false);
            setWantsKeyboardFocus(false);
            setAlwaysOnTop(true);
        }
        ~LearnBanner() override { stopTimer(); detach(); }

        void attach(juce::Component* anchor) {
            if (!juce::MessageManager::existsAndIsCurrentThread()) return;
            auto* editor = resolveEditor(anchor);
            if (editor != nullptr) {
                if (editor_ != editor) {
                    detach();
                    editor_ = editor;
                    editor_->addAndMakeVisible(this);
                    editor_->addComponentListener(this);
                    editor_->addKeyListener(this);
                }
                confirmedTicks_ = 0;
                learnedText_.clear();
                setVisible(true);
                toFront(false);
                updateLayout();
                repaint();
            }
            if (!isTimerRunning()) startTimer(40);
        }

        void dismiss() {
            stopTimer();
            confirmedTicks_ = 0;
            learnedText_.clear();
            detach();
        }

        void paint(juce::Graphics& g) override {
            const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
            const bool confirmed = confirmedTicks_ > 0;
            const auto bg = confirmed ? juce::Colour(0xe8122b24) : juce::Colour(0xe8241d12);
            const auto border = confirmed ? juce::Colour(0xff3ee09c) : juce::Colour(0xffffb347);
            const auto textCol = confirmed ? juce::Colour(0xffc9ffe8) : juce::Colour(0xfffff0d4);
            g.setColour(bg);
            g.fillRoundedRectangle(bounds, 12.0f);
            g.setColour(border);
            g.drawRoundedRectangle(bounds, 12.0f, 1.5f);
            const float pulse = confirmed ? 1.0f : (0.55f + 0.45f * std::sin(static_cast<float>(pulseTick_) * 0.35f));
            g.setColour(border.withAlpha(pulse));
            g.fillEllipse(10.0f, bounds.getCentreY() - 4.0f, 8.0f, 8.0f);
            g.setColour(textCol);
            g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
            const auto activeName = owner_.learningDisplayName();
            const auto display = activeName.isNotEmpty() ? activeName : juce::String("Parameter");
            const auto label = confirmed
                ? learnedText_
                : ("MIDI LEARN: " + display + " - move any MIDI CC (Esc or click to cancel)");
            g.drawText(label, getLocalBounds().withTrimmedLeft(24).withTrimmedRight(12),
                       juce::Justification::centredLeft, true);
        }

        void mouseDown(const juce::MouseEvent&) override {
            if (owner_.isLearning()) { owner_.cancelLearn(); return; }
            dismiss();
        }

    private:
        static juce::Component* resolveEditor(juce::Component* anchor) {
            if (anchor == nullptr) return nullptr;
            if (auto* ed = dynamic_cast<juce::AudioProcessorEditor*>(anchor)) return ed;
            return anchor->findParentComponentOfClass<juce::AudioProcessorEditor>();
        }
        void updateLayout() {
            if (editor_ == nullptr) return;
            const int maxW = std::max(160, editor_->getWidth() - 24);
            const int w = std::min(maxW, 470);
            const int x = (editor_->getWidth() - w) / 2;
            const int y = editor_->getHeight() > 120 ? 36 : 6;
            setBounds(x, y, w, 26);
        }
        void detach() {
            if (editor_ == nullptr) return;
            editor_->removeKeyListener(this);
            editor_->removeComponentListener(this);
            editor_->removeChildComponent(this);
            editor_ = nullptr;
        }
        using juce::Component::keyPressed;
        bool keyPressed(const juce::KeyPress& key, juce::Component*) override {
            if (key != juce::KeyPress::escapeKey || !owner_.isLearning()) return false;
            owner_.cancelLearn();
            return true;
        }
        void componentMovedOrResized(juce::Component&, bool, bool wasResized) override {
            if (wasResized) updateLayout();
        }
        void componentBeingDeleted(juce::Component&) override {
            detach();
            if (!owner_.isLearning()) stopTimer();
        }
        void timerCallback() override {
            juce::String learnedName;
            int learnedCc = -1;
            if (owner_.consumeLearned(learnedName, learnedCc)) {
                if (editor_ != nullptr) {
                    const auto display = learnedName.isNotEmpty() ? learnedName : juce::String("Parameter");
                    learnedText_ = "MIDI LEARNED: " + display + " -> CC " + juce::String(learnedCc);
                    confirmedTicks_ = 35;
                    updateLayout();
                    repaint();
                    editor_->repaint();
                    return;
                }
                stopTimer();
                return;
            }
            if (confirmedTicks_ > 0) {
                if (--confirmedTicks_ == 0) dismiss();
                return;
            }
            if (!owner_.isLearning()) { dismiss(); return; }
            ++pulseTick_;
            if (editor_ != nullptr) repaint();
        }

        MidiCcMapping& owner_;
        juce::Component::SafePointer<juce::Component> editor_;
        juce::String learnedText_;
        int confirmedTicks_ = 0;
        int pulseTick_ = 0;
    };

    void ensureLearnBanner(juce::Component* anchor) {
        if (!juce::MessageManager::existsAndIsCurrentThread()) return;
        if (learnBanner_ == nullptr) learnBanner_ = std::make_unique<LearnBanner>(*this);
        learnBanner_->attach(anchor);
    }

    juce::AudioProcessor& processor_;
    std::atomic<bool> hasAnyOverride_{false};
    std::atomic<std::uint64_t> mappedCcLo_{0};
    std::atomic<std::uint64_t> mappedCcHi_{0};
    std::atomic<int> learnIndex_{-1};
    std::atomic<int> learnActionIndex_{-1};
    std::atomic<int> lastLearnedParamIndex_{-1};
    std::atomic<int> lastLearnedActionIndex_{-1};
    std::atomic<int> lastLearnedCc_{-1};
    std::atomic<bool> learnHostDirty_{false};
    std::vector<std::unique_ptr<Entry>> entries_;
    std::map<juce::String, Entry*, std::less<>> byId_;
    std::unordered_map<const std::atomic<float>*, Entry*> byRaw_;
    float copiedNorm_ = 0.0f;
    bool hasCopiedNorm_ = false;
    std::unique_ptr<LearnBanner> learnBanner_;
};
