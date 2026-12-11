#pragma once

#include "HeliotisC4.h"

#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace heliotis::internal {

/** @brief SDK operations the panel access drives; the device supplies real C4 calls. */
struct PanelSdkOps {
    std::function<bool(const std::string& name, std::int64_t* value, std::string* error)> readInteger;
    std::function<bool(const std::string& name, double* value, std::string* error)> readFloat;
    std::function<bool(const std::string& name, std::string* value, std::string* error)> readEnumeration;
    std::function<bool(const std::string& name, std::int64_t value, std::string* error)> writeInteger;
    std::function<bool(const std::string& name, const std::string& value, std::string* error)> writeEnumeration;
    /** @brief Copies cached metadata of the mapped panel features. */
    std::function<bool(std::map<std::string, PanelFeatureInfo>* metadata, std::string* error)> metadata;
};

/**
 * @brief Extracts a unit token from a feature description.
 * @note The C4Utility C header exposes no unit getter, so only a bracketed token
 *       (`[mm]`) or the parenthesized abbreviation after "degrees" is accepted;
 *       anything else stays empty instead of inventing a unit.
 */
inline std::string panelUnitFromDescription(const std::string& description)
{
    const auto usable = [](const std::string& token) {
        if (token.empty() || token.size() > 8) return false;
        const unsigned char first = static_cast<unsigned char>(token.front());
        if (!std::isalpha(first) && token.front() != '%' && token.front() != '\xC2') return false;
        for (const char c : token) {
            if (c == ' ' || c == '\t' || c == '[' || c == ']' || c == '(' || c == ')') return false;
        }
        return true;
    };
    for (std::size_t begin = description.find('['); begin != std::string::npos;
         begin = description.find('[', begin + 1)) {
        const std::size_t end = description.find(']', begin + 1);
        if (end == std::string::npos) break;
        const std::string token = description.substr(begin + 1, end - begin - 1);
        if (usable(token)) return token;
    }
    const std::size_t degrees = description.find("degree");
    if (degrees != std::string::npos) {
        const std::size_t open = description.find('(', degrees);
        if (open != std::string::npos && open - degrees <= 48) {
            const std::size_t close = description.find(')', open + 1);
            if (close != std::string::npos) {
                const std::string token = description.substr(open + 1, close - open - 1);
                if (usable(token)) return token;
            }
        }
    }
    return {};
}

/**
 * @brief Targeted panel observation and light transactions over injected SDK ops.
 * @note Every selector it moves is restored on every reachable exit, including
 *       read failures and exceptions; a failed restore flags the sample invalid
 *       so the consumer drops its values. The light write validates the whole
 *       route inside the transaction and refuses a blind write when the actual
 *       output cannot be read. Callers serialize ops on the device SDK channel
 *       and check the idle predicate under the same locks.
 */
class HeliotisPanelAccess {
public:
    /** @brief Light entry id; equals the light tool presentation action id. */
    static constexpr const char* kLightEntryId = "light";

    explicit HeliotisPanelAccess(PanelSdkOps ops) : _ops(std::move(ops)) {}

    /** @brief Reads one targeted sample; unsupported features are omitted. */
    [[nodiscard]] bool readObservation(PanelObservation* output, std::string* error) const
    {
        if (!output) {
            if (error) *error = "A panel observation destination is required.";
            return false;
        }
        output->entries.clear();
        output->selectorRestoreFailed = false;
        std::map<std::string, PanelFeatureInfo> metadata;
        if (!_ops.metadata || !_ops.metadata(&metadata, error)) {
            if (error && error->empty()) *error = "Panel feature metadata is unavailable.";
            return false;
        }
        try {
            readTemperature(metadata, output);
            readDirectBooleans(metadata, output, false);
            readSelectorGroup(metadata, output, "AcquisitionStatusSelector", "AcquisitionStatus",
                {{"frame-wait", "Frame Wait", "Frame wait", "FrameTriggerWait", PanelObservationTone::Attention},
                 {"recording-wait", "Recording Wait", "Rec. wait", "RecordingTriggerWait", PanelObservationTone::Attention},
                 {"frame-active", "Frame Active", "Frame active", "FrameActive", PanelObservationTone::Active}});
            readSelectorGroup(metadata, output, "TransferStatusSelector", "TransferStatus",
                {{"streaming", "Streaming", "Streaming", "Streaming", PanelObservationTone::Active}});
            readDirectBooleans(metadata, output, true);
            readLightEntry(metadata, output);
        } catch (...) {
            output->entries.clear();
            throw;
        }
        return true;
    }

    /**
     * @brief Writes the light output inside one validated route transaction.
     * @param actual Receives the readback whenever it could be read.
     * @param actualKnown Whether `actual` holds a readback at all.
     * @return True only when the readback equals the request and every moved
     *         selector was restored. Unknown output refuses the write.
     */
    [[nodiscard]] bool setLightOutput(const bool desired, bool* actual, bool* actualKnown,
                                      std::string* error, bool* selectorRestored = nullptr) const
    {
        if (actual) *actual = false;
        if (actualKnown) *actualKnown = false;
        if (selectorRestored) *selectorRestored = true;
        const auto fail = [error](std::string message) {
            if (error) *error = std::move(message);
            return false;
        };
        std::map<std::string, PanelFeatureInfo> metadata;
        if (!_ops.metadata || !_ops.metadata(&metadata, error))
            return fail("Panel feature metadata is unavailable.");
        const PanelFeatureInfo* controller = find(metadata, "LightControllerSelector");
        const PanelFeatureInfo* source = find(metadata, "LightControllerSource");
        const PanelFeatureInfo* selector = find(metadata, "UserOutputSelector");
        const PanelFeatureInfo* value = find(metadata, "UserOutputValue");
        if (!controller || !source || !selector || !value)
            return fail("The Heliotis light route is not available on this device.");
        if (controller->type != FeatureType::Enumeration || !readable(*controller)
            || source->type != FeatureType::Enumeration || !readable(*source)
            || selector->type != FeatureType::Enumeration || !readable(*selector) || !writable(*selector)
            || (value->type != FeatureType::Boolean && value->type != FeatureType::Integer)
            || !readable(*value) || !writable(*value)) {
            return fail("The Heliotis light route is not readable and writable on this device.");
        }

        std::string readError;
        std::string selectedController;
        if (!_ops.readEnumeration("LightControllerSelector", &selectedController, &readError))
            return fail("Could not read LightControllerSelector; the light was not changed: " + readError);
        if (selectedController != "LightController0")
            return fail("Light is routed through " + selectedController
                + ", not LightController0; the light was not changed.");
        std::string selectedSource;
        if (!_ops.readEnumeration("LightControllerSource", &selectedSource, &readError))
            return fail("Could not read LightControllerSource; the light was not changed: " + readError);
        if (selectedSource != "UserOutput0")
            return fail("LightController0 is driven by " + selectedSource
                + ", not UserOutput0; the light was not changed.");
        std::string originalSelector;
        if (!_ops.readEnumeration("UserOutputSelector", &originalSelector, &readError))
            return fail("Could not read UserOutputSelector; the light was not changed: " + readError);

        bool selectorMoved = false;
        const auto restore = [&]() {
            if (!selectorMoved) return true;
            std::string restoreError;
            std::string restored;
            const bool ok = _ops.writeEnumeration("UserOutputSelector", originalSelector, &restoreError)
                && _ops.readEnumeration("UserOutputSelector", &restored, &restoreError)
                && restored == originalSelector;
            if (!ok && selectorRestored) *selectorRestored = false;
            return ok;
        };
        try {
            if (originalSelector != "UserOutput0") {
                std::string writeError;
                selectorMoved = true;
                std::string selected;
                const bool selectedValue = _ops.writeEnumeration("UserOutputSelector", "UserOutput0", &writeError)
                    && _ops.readEnumeration("UserOutputSelector", &selected, &writeError)
                    && selected == "UserOutput0";
                if (!selectedValue) {
                    const bool restored = restore();
                    return fail("Could not select UserOutput0; the light was not changed: "
                        + writeError + (restored ? std::string()
                                                  : ". UserOutputSelector could not be restored."));
                }
            }
            std::int64_t current = 0;
            if (!_ops.readInteger("UserOutputValue", &current, &readError)) {
                const bool restored = restore();
                return fail("Could not read UserOutputValue; the light was not changed: "
                    + readError + (restored ? std::string()
                                              : ". UserOutputSelector could not be restored."));
            }
            std::string writeError;
            if (!_ops.writeInteger("UserOutputValue", desired ? 1 : 0, &writeError)) {
                std::int64_t readbackValue = 0;
                std::string readbackError;
                if (_ops.readInteger("UserOutputValue", &readbackValue, &readbackError)) {
                    if (actual) *actual = readbackValue != 0;
                    if (actualKnown) *actualKnown = true;
                }
                const bool restored = restore();
                return fail("Writing UserOutputValue failed: " + writeError
                    + (restored ? std::string() : ". UserOutputSelector could not be restored."));
            }
            std::int64_t readbackValue = 0;
            if (!_ops.readInteger("UserOutputValue", &readbackValue, &readError)) {
                const bool restored = restore();
                return fail("Could not read back UserOutputValue after writing: " + readError
                    + (restored ? std::string() : ". UserOutputSelector could not be restored."));
            }
            if (actual) *actual = readbackValue != 0;
            if (actualKnown) *actualKnown = true;
            if (!restore())
                return fail("The light readback is available, but UserOutputSelector could not be restored.");
            if ((readbackValue != 0) != desired)
                return fail("UserOutputValue did not retain the requested light state.");
            return true;
        } catch (...) {
            static_cast<void>(restore());
            throw;
        }
    }

private:
    struct SelectorSpec {
        const char* id;
        const char* label;
        const char* compactLabel;
        const char* selectorValue;
        PanelObservationTone toneWhenTrue;
    };

    static const PanelFeatureInfo* find(const std::map<std::string, PanelFeatureInfo>& metadata,
                                        const std::string& name)
    {
        const auto found = metadata.find(name);
        return found == metadata.end() ? nullptr : &found->second;
    }

    static bool readable(const PanelFeatureInfo& info)
    {
        return info.access == FeatureAccess::ReadOnly || info.access == FeatureAccess::ReadWrite;
    }

    static bool writable(const PanelFeatureInfo& info)
    {
        return info.access == FeatureAccess::ReadWrite || info.access == FeatureAccess::WriteOnly;
    }

    static bool integerLike(const PanelFeatureInfo& info)
    {
        return info.type == FeatureType::Integer || info.type == FeatureType::Boolean;
    }

    static PanelObservationEntry baseEntry(PanelObservationKind kind, const char* id, const char* label,
                                           const char* source, PanelObservationTone tone,
                                           PanelObservationPlacement placement)
    {
        PanelObservationEntry entry;
        entry.id = id;
        entry.label = label;
        entry.sourceFeature = source;
        entry.kind = kind;
        entry.tone = tone;
        entry.placement = placement;
        entry.supported = true;
        return entry;
    }

    static void unavailable(PanelObservationEntry& entry, std::string reason)
    {
        entry.available = false;
        entry.value.reset();
        entry.stateLabel.clear();
        entry.unavailableReason = std::move(reason);
    }

    [[nodiscard]] bool readInteger(const std::string& name, std::int64_t* value,
                                   std::string* error) const
    {
        return _ops.readInteger && _ops.readInteger(name, value, error);
    }

    void readDirectBooleans(const std::map<std::string, PanelFeatureInfo>& metadata,
                            PanelObservation* output, const bool recordingPhase) const
    {
        struct Spec {
            const char* id;
            const char* label;
            const char* compactLabel;
            const char* source;
            PanelObservationTone tone;
            bool attentionWhenFalse;
            const char* stateWhenTrue;
            const char* stateWhenFalse;
        };
        static constexpr std::array<const Spec, 3> specs{{
            {"stage-initialized", "Stage Initialized", "Stage Init", "StageInitialized",
             PanelObservationTone::Positive, true, "Ready", "Required"},
            {"stage-motion", "Stage Motion", "Motion", "StageInMotion",
             PanelObservationTone::Active, false, "Moving", "Stopped"},
            {"recording-active", "Recording Active", "Recording", "RecordingActive",
             PanelObservationTone::Active, false, "Active", "Off"},
        }};
        const Spec* const activeSpecs = recordingPhase ? &specs[2] : &specs[0];
        const std::size_t activeCount = recordingPhase ? 1 : 2;
        for (std::size_t specIndex = 0; specIndex < activeCount; ++specIndex) {
            const Spec& spec = activeSpecs[specIndex];
            const PanelFeatureInfo* info = find(metadata, spec.source);
            if (!info) continue;
            PanelObservationEntry entry = baseEntry(PanelObservationKind::Boolean, spec.id, spec.label,
                spec.source, spec.tone, PanelObservationPlacement::Indicator);
            entry.compactLabel = spec.compactLabel;
            if (!integerLike(*info)) {
                unavailable(entry, "The feature type is not a boolean state.");
            } else if (!readable(*info)) {
                unavailable(entry, "The feature is not readable.");
            } else {
                std::int64_t value = 0;
                std::string error;
                if (!readInteger(spec.source, &value, &error)) {
                    unavailable(entry, error.empty() ? "The feature value could not be read." : error);
                } else {
                    entry.available = true;
                    entry.value = value != 0;
                    entry.stateLabel = value != 0 ? spec.stateWhenTrue : spec.stateWhenFalse;
                    if (spec.attentionWhenFalse && value == 0)
                        entry.tone = PanelObservationTone::Attention;
                }
            }
            if (!entry.available) entry.tone = PanelObservationTone::Neutral;
            output->entries.push_back(std::move(entry));
        }

        const PanelFeatureInfo* position = recordingPhase ? nullptr : find(metadata, "Position");
        if (position) {
            PanelObservationEntry entry = baseEntry(PanelObservationKind::Float, "position", "Position",
                "Position", PanelObservationTone::Neutral, PanelObservationPlacement::Telemetry);
            if (position->type != FeatureType::Float) {
                unavailable(entry, "The feature type is not a float position.");
            } else if (!readable(*position)) {
                unavailable(entry, "The feature is not readable.");
            } else {
                double value = 0.0;
                std::string error;
                if (!_ops.readFloat || !_ops.readFloat("Position", &value, &error)
                    || !std::isfinite(value)) {
                    unavailable(entry, error.empty() ? "The feature value could not be read." : error);
                } else {
                    entry.available = true;
                    entry.value = value;
                    entry.compactLabel = "Stage";
                    entry.unit = panelUnitFromDescription(position->description);
                }
            }
            output->entries.push_back(std::move(entry));
        }
    }

    void readSelectorGroup(const std::map<std::string, PanelFeatureInfo>& metadata,
                           PanelObservation* output, const char* selectorFeature,
                           const char* statusFeature, const std::vector<SelectorSpec>& specs) const
    {
        const PanelFeatureInfo* selectorInfo = find(metadata, selectorFeature);
        const PanelFeatureInfo* statusInfo = find(metadata, statusFeature);
        if (!selectorInfo || !statusInfo) return;
        std::vector<PanelObservationEntry> entries;
        entries.reserve(specs.size());
        const auto makeEntry = [&](const SelectorSpec& spec) {
            PanelObservationEntry entry = baseEntry(PanelObservationKind::Boolean, spec.id, spec.label,
                statusFeature, spec.toneWhenTrue, PanelObservationPlacement::Indicator);
            entry.compactLabel = spec.compactLabel;
            return entry;
        };
        if (selectorInfo->type != FeatureType::Enumeration || !integerLike(*statusInfo)
            || !readable(*selectorInfo) || !readable(*statusInfo)) {
            for (const auto& spec : specs) {
                PanelObservationEntry entry = makeEntry(spec);
                entry.tone = PanelObservationTone::Neutral;
                unavailable(entry, "The selector status features are not readable.");
                entries.push_back(std::move(entry));
            }
            output->entries.insert(output->entries.end(),
                std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
            return;
        }
        std::string original;
        std::string error;
        if (!_ops.readEnumeration || !_ops.readEnumeration(selectorFeature, &original, &error)) {
            for (const auto& spec : specs) {
                PanelObservationEntry entry = makeEntry(spec);
                entry.tone = PanelObservationTone::Neutral;
                unavailable(entry, error.empty() ? "The selector could not be read." : error);
                entries.push_back(std::move(entry));
            }
            output->entries.insert(output->entries.end(),
                std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
            return;
        }
        std::string current = original;
        bool moveAttempted = false;
        bool restoreFailed = false;
        try {
            for (const auto& spec : specs) {
                PanelObservationEntry entry = makeEntry(spec);
                std::string stepError;
                bool ready = true;
                if (current != spec.selectorValue) {
                    moveAttempted = true;
                    if (!_ops.writeEnumeration(selectorFeature, spec.selectorValue, &stepError)) {
                        ready = false;
                    } else {
                        std::string selected;
                        if (!_ops.readEnumeration(selectorFeature, &selected, &stepError)
                            || selected != spec.selectorValue) {
                            ready = false;
                            if (!stepError.empty())
                                stepError += ": ";
                            stepError += "the selector did not retain the requested value";
                            current = selected;
                        } else {
                            current = spec.selectorValue;
                        }
                    }
                }
                if (!ready) {
                    entry.tone = PanelObservationTone::Neutral;
                    unavailable(entry, stepError.empty()
                        ? "The selector could not be changed." : stepError);
                } else {
                    std::int64_t value = 0;
                    if (!readInteger(statusFeature, &value, &stepError)) {
                        entry.tone = PanelObservationTone::Neutral;
                        unavailable(entry, stepError.empty()
                            ? "The status value could not be read." : stepError);
                    } else {
                        entry.available = true;
                        entry.value = value != 0;
                        entry.stateLabel = spec.toneWhenTrue == PanelObservationTone::Attention
                            ? (value != 0 ? "Waiting" : "No")
                            : (value != 0 ? "Active" : "Off");
                        if (value == 0) entry.tone = PanelObservationTone::Neutral;
                    }
                }
                entries.push_back(std::move(entry));
            }
        } catch (...) {
            if (moveAttempted && current != original) {
                std::string restoreError;
                _ops.writeEnumeration(selectorFeature, original, &restoreError);
            }
            throw;
        }
        if (moveAttempted && current != original) {
            std::string restoreError;
            std::string restored;
            if (!_ops.writeEnumeration(selectorFeature, original, &restoreError)
                || !_ops.readEnumeration(selectorFeature, &restored, &restoreError)
                || restored != original) {
                restoreFailed = true;
            }
        }
        if (restoreFailed) {
            output->selectorRestoreFailed = true;
            for (auto& entry : entries) {
                entry.tone = PanelObservationTone::Neutral;
                unavailable(entry, "The selector could not be restored; the sample is invalid.");
            }
        }
        output->entries.insert(output->entries.end(),
            std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
    }

    void readTemperature(const std::map<std::string, PanelFeatureInfo>& metadata,
                         PanelObservation* output) const
    {
        const PanelFeatureInfo* info = find(metadata, "DeviceTemperature");
        if (!info) return;
        PanelObservationEntry entry = baseEntry(PanelObservationKind::Float, "temperature",
            "Temperature", "DeviceTemperature", PanelObservationTone::Neutral,
            PanelObservationPlacement::Telemetry);
        entry.icon = "thermometer";
        // No compact caption: the loaded glyph itself carries the label, while
        // the full Temperature label stays in the tooltip/accessible text.
        if (info->type != FeatureType::Float) {
            unavailable(entry, "The feature type is not a float temperature.");
            output->entries.push_back(std::move(entry));
            return;
        }
        if (!readable(*info)) {
            unavailable(entry, "The feature is not readable.");
            output->entries.push_back(std::move(entry));
            return;
        }
        double value = 0.0;
        std::string error;
        if (!_ops.readFloat || !_ops.readFloat("DeviceTemperature", &value, &error)
            || !std::isfinite(value)) {
            // A supported node whose read transiently fails stays an explicit Unknown.
            unavailable(entry, error.empty() ? "The feature value could not be read." : error);
            output->entries.push_back(std::move(entry));
            return;
        }
        entry.unit = panelUnitFromDescription(info->description);
        const PanelFeatureInfo* selector = find(metadata, "DeviceTemperatureSelector");
        bool sensorVerified = false;
        if (selector && selector->type == FeatureType::Enumeration && readable(*selector)
            && _ops.readEnumeration) {
            std::string selected;
            std::string selectorError;
            if (_ops.readEnumeration("DeviceTemperatureSelector", &selected, &selectorError)
                && !selected.empty()) {
                entry.label = "Temperature (" + selected + ")";
                entry.sourceFeature = "DeviceTemperatureSelector";
                sensorVerified = true;
            } else {
                unavailable(entry, selectorError.empty()
                    ? "The temperature sensor selector could not be read." : selectorError);
                output->entries.push_back(std::move(entry));
                return;
            }
        }
        // Without a selector the value is only displayable when the description
        // itself verifies the unit; an unverified mapping stays hidden.
        if (!sensorVerified && entry.unit.empty()) return;
        entry.available = true;
        entry.value = value;
        output->entries.push_back(std::move(entry));
    }

    void readLightEntry(const std::map<std::string, PanelFeatureInfo>& metadata,
                        PanelObservation* output) const
    {
        const PanelFeatureInfo* controller = find(metadata, "LightControllerSelector");
        const PanelFeatureInfo* source = find(metadata, "LightControllerSource");
        const PanelFeatureInfo* selector = find(metadata, "UserOutputSelector");
        const PanelFeatureInfo* value = find(metadata, "UserOutputValue");
        if (!controller || !source || !selector || !value) return;
        PanelObservationEntry entry = baseEntry(PanelObservationKind::Boolean, kLightEntryId,
            "Light", "UserOutputValue", PanelObservationTone::Active,
            PanelObservationPlacement::ActionState);
        const auto refuse = [&entry](std::string reason) {
            entry.tone = PanelObservationTone::Neutral;
            unavailable(entry, std::move(reason));
        };
        if (controller->type != FeatureType::Enumeration || source->type != FeatureType::Enumeration
            || selector->type != FeatureType::Enumeration || !integerLike(*value)
            || !readable(*controller) || !readable(*source) || !readable(*selector) || !writable(*selector)
            || !readable(*value) || !writable(*value)) {
            refuse("The light route is not readable and writable.");
            output->entries.push_back(std::move(entry));
            return;
        }
        std::string selected;
        std::string error;
        if (!_ops.readEnumeration("LightControllerSelector", &selected, &error)) {
            refuse(error.empty() ? "LightControllerSelector could not be read." : error);
        } else if (selected != "LightController0") {
            refuse("Light is routed through " + selected + ", not LightController0.");
        } else if (!_ops.readEnumeration("LightControllerSource", &selected, &error)) {
            refuse(error.empty() ? "LightControllerSource could not be read." : error);
        } else if (selected != "UserOutput0") {
            refuse("LightController0 is driven by " + selected + ", not UserOutput0.");
        } else if (!_ops.readEnumeration("UserOutputSelector", &selected, &error)) {
            refuse(error.empty() ? "UserOutputSelector could not be read." : error);
        } else if (selected != "UserOutput0") {
            refuse("UserOutput0 is not the selected output.");
        } else {
            std::int64_t output = 0;
            if (!readInteger("UserOutputValue", &output, &error)) {
                refuse(error.empty() ? "UserOutputValue could not be read." : error);
            } else {
                entry.available = true;
                entry.value = output != 0;
                if (output == 0) entry.tone = PanelObservationTone::Neutral;
            }
        }
        output->entries.push_back(std::move(entry));
    }

    PanelSdkOps _ops;
};

} // namespace heliotis::internal
