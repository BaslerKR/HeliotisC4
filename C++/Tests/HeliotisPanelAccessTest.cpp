#include "Internal/HeliotisPanelAccess.h"

#include <iostream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace heliotis;
using namespace heliotis::internal;

int failures = 0;

void require(const bool condition, const char* message)
{
    if (condition) return;
    ++failures;
    std::cerr << "FAILED: " << message << '\n';
}

/** Scripted SDK surface; records every selector move and value write. */
struct FakeSdk {
    std::map<std::string, PanelFeatureInfo> metadata;
    std::map<std::string, std::int64_t> integers;
    std::map<std::string, double> floats;
    std::map<std::string, std::string> enumerations;
    std::vector<std::pair<std::string, std::string>> enumerationWrites;
    std::vector<std::pair<std::string, std::int64_t>> integerWrites;
    std::set<std::string> failReadIntegers;
    std::set<std::string> failReadEnumerations;
    std::set<std::string> failWriteEnumerations;
    std::string failRestoreTo;
    /** Values whose write reports success without applying (readback lie). */
    std::set<std::string> lieWrites;

    PanelSdkOps ops()
    {
        PanelSdkOps result;
        result.readInteger = [this](const std::string& name, std::int64_t* value, std::string* error) {
            if (failReadIntegers.count(name) != 0) {
                if (error) *error = "read refused";
                return false;
            }
            const auto found = integers.find(name);
            if (found == integers.end()) {
                if (error) *error = "missing";
                return false;
            }
            *value = found->second;
            return true;
        };
        result.readFloat = [this](const std::string& name, double* value, std::string* error) {
            const auto found = floats.find(name);
            if (found == floats.end()) {
                if (error) *error = "missing";
                return false;
            }
            *value = found->second;
            return true;
        };
        result.readEnumeration = [this](const std::string& name, std::string* value, std::string* error) {
            if (failReadEnumerations.count(name) != 0) {
                if (error) *error = "read refused";
                return false;
            }
            const auto found = enumerations.find(name);
            if (found == enumerations.end()) {
                if (error) *error = "missing";
                return false;
            }
            *value = found->second;
            return true;
        };
        result.writeInteger = [this](const std::string& name, const std::int64_t value, std::string*) {
            integerWrites.emplace_back(name, value);
            integers[name] = value;
            return true;
        };
        result.writeEnumeration = [this](const std::string& name, const std::string& value,
                                         std::string* error) {
            enumerationWrites.emplace_back(name, value);
            if (lieWrites.count(value) != 0) return true;
            if (failWriteEnumerations.count(value) != 0 || value == failRestoreTo) {
                if (error) *error = "write refused";
                return false;
            }
            enumerations[name] = value;
            return true;
        };
        result.metadata = [this](std::map<std::string, PanelFeatureInfo>* output, std::string*) {
            *output = metadata;
            return true;
        };
        return result;
    }
};

PanelFeatureInfo info(const FeatureType type, const FeatureAccess access, const char* description = "")
{
    PanelFeatureInfo result;
    result.type = type;
    result.access = access;
    result.description = description;
    return result;
}

FakeSdk completeSdk()
{
    FakeSdk sdk;
    sdk.metadata["StageInitialized"] = info(FeatureType::Integer, FeatureAccess::ReadOnly);
    sdk.metadata["StageInMotion"] = info(FeatureType::Boolean, FeatureAccess::ReadOnly);
    sdk.metadata["Position"] = info(FeatureType::Float, FeatureAccess::ReadOnly,
                                     "Current position [mm] of the stage.");
    sdk.metadata["DeviceTemperature"] = info(FeatureType::Float, FeatureAccess::ReadOnly,
                                              "Device temperature in degrees Celsius (C).");
    sdk.metadata["DeviceTemperatureSelector"] = info(FeatureType::Enumeration, FeatureAccess::ReadWrite);
    sdk.metadata["LightControllerSelector"] = info(FeatureType::Enumeration, FeatureAccess::ReadOnly);
    sdk.metadata["LightControllerSource"] = info(FeatureType::Enumeration, FeatureAccess::ReadOnly);
    sdk.metadata["UserOutputSelector"] = info(FeatureType::Enumeration, FeatureAccess::ReadWrite);
    sdk.metadata["UserOutputValue"] = info(FeatureType::Boolean, FeatureAccess::ReadWrite);
    sdk.metadata["AcquisitionStatusSelector"] = info(FeatureType::Enumeration, FeatureAccess::ReadWrite);
    sdk.metadata["AcquisitionStatus"] = info(FeatureType::Integer, FeatureAccess::ReadOnly);
    sdk.metadata["RecordingActive"] = info(FeatureType::Integer, FeatureAccess::ReadOnly);
    sdk.metadata["TransferStatusSelector"] = info(FeatureType::Enumeration, FeatureAccess::ReadWrite);
    sdk.metadata["TransferStatus"] = info(FeatureType::Integer, FeatureAccess::ReadOnly);
    sdk.integers["StageInitialized"] = 1;
    sdk.integers["StageInMotion"] = 0;
    sdk.integers["RecordingActive"] = 0;
    sdk.integers["UserOutputValue"] = 0;
    sdk.floats["Position"] = -0.95;
    sdk.floats["DeviceTemperature"] = 36.2;
    sdk.enumerations["DeviceTemperatureSelector"] = "Mainboard";
    sdk.enumerations["LightControllerSelector"] = "LightController0";
    sdk.enumerations["LightControllerSource"] = "UserOutput0";
    sdk.enumerations["UserOutputSelector"] = "UserOutput0";
    sdk.enumerations["AcquisitionStatusSelector"] = "FrameActive";
    sdk.enumerations["TransferStatusSelector"] = "Streaming";
    // AcquisitionStatus reads depend on the selector cursor; the fake serves FrameActive=1.
    sdk.integers["AcquisitionStatus"] = 1;
    sdk.integers["TransferStatus"] = 0;
    return sdk;
}

const PanelObservationEntry* findEntry(const PanelObservation& sample, const std::string& id)
{
    for (const auto& entry : sample.entries)
        if (entry.id == id) return &entry;
    return nullptr;
}

bool wroteEnum(const FakeSdk& sdk, const std::string& name, const std::string& value)
{
    for (const auto& write : sdk.enumerationWrites)
        if (write.first == name && write.second == value) return true;
    return false;
}

} // namespace

int main()
{
    // Unit extraction accepts only genuine description tokens.
    require(panelUnitFromDescription("Current position [mm] of the stage.") == "mm",
            "A bracketed description token must become the unit.");
    require(panelUnitFromDescription("Device temperature in degrees Celsius (C).") == "C",
            "The degrees parenthetical must become the temperature unit.");
    require(panelUnitFromDescription("A plain description without units.").empty(),
            "A description without a unit token must stay empty.");

    // Happy-path sample: direct flags, selector groups with restoration, temperature
    // at the current selector without moving it, and the light route.
    {
        FakeSdk sdk = completeSdk();
        const HeliotisPanelAccess access(sdk.ops());
        PanelObservation sample;
        std::string error;
        require(access.readObservation(&sample, &error), "A complete device must sample successfully.");
        require(!sample.selectorRestoreFailed, "A clean sample must not report a restore failure.");
        const auto* initialized = findEntry(sample, "stage-initialized");
        require(initialized && initialized->available && initialized->value
                    && std::get<bool>(*initialized->value)
                    && initialized->tone == PanelObservationTone::Positive,
                "StageInitialized=1 must read as a positive initialized state.");
        const auto* position = findEntry(sample, "position");
        require(position && position->available && position->unit == "mm",
                "Position must carry the device description unit.");
        const auto* temperature = findEntry(sample, "temperature");
        require(temperature && temperature->available && temperature->unit == "C"
                    && temperature->label == "Temperature (Mainboard)",
                "Temperature must use the currently selected sensor and its unit.");
        require(!wroteEnum(sdk, "DeviceTemperatureSelector", "Processor")
                    && !wroteEnum(sdk, "DeviceTemperatureSelector", "Optic"),
                "Sampling temperature must never move the sensor selector.");
        const auto* frameActive = findEntry(sample, "frame-active");
        require(frameActive && frameActive->available && frameActive->value
                    && std::get<bool>(*frameActive->value),
                "FrameActive must read through its selector transaction.");
        require(sdk.enumerations["AcquisitionStatusSelector"] == "FrameActive",
                "The acquisition selector must be restored to its original cursor.");
        const auto* light = findEntry(sample, "light");
        require(light && light->available && light->value && !std::get<bool>(*light->value),
                "A compatible UserOutput0 route must report the actual output state.");
    }

    // A failed status read still restores the selector.
    {
        FakeSdk sdk = completeSdk();
        sdk.failReadIntegers.insert("AcquisitionStatus");
        const HeliotisPanelAccess access(sdk.ops());
        PanelObservation sample;
        std::string error;
        require(access.readObservation(&sample, &error), "A partial failure must keep the sample.");
        const auto* frameWait = findEntry(sample, "frame-wait");
        require(frameWait && !frameWait->available && !frameWait->value,
                "A failed status read must stay unknown, never a false state.");
        require(sdk.enumerations["AcquisitionStatusSelector"] == "FrameActive",
                "The selector must be restored after a failed read.");
    }

    // A failed restore invalidates the selector group.
    {
        FakeSdk sdk = completeSdk();
        sdk.failRestoreTo = "FrameActive";
        const HeliotisPanelAccess access(sdk.ops());
        PanelObservation sample;
        std::string error;
        require(access.readObservation(&sample, &error), "A restore failure must keep the sample shape.");
        require(sample.selectorRestoreFailed, "A restore failure must invalidate the sample.");
        const auto* frameWait = findEntry(sample, "frame-wait");
        require(frameWait && !frameWait->available && !frameWait->value && frameWait->stateLabel.empty(),
                "Entries of a failed-restore group must be dropped to unknown without a state word.");
    }

    // Unsupported features are omitted; an incompatible light route is unavailable.
    {
        FakeSdk sdk = completeSdk();
        sdk.metadata.erase("DeviceTemperature");
        sdk.enumerations["LightControllerSource"] = "Line1";
        const HeliotisPanelAccess access(sdk.ops());
        PanelObservation sample;
        std::string error;
        require(access.readObservation(&sample, &error), "Missing features must not fail the sample.");
        require(!findEntry(sample, "temperature"), "An unsupported temperature must be hidden.");
        const auto* light = findEntry(sample, "light");
        require(light && !light->available && !light->value
                    && light->unavailableReason.find("UserOutput0") != std::string::npos,
                "An incompatible light route must be unavailable with its reason.");
    }

    // Light write: selector move, flip, readback and restore in one transaction.
    {
        FakeSdk sdk = completeSdk();
        sdk.enumerations["UserOutputSelector"] = "Line1";
        const HeliotisPanelAccess access(sdk.ops());
        bool actual = false;
        bool known = false;
        std::string error;
        require(access.setLightOutput(true, &actual, &known, &error),
                "A compatible route must accept the light write.");
        require(known && actual, "The light write must return the confirmed readback.");
        require(sdk.integerWrites.size() == 1 && sdk.integerWrites.front().second == 1,
                "The light write must flip the actual output bit exactly once.");
        require(sdk.enumerations["UserOutputSelector"] == "Line1",
                "The output selector must be restored after the light write.");
    }

    // Unknown output refuses the write; only the restore may move the selector.
    {
        FakeSdk sdk = completeSdk();
        sdk.enumerations["UserOutputSelector"] = "Line1";
        sdk.failReadIntegers.insert("UserOutputValue");
        const HeliotisPanelAccess access(sdk.ops());
        bool actual = false;
        bool known = true;
        std::string error;
        require(!access.setLightOutput(true, &actual, &known, &error),
                "An unreadable output must refuse the write.");
        require(!known, "An unreadable output must not claim a readback.");
        require(sdk.integerWrites.empty(), "Unknown output must never lead to a blind write.");
        require(sdk.enumerations["UserOutputSelector"] == "Line1",
                "The selector must be restored after a refused write.");
    }

    // A selector write that reports success without retaining its value is verified by readback.
    {
        FakeSdk sdk = completeSdk();
        sdk.lieWrites.insert("FrameTriggerWait");
        const HeliotisPanelAccess access(sdk.ops());
        PanelObservation sample;
        std::string error;
        require(access.readObservation(&sample, &error), "A lying selector write must keep the sample.");
        const auto* frameWait = findEntry(sample, "frame-wait");
        require(frameWait && !frameWait->available && !frameWait->value,
                "A selector that did not retain its value must read unknown.");
        require(sdk.enumerations["AcquisitionStatusSelector"] == "FrameActive",
                "The selector must be restored after a lying write.");
        require(!sample.selectorRestoreFailed, "A verified restore must not invalidate the sample.");
    }

    // A read-only light output gates both the entry and the write.
    {
        FakeSdk sdk = completeSdk();
        sdk.metadata["UserOutputValue"] = info(FeatureType::Boolean, FeatureAccess::ReadOnly);
        const HeliotisPanelAccess access(sdk.ops());
        PanelObservation sample;
        std::string error;
        require(access.readObservation(&sample, &error), "A read-only output must keep the sample.");
        const auto* light = findEntry(sample, "light");
        require(light && !light->available && !light->value
                    && light->unavailableReason.find("writable") != std::string::npos,
                "A read-only output must not advertise a fresh switch state.");
        bool actual = false;
        bool known = false;
        require(!access.setLightOutput(true, &actual, &known, &error),
                "A read-only output must refuse the write.");
        require(sdk.integerWrites.empty(), "A refused read-only route must not write.");
    }

    // Temperature mapping: a failed selector read stays Unknown; a selector-less
    // device without a description unit hides the value entirely.
    {
        FakeSdk sdk = completeSdk();
        sdk.failReadEnumerations.insert("DeviceTemperatureSelector");
        const HeliotisPanelAccess access(sdk.ops());
        PanelObservation sample;
        std::string error;
        require(access.readObservation(&sample, &error), "A failed sensor read must keep the sample.");
        const auto* temperature = findEntry(sample, "temperature");
        require(temperature && !temperature->available && !temperature->value,
                "An unreadable sensor selector must read unknown, not a guessed sensor.");
    }
    {
        FakeSdk sdk = completeSdk();
        sdk.metadata.erase("DeviceTemperatureSelector");
        sdk.metadata["DeviceTemperature"] = info(FeatureType::Float, FeatureAccess::ReadOnly,
                                                  "Measured inside the device.");
        const HeliotisPanelAccess access(sdk.ops());
        PanelObservation sample;
        std::string error;
        require(access.readObservation(&sample, &error), "A selector-less device must keep the sample.");
        require(!findEntry(sample, "temperature"),
                "A selector-less temperature without a verified unit must be hidden.");
    }

    // An incompatible route refuses before any write.
    {
        FakeSdk sdk = completeSdk();
        sdk.enumerations["LightControllerSelector"] = "LightController1";
        const HeliotisPanelAccess access(sdk.ops());
        bool actual = false;
        bool known = false;
        std::string error;
        require(!access.setLightOutput(true, &actual, &known, &error),
                "A foreign light controller must refuse the write.");
        require(sdk.integerWrites.empty() && sdk.enumerationWrites.empty(),
                "A refused route must not move any selector.");
    }

    if (failures != 0) {
        std::cerr << failures << " panel access check(s) failed.\n";
        return 1;
    }
    std::cout << "All panel access checks passed.\n";
    return 0;
}
