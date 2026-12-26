#include "HeliotisC4System.h"
#include "Internal/HeliotisAcquisitionPolicy.h"
#include "Internal/HeliotisConnectionWatch.h"
#include "Internal/HeliotisPanelAccess.h"
#include "Internal/HeliotisPartFit.h"
#include "Internal/HeliotisFeatureFloat.h"
#include "Internal/C4UtilitySdkRuntime.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace heliotis {

namespace {

std::string lastSdkError()
{
    const char* error = C4Hdl_getLastError();
    return error ? std::string(error) : std::string("Unknown C4Utility error.");
}

std::string operationError(const char* operation, const C4HDL_ERROR result)
{
    return std::string(operation) + " returned C4Utility code "
        + std::to_string(static_cast<long long>(result)) + ": " + lastSdkError();
}

bool checkBufferOperation(
    const C4HDL_ERROR result,
    const char* operation,
    std::string* errorMessage)
{
    if (result == C4HDL_ERR_SUCCESS) return true;
    if (errorMessage) *errorMessage = operationError(operation, result);
    return false;
}

enum class SampleStorage {
    Uint16,
    Float64,
};

/**
 * Reads one part through the SDK's byte-capacity C API.
 *
 * @param expectedBytes Receive capacity to offer first; the SDK-required size is used on retry.
 * @param storage Receives the bytes as whole `Sample` elements; a trailing partial sample is kept.
 * @param reportedBeyondBuffer Set to the SDK-reported byte count when it exceeds the buffer
 *        offered; only the offered bytes are trusted, so the read never extends past the buffer.
 * @return Bytes delivered, or no value when the SDK delivered nothing or failed.
 */
template <typename Sample, typename Reader>
std::optional<std::uint32_t> copyBufferPartBytes(
    const std::uint32_t expectedBytes,
    const char* operation,
    Reader&& reader,
    std::vector<Sample>* storage,
    std::uint32_t* reportedBeyondBuffer,
    std::string* errorMessage)
{
    std::uint32_t capacity = expectedBytes;
    for (int attempt = 0; attempt != 2; ++attempt) {
        const auto allocatedSamples = (static_cast<std::uint64_t>(capacity) + sizeof(Sample) - 1)
            / sizeof(Sample);
        if (allocatedSamples == 0 || allocatedSamples > (std::numeric_limits<std::size_t>::max)()) {
            if (errorMessage) *errorMessage = std::string(operation) + " returned an unsupported byte capacity.";
            return std::nullopt;
        }
        storage->resize(static_cast<std::size_t>(allocatedSamples));
        const C4HDL_ERROR result = reader(storage->data(), &capacity);
        if (result == C4HDL_ERR_SUCCESS) {
            if (capacity == 0) {
                if (errorMessage) *errorMessage = std::string(operation) + " returned zero bytes.";
                return std::nullopt;
            }
            const std::uint64_t offeredBytes = allocatedSamples * sizeof(Sample);
            if (capacity > offeredBytes) {
                if (reportedBeyondBuffer) *reportedBeyondBuffer = capacity;
                capacity = static_cast<std::uint32_t>(offeredBytes);
            }
            storage->resize(static_cast<std::size_t>((static_cast<std::uint64_t>(capacity) + sizeof(Sample) - 1)
                / sizeof(Sample)));
            return capacity;
        }
        if (result != C4HDL_ERR_SMALL_BUFFER || capacity == 0) {
            if (errorMessage) *errorMessage = operationError(operation, result);
            return std::nullopt;
        }
    }
    if (errorMessage) {
        *errorMessage = std::string(operation) + " still reports an insufficient buffer after retrying with the SDK-required size.";
    }
    return std::nullopt;
}

/** Queries the bytes a part holds through the C API size probe. */
template <typename Sample, typename Reader>
std::optional<std::uint32_t> queryBufferPartBytes(
    const char* operation,
    Reader&& reader,
    std::string* diagnosticMessage)
{
    std::uint32_t requiredBytes = 0;
    const C4HDL_ERROR result = reader(nullptr, &requiredBytes);
    if (result != C4HDL_ERR_SMALL_BUFFER && result != C4HDL_ERR_SUCCESS) {
        if (diagnosticMessage) *diagnosticMessage = operationError(operation, result);
        return std::nullopt;
    }
    if (requiredBytes == 0) {
        if (diagnosticMessage) *diagnosticMessage = std::string(operation) + " returned zero bytes.";
        return std::nullopt;
    }
    return requiredBytes;
}

/** Reads one part's complete dimension vector. */
bool readBufferPartDimensions(
    const C4_BUFFER buffer,
    const std::int64_t partIndex,
    std::vector<std::int64_t>* dimensions,
    std::string* diagnosticMessage)
{
    dimensions->clear();
    std::uint32_t dimensionBytes = 2 * static_cast<std::uint32_t>(sizeof(std::int64_t));
    dimensions->resize(dimensionBytes / sizeof(std::int64_t));
    C4HDL_ERROR result = C4Buf_getPartDimension(buffer, partIndex, dimensions->data(), &dimensionBytes);
    if (result == C4HDL_ERR_SMALL_BUFFER && dimensionBytes != 0) {
        const std::uint64_t roundedBytes = ((static_cast<std::uint64_t>(dimensionBytes)
            + sizeof(std::int64_t) - 1) / sizeof(std::int64_t)) * sizeof(std::int64_t);
        if (roundedBytes > (std::numeric_limits<std::uint32_t>::max)()) {
            if (diagnosticMessage) *diagnosticMessage = "C4Utility returned an excessive dimension byte count.";
            return false;
        }
        if (dimensionBytes % sizeof(std::int64_t) != 0 && diagnosticMessage) {
            *diagnosticMessage = "C4Utility returned a non-integral dimension byte count ("
                + std::to_string(dimensionBytes) + "); retrying with "
                + std::to_string(roundedBytes) + " bytes.";
        }
        dimensions->assign(static_cast<std::size_t>(roundedBytes / sizeof(std::int64_t)), 0);
        dimensionBytes = static_cast<std::uint32_t>(roundedBytes);
        result = C4Buf_getPartDimension(buffer, partIndex, dimensions->data(), &dimensionBytes);
    }
    if (result != C4HDL_ERR_SUCCESS) {
        if (diagnosticMessage) *diagnosticMessage = operationError("C4Buf_getPartDimension", result);
        return false;
    }
    if (dimensionBytes == 0) {
        if (diagnosticMessage) *diagnosticMessage = "C4Utility returned zero dimension bytes.";
        return false;
    }
    if (dimensionBytes % sizeof(std::int64_t) != 0) {
        if (diagnosticMessage && diagnosticMessage->empty()) {
            *diagnosticMessage = "C4Utility returned a non-integral dimension byte count ("
                + std::to_string(dimensionBytes) + "); using the allocated dimension slots.";
        }
    }
    const std::size_t reportedDimensionCount = static_cast<std::size_t>(
        (static_cast<std::uint64_t>(dimensionBytes) + sizeof(std::int64_t) - 1)
        / sizeof(std::int64_t));
    if (reportedDimensionCount < dimensions->size()) {
        dimensions->resize(reportedDimensionCount);
    } else if (reportedDimensionCount > dimensions->size()) {
        if (diagnosticMessage && diagnosticMessage->empty()) {
            *diagnosticMessage = "C4Utility reported more dimensions than the successful receive capacity.";
        }
        return false;
    }

    while (dimensions->size() > 1 && dimensions->back() <= 0) dimensions->pop_back();

    return !dimensions->empty();
}

bool check(const C4HDL_ERROR result, std::string* errorMessage)
{
    if (result == C4HDL_ERR_SUCCESS) return true;
    if (errorMessage) {
        *errorMessage = "C4Utility code " + std::to_string(static_cast<long long>(result))
            + ": " + lastSdkError();
    }
    return false;
}

void validateC4UtilityRootEnvironment(const std::filesystem::path& expectedRoot)
{
    const char* configuredRoot = std::getenv("C4UTILITY_ROOT");
    if (!configuredRoot || configuredRoot[0] == '\0') {
        throw std::runtime_error(
            "C4UTILITY_ROOT is not configured. The host must point it to the "
            "C4Utility runtime root with a trailing directory separator.");
    }

    const std::string configuredValue(configuredRoot);
    if (configuredValue.back() != '/' && configuredValue.back() != '\\') {
        throw std::runtime_error("C4UTILITY_ROOT must end with a directory separator.");
    }

    std::error_code equivalentError;
    const bool matchesExpectedRoot = std::filesystem::equivalent(
        expectedRoot,
        std::filesystem::path(configuredValue),
        equivalentError);
    if (!matchesExpectedRoot || equivalentError) {
        throw std::runtime_error(
            "C4UTILITY_ROOT does not match the requested C4Utility runtime root. Expected: "
            + internal::C4UtilitySdkRuntime::processRootEnvironmentValue(expectedRoot)
            + ", actual: " + configuredValue);
    }
}

class C4HandlerGuard final {
public:
    explicit C4HandlerGuard(const C4_HANDLER handler)
        : _handler(handler)
    {
    }

    ~C4HandlerGuard()
    {
        if (!_handler) return;
        try {
            C4Hdl_close(_handler);
        } catch (...) {
        }
    }

    C4HandlerGuard(const C4HandlerGuard&) = delete;
    C4HandlerGuard& operator=(const C4HandlerGuard&) = delete;

    [[nodiscard]] C4_HANDLER release() noexcept
    {
        const C4_HANDLER handler = _handler;
        _handler = nullptr;
        return handler;
    }

private:
    C4_HANDLER _handler = nullptr;
};

template <typename Reader>
std::string readSdkString(Reader&& reader, std::string* errorMessage)
{
    std::size_t size = 256;
    for (int attempt = 0; attempt != 2; ++attempt) {
        std::vector<char> buffer(size, '\0');
        const C4HDL_ERROR result = reader(buffer.data(), &size);
        if (result == C4HDL_ERR_SUCCESS) return std::string(buffer.data());
        if (result != C4HDL_ERR_SMALL_BUFFER) {
            check(result, errorMessage);
            return {};
        }
        size = std::max<std::size_t>(size + 1, 512);
    }
    if (errorMessage) *errorMessage = "C4Utility returned an invalid string buffer size.";
    return {};
}

/**
 * Serial number of one listed device, read from the interface without opening the device.
 * DeviceSelector is a selector of the producer on this computer; nothing is written to the device.
 * Empty when the producer gives no serial number.
 */
std::string listedSerialNumber(const C4_INTERFACE interfaceHandle, const std::int64_t deviceIndex)
{
    C4_FEATUREINFO* features = nullptr;
    if (C4If_getFeatureList(interfaceHandle, &features) != C4HDL_ERR_SUCCESS || !features) return {};
    const auto find = [features](const char* wanted) -> C4_FEATUREINFO {
        for (std::size_t index = 0; index < 4096 && features[index] != nullptr; ++index) {
            const C4_FEATUREINFO feature = features[index];
            std::string error;
            const std::string name = readSdkString(
                [feature](char* buffer, std::size_t* size) { return C4Ftr_getName(feature, buffer, size); },
                &error);
            if (name == wanted) return feature;
        }
        return nullptr;
    };
    const C4_FEATUREINFO selector = find("DeviceSelector");
    const C4_FEATUREINFO serial = find("DeviceSerialNumber");
    std::string result;
    if (selector && serial && C4Ftr_writeInteger(selector, deviceIndex) == C4HDL_ERR_SUCCESS) {
        std::string error;
        result = readSdkString(
            [serial](char* buffer, std::size_t* size) { return C4Ftr_readString(serial, buffer, size); },
            &error);
    }
    C4Ftr_release(features);
    return result;
}

FeatureType featureType(const Type_e value)
{
    switch (value) {
    case C4FTR_TYPE_INTEGER: return FeatureType::Integer;
    case C4FTR_TYPE_FLOAT: return FeatureType::Float;
    case C4FTR_TYPE_STRING: return FeatureType::String;
    case C4FTR_TYPE_ENUMERATION: return FeatureType::Enumeration;
    case C4FTR_TYPE_COMMAND: return FeatureType::Command;
    case C4FTR_TYPE_BOOLEAN: return FeatureType::Boolean;
    default: return FeatureType::Unknown;
    }
}

FeatureAccess featureAccess(const AccessMode_e value)
{
    switch (value) {
    case C4FTR_ACCESSMODE_NI: return FeatureAccess::NotImplemented;
    case C4FTR_ACCESSMODE_NA: return FeatureAccess::NotAvailable;
    case C4FTR_ACCESSMODE_RO: return FeatureAccess::ReadOnly;
    case C4FTR_ACCESSMODE_WO: return FeatureAccess::WriteOnly;
    case C4FTR_ACCESSMODE_RW: return FeatureAccess::ReadWrite;
    default: return FeatureAccess::Unknown;
    }
}

std::string lowerCase(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](const unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

std::string trim(std::string value)
{
    const auto first = std::find_if_not(value.begin(), value.end(), [](const unsigned char character) {
        return std::isspace(character) != 0;
    });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](const unsigned char character) {
        return std::isspace(character) != 0;
    }).base();
    return first < last ? std::string(first, last) : std::string();
}

std::vector<std::string> splitEnumEntries(const std::string& entries)
{
    std::vector<std::string> result;
    std::istringstream stream(entries);
    for (std::string entry; std::getline(stream, entry, ';');) {
        entry = trim(std::move(entry));
        if (!entry.empty()) result.push_back(std::move(entry));
    }
    return result;
}

bool isWritable(const FeatureAccess access)
{
    return access == FeatureAccess::ReadWrite || access == FeatureAccess::WriteOnly;
}

bool findFeatureMetadata(
    const C4_DEVICE device,
    const std::string& requestedName,
    FeatureType* type,
    FeatureAccess* access,
    std::string* errorMessage)
{
    C4_FEATUREINFO* featureList = nullptr;
    if (!check(C4Dev_getFeatureList(device, &featureList), errorMessage)) return false;
    if (!featureList) {
        if (errorMessage) *errorMessage = "C4Utility returned an empty feature list.";
        return false;
    }

    bool found = false;
    constexpr std::size_t maximumFeatureCount = 4096;
    for (std::size_t index = 0; index < maximumFeatureCount && featureList[index] != nullptr; ++index) {
        const C4_FEATUREINFO feature = featureList[index];
        std::string metadataError;
        const std::string name = readSdkString(
            [feature](char* buffer, std::size_t* size) { return C4Ftr_getName(feature, buffer, size); },
            &metadataError);
        if (!metadataError.empty() || name != requestedName) continue;

        Type_e sdkType = C4FTR_TYPE_UNKNOWN;
        AccessMode_e sdkAccess = C4FTR_ACCESSMODE_UNKNOWN;
        if (C4Ftr_getType(feature, &sdkType) != C4HDL_ERR_SUCCESS
            || C4Ftr_getAccessMode(feature, &sdkAccess) != C4HDL_ERR_SUCCESS) {
            if (errorMessage) *errorMessage = lastSdkError();
            break;
        }
        if (type) *type = featureType(sdkType);
        if (access) *access = featureAccess(sdkAccess);
        found = true;
        break;
    }
    C4Ftr_release(featureList);
    if (!found && errorMessage && errorMessage->empty()) {
        *errorMessage = "Heliotis feature is not available: " + requestedName;
    }
    return found;
}

/** Reads an enumeration while preserving the SDK error separately from its value. */
bool readDeviceEnumerationValue(
    const C4_DEVICE device,
    const char* name,
    std::string* value,
    std::string* errorMessage)
{
    std::string error;
    const std::string readValue = readSdkString(
        [device, name](char* buffer, std::size_t* size) {
            return C4Dev_readEnumeration(device, name, buffer, size);
        },
        &error);
    if (!error.empty()) {
        if (errorMessage) *errorMessage = std::move(error);
        return false;
    }
    if (value) *value = readValue;
    return true;
}

/** Reads a string feature for acquisition diagnostics. */
std::string readDeviceString(const C4_DEVICE device, const char* name)
{
    std::string error;
    const std::string value = readSdkString(
        [device, name](char* buffer, std::size_t* size) {
            return C4Dev_readString(device, name, buffer, size);
        },
        &error);
    return error.empty() ? value : std::string("<unavailable: ") + error + ">";
}

/** Reads an integer feature for acquisition diagnostics. */
std::string readDeviceInteger(const C4_DEVICE device, const char* name)
{
    std::int64_t value = 0;
    const C4HDL_ERROR result = C4Dev_readInteger(device, name, &value);
    return result == C4HDL_ERR_SUCCESS
        ? std::to_string(value)
        : "<unavailable: " + operationError("C4Dev_readInteger", result) + ">";
}

/** @brief Adapts the live device handle to the panel access operations. */
internal::PanelSdkOps makePanelOps(
    const C4_DEVICE device, const std::map<std::string, PanelFeatureInfo>* metadata)
{
    internal::PanelSdkOps ops;
    ops.readInteger = [device](const std::string& name, std::int64_t* value, std::string* errorMessage) {
        return check(C4Dev_readInteger(device, name.c_str(), value), errorMessage);
    };
    ops.readFloat = [device](const std::string& name, double* value, std::string* errorMessage) {
        return check(C4Dev_readFloat(device, name.c_str(), value), errorMessage);
    };
    ops.readEnumeration = [device](const std::string& name, std::string* value, std::string* errorMessage) {
        return readDeviceEnumerationValue(device, name.c_str(), value, errorMessage);
    };
    ops.writeInteger = [device](const std::string& name, const std::int64_t value, std::string* errorMessage) {
        return check(C4Dev_writeInteger(device, name.c_str(), value), errorMessage);
    };
    ops.writeEnumeration = [device](const std::string& name, const std::string& value,
                                    std::string* errorMessage) {
        return check(C4Dev_writeEnumeration(device, name.c_str(), value.c_str()), errorMessage);
    };
    ops.metadata = [metadata](std::map<std::string, PanelFeatureInfo>* output, std::string* errorMessage) {
        if (!metadata) {
            if (errorMessage) *errorMessage = "Panel feature metadata is unavailable.";
            return false;
        }
        *output = *metadata;
        return true;
    };
    return ops;
}

/** Reads immutable device identity fields so hardware and firmware changes are visible. */
DeviceIdentity readDeviceIdentity(const C4_DEVICE device)
{
    // An unavailable value stays empty: it goes into capture information, not only into a text.
    const auto read = [device](const char* name) {
        std::string error;
        const std::string value = readSdkString(
            [device, name](char* buffer, std::size_t* size) { return C4Dev_readString(device, name, buffer, size); },
            &error);
        return error.empty() ? value : std::string();
    };
    return {read("DeviceVendorName"), read("DeviceModelName"), read("DeviceSerialNumber")};
}

/**
 * Reads the free-running timestamp counter of the device, which changes nothing. No cache can
 * answer for it, so only a device that is there does.
 */
bool deviceAnswers(const C4_DEVICE device)
{
    std::int64_t ticks = 0;
    return C4Dev_readInteger(device, "Timestamp", &ticks) == C4HDL_ERR_SUCCESS;
}

using internal::TriggerSelectorState;

/** Holds every acquisition trigger gate plus the selector cursor to restore. */
struct TriggerConfigurationSnapshot final {
    bool selectorReadable = false;
    bool restoreSucceeded = true;
    std::string selectedSelector;
    TriggerSelectorState selected;
    TriggerSelectorState acquisitionStart;
    TriggerSelectorState frameStart;
    TriggerSelectorState recordingStart;
    std::string restoreError;
};

/** Reads the mode/source pair at the device's current TriggerSelector cursor. */
TriggerSelectorState readTriggerSelectorState(const C4_DEVICE device)
{
    TriggerSelectorState state;
    std::string modeError;
    std::string sourceError;
    state.modeReadable = readDeviceEnumerationValue(device, "TriggerMode", &state.mode, &modeError);
    state.sourceReadable = readDeviceEnumerationValue(device, "TriggerSource", &state.source, &sourceError);
    // Some firmware makes TriggerSource unavailable while TriggerMode is Off.
    // The source is irrelevant in that state, so a readable Off mode is enough
    // to identify the selector as a free-running/non-triggering stage.
    if (!state.modeReadable) state.error = "TriggerMode: " + modeError;
    if (!state.sourceReadable) {
        if (!state.error.empty()) state.error += "; ";
        state.error += "TriggerSource: " + sourceError;
    }
    return state;
}

/**
 * Reads the selected, AcquisitionStart, FrameStart, and RecordingStart states.
 *
 * The selector is temporarily changed only to inspect selector-dependent
 * mode/source values and is restored before the caller starts acquisition.
 */
TriggerConfigurationSnapshot readTriggerConfigurationSnapshot(const C4_DEVICE device)
{
    TriggerConfigurationSnapshot snapshot;
    std::string selectorError;
    snapshot.selectorReadable = readDeviceEnumerationValue(
        device, "TriggerSelector", &snapshot.selectedSelector, &selectorError);
    if (!snapshot.selectorReadable) {
        snapshot.selected.error = "TriggerSelector: " + selectorError;
        return snapshot;
    }

    snapshot.selected = readTriggerSelectorState(device);
    const std::string originalSelector = snapshot.selectedSelector;
    const auto readForSelector = [device](const char* selector, TriggerSelectorState* state) {
        const C4HDL_ERROR selectResult = C4Dev_writeEnumeration(device, "TriggerSelector", selector);
        if (selectResult != C4HDL_ERR_SUCCESS) {
            state->error = operationError("C4Dev_writeEnumeration(TriggerSelector)", selectResult);
            return;
        }
        *state = readTriggerSelectorState(device);
    };

    readForSelector("AcquisitionStart", &snapshot.acquisitionStart);
    readForSelector("FrameStart", &snapshot.frameStart);
    readForSelector("RecordingStart", &snapshot.recordingStart);

    const C4HDL_ERROR restoreResult = C4Dev_writeEnumeration(
        device, "TriggerSelector", originalSelector.c_str());
    if (restoreResult != C4HDL_ERR_SUCCESS) {
        snapshot.restoreSucceeded = false;
        snapshot.restoreError = operationError("C4Dev_writeEnumeration(TriggerSelector restore)", restoreResult);
    }
    return snapshot;
}

/** Formats one selector state without hiding an unavailable source. */
std::string triggerSelectorStateSummary(const TriggerSelectorState& state)
{
    if (!state.modeReadable) return "unavailable=" + state.error;
    return "mode=" + state.mode + ",source="
        + (state.sourceReadable ? state.source : "<unavailable>")
        + (!state.error.empty() ? ",detail=" + state.error : std::string());
}

/** Formats all trigger gates and selector restoration state for one log record. */
std::string triggerConfigurationSnapshotSummary(const TriggerConfigurationSnapshot& snapshot)
{
    std::ostringstream summary;
    summary << "selected=" << (snapshot.selectorReadable ? snapshot.selectedSelector : "<unavailable>")
            << " {" << triggerSelectorStateSummary(snapshot.selected) << "}"
            << ", AcquisitionStart{" << triggerSelectorStateSummary(snapshot.acquisitionStart) << "}"
            << ", FrameStart{" << triggerSelectorStateSummary(snapshot.frameStart) << "}"
            << ", RecordingStart{" << triggerSelectorStateSummary(snapshot.recordingStart) << "}";
    if (!snapshot.restoreSucceeded) summary << ", selectorRestoreFailed=" << snapshot.restoreError;
    return summary.str();
}

/** Reads one selector-dependent integer status and restores its selector cursor. */
std::string selectorStatusValue(
    const C4_DEVICE device,
    const char* selectorFeature,
    const char* statusFeature,
    const char* selectorValue)
{
    std::string originalSelector;
    std::string selectorError;
    if (!readDeviceEnumerationValue(
            device, selectorFeature, &originalSelector, &selectorError)) {
        return "<selector unavailable: " + selectorError + ">";
    }

    const bool selectorChanged = originalSelector != selectorValue;
    if (selectorChanged) {
        const C4HDL_ERROR selectResult = C4Dev_writeEnumeration(
            device, selectorFeature, selectorValue);
        if (selectResult != C4HDL_ERR_SUCCESS) {
            const std::string operation = std::string("C4Dev_writeEnumeration(")
                + selectorFeature + ")";
            return "<select failed: " + operationError(operation.c_str(), selectResult) + ">";
        }
    }

    const std::string value = readDeviceInteger(device, statusFeature);
    if (!selectorChanged) return value;

    const C4HDL_ERROR restoreResult = C4Dev_writeEnumeration(
        device, selectorFeature, originalSelector.c_str());
    if (restoreResult == C4HDL_ERR_SUCCESS) return value;
    const std::string restoreOperation = std::string("C4Dev_writeEnumeration(")
        + selectorFeature + " restore)";
    return value + " (selector restore failed: "
        + operationError(restoreOperation.c_str(), restoreResult)
        + ")";
}

/** Classifies the acquisition state reached after a terminal buffer wait. */
std::string acquisitionStallDiagnosis(const C4_DEVICE device)
{
    const std::string frameTriggerWait = selectorStatusValue(
        device, "AcquisitionStatusSelector", "AcquisitionStatus", "FrameTriggerWait");
    const std::string recordingTriggerWait = selectorStatusValue(
        device, "AcquisitionStatusSelector", "AcquisitionStatus", "RecordingTriggerWait");
    const std::string frameActive = selectorStatusValue(
        device, "AcquisitionStatusSelector", "AcquisitionStatus", "FrameActive");
    const std::string recordingActive = selectorStatusValue(
        device, "AcquisitionStatusSelector", "AcquisitionStatus", "RecordingActive");
    const std::string streaming = selectorStatusValue(
        device, "TransferStatusSelector", "TransferStatus", "Streaming");
    const std::string stageInMotion = selectorStatusValue(
        device, "StageStatusSelector", "StageStatus", "InMotion");
    const auto active = [](const std::string& value) {
        return value == "1" || value == "true" || value == "True";
    };

    if (active(frameTriggerWait)) {
        // FrameTriggerWait is also the normal state after a completed or
        // aborted frame cycle. A terminal snapshot cannot prove whether the
        // earlier TriggerSoftware command was consumed.
        return "frame-trigger-wait-after-timeout-command-consumption-unknown";
    }
    if (active(recordingTriggerWait)) {
        return "frame-start-consumed-but-recording-start-gate-not-satisfied";
    }
    if (active(streaming)) {
        return "device-streaming-but-host-buffer-not-delivered";
    }
    if (active(frameActive) || active(recordingActive)) {
        return "measurement-active-without-transfer-stream";
    }
    if (active(stageInMotion)) {
        return "stage-motion-active-without-recording";
    }
    return "device-idle-or-status-unclassified";
}

FramePartKind framePartKind(const std::string& partType)
{
    const std::string value = lowerCase(partType);
    if (value.find("surface") != std::string::npos || value.find("range") != std::string::npos) {
        return FramePartKind::Range;
    }
    if (value.find("amplitude") != std::string::npos
        || value.find("intensity") != std::string::npos
        || value.find("reflectance") != std::string::npos) {
        return FramePartKind::Intensity;
    }
    if (value.find("confidence") != std::string::npos) {
        return FramePartKind::Confidence;
    }
    return FramePartKind::Unknown;
}

bool usesFloatingPointSamples(const std::string& pixelFormat)
{
    const std::string value = lowerCase(pixelFormat);
    return value.find("float") != std::string::npos
        || value.find("32f") != std::string::npos
        || value.find("64f") != std::string::npos;
}

/** Returns the source payload bit depth without conflating SDK conversion storage. */
std::uint8_t sourceBitsPerSample(const std::string& pixelFormat)
{
    const std::string value = lowerCase(pixelFormat);
    if (value.find("mono8") != std::string::npos) return 8;
    if (value.find("mono16") != std::string::npos) return 16;
    if (value.find("32f") != std::string::npos) return 32;
    if (value.find("64f") != std::string::npos) return 64;
    return 0;
}

/** Writes and reads back one enumeration so SDK cursor/state drift is visible. */
bool writeAndVerifyEnumeration(
    const C4_DEVICE device,
    const char* name,
    const std::string& requestedValue,
    std::string* errorMessage)
{
    const C4HDL_ERROR writeResult = C4Dev_writeEnumeration(device, name, requestedValue.c_str());
    if (writeResult != C4HDL_ERR_SUCCESS) {
        if (errorMessage) *errorMessage = operationError("C4Dev_writeEnumeration", writeResult)
            + " [feature=" + name + ", requested=" + requestedValue + "]";
        return false;
    }

    std::string readback;
    std::string readError;
    if (!readDeviceEnumerationValue(device, name, &readback, &readError)) {
        if (errorMessage) *errorMessage = "Could not verify " + std::string(name)
            + "=" + requestedValue + ": " + readError;
        return false;
    }
    if (readback != requestedValue) {
        if (errorMessage) *errorMessage = "C4Utility did not retain " + std::string(name)
            + "=" + requestedValue + "; readback=" + readback + ".";
        return false;
    }
    return true;
}

/** Validates TriggerSoftware access while the cursor is FrameStart. */
bool validateFrameStartSoftwareTrigger(
    const C4_DEVICE device,
    std::string* errorMessage)
{
    std::string originalSelector;
    std::string selectorError;
    if (!readDeviceEnumerationValue(device, "TriggerSelector", &originalSelector, &selectorError)) {
        if (errorMessage) *errorMessage = "Could not read TriggerSelector before validating TriggerSoftware: "
            + selectorError;
        return false;
    }

    const bool selectorChanged = originalSelector != "FrameStart";
    if (selectorChanged) {
        const C4HDL_ERROR selectResult = C4Dev_writeEnumeration(device, "TriggerSelector", "FrameStart");
        if (selectResult != C4HDL_ERR_SUCCESS) {
            if (errorMessage) *errorMessage = operationError(
                "C4Dev_writeEnumeration(TriggerSelector=FrameStart)", selectResult);
            return false;
        }
    }

    FeatureType triggerType = FeatureType::Unknown;
    FeatureAccess triggerAccess = FeatureAccess::Unknown;
    std::string metadataError;
    const bool metadataAvailable = findFeatureMetadata(
        device, "TriggerSoftware", &triggerType, &triggerAccess, &metadataError);

    std::string restoreError;
    if (selectorChanged) {
        const C4HDL_ERROR restoreResult = C4Dev_writeEnumeration(
            device, "TriggerSelector", originalSelector.c_str());
        if (restoreResult != C4HDL_ERR_SUCCESS) {
            restoreError = operationError("C4Dev_writeEnumeration(TriggerSelector restore)", restoreResult);
        }
    }

    if (!metadataAvailable || triggerType != FeatureType::Command || !isWritable(triggerAccess)
        || !restoreError.empty()) {
        if (errorMessage) {
            if (!metadataAvailable) *errorMessage = metadataError;
            else if (triggerType != FeatureType::Command || !isWritable(triggerAccess)) {
                *errorMessage = "TriggerSoftware is not an executable FrameStart command.";
            }
            if (!restoreError.empty()) {
                if (!errorMessage->empty()) *errorMessage += "; ";
                *errorMessage += restoreError;
            }
        }
        return false;
    }
    return true;
}

/** Distinguishes the C API's generic timed wait result from an immediate fault. */
bool isLikelyTimeoutError(
    const std::string& message,
    const C4HDL_ERROR result,
    const std::chrono::milliseconds elapsed,
    const std::chrono::milliseconds requestedTimeout)
{
    const std::string value = lowerCase(message);
    if (value.find("timeout") != std::string::npos
        || value.find("timed out") != std::string::npos) {
        return true;
    }

    // The C API may expose only a generic error code for getBuffer(). Classify
    // a result that consumed the requested wait so the caller can apply the
    // software-terminal or external/stage-nonterminal timeout policy.
    const bool genericError = result == C4HDL_ERR_ERROR
        || value.empty()
        || value == "unknown c4utility error."
        || value == "error";
    constexpr auto tolerance = std::chrono::milliseconds(25);
    return genericError && elapsed + tolerance >= requestedTimeout;
}

bool readBufferString(const C4_BUFFER buffer, const char* name, std::string* value, std::string* errorMessage)
{
    std::string readError;
    const std::string result = readSdkString(
        [buffer, name](char* text, std::size_t* size) {
            return C4Buf_readString(buffer, name, text, size);
        },
        &readError);
    if (!readError.empty() || result.empty()) {
        if (errorMessage) *errorMessage = "C4Utility buffer is missing " + std::string(name) + " metadata.";
        return false;
    }
    *value = result;
    return true;
}

bool readScan3dGeometry(const C4_BUFFER buffer, Scan3dGeometry* geometry, std::string* errorMessage)
{
    if (!buffer || !geometry) return false;

    Scan3dGeometry copied;
    if (!readBufferString(buffer, "ChunkScan3dDistanceUnit", &copied.distanceUnit, errorMessage)
        || !readBufferString(buffer, "ChunkScan3dOutputMode", &copied.outputMode, errorMessage)) {
        return false;
    }

    struct AxisValues {
        const char* selector;
        double* scale;
        double* offset;
    };
    const auto readAxis = [buffer, errorMessage](const AxisValues& axis) {
        if (C4Buf_writeString(buffer, "ChunkScan3dCoordinateSelector", axis.selector) != C4HDL_ERR_SUCCESS
            || C4Buf_readFloat(buffer, "ChunkScan3dCoordinateScale", axis.scale) != C4HDL_ERR_SUCCESS
            || C4Buf_readFloat(buffer, "ChunkScan3dCoordinateOffset", axis.offset) != C4HDL_ERR_SUCCESS) {
            if (errorMessage) {
                *errorMessage = "C4Utility buffer is missing Scan3d chunk geometry for "
                    + std::string(axis.selector) + ".";
            }
            return false;
        }
        if (!std::isfinite(*axis.scale) || !std::isfinite(*axis.offset)) {
            if (errorMessage) *errorMessage = "C4Utility returned invalid Scan3d chunk geometry for "
                + std::string(axis.selector) + ".";
            return false;
        }
        return true;
    };

    const AxisValues coordinateC{"CoordinateC", &copied.zScale, &copied.zOffset};
    if (!readAxis(coordinateC)) return false;

    const std::string outputMode = lowerCase(copied.outputMode);
    if (outputMode == "rectifiedc") {
        const AxisValues coordinateA{"CoordinateA", &copied.xScale, &copied.xOffset};
        const AxisValues coordinateB{"CoordinateB", &copied.yScale, &copied.yOffset};
        if (!readAxis(coordinateA) || !readAxis(coordinateB)) return false;
    } else if (outputMode != "calibratedc") {
        if (errorMessage) *errorMessage = "C4Utility returned an unsupported Scan3d output mode: " + copied.outputMode;
        return false;
    }

    *geometry = std::move(copied);
    return true;
}

std::string readFeatureValue(const C4_FEATUREINFO feature, const FeatureType type)
{
    if (type == FeatureType::Command || type == FeatureType::Unknown) return {};
    if (type == FeatureType::Integer || type == FeatureType::Boolean) {
        std::int64_t value = 0;
        return C4Ftr_readInteger(feature, &value) == C4HDL_ERR_SUCCESS
            ? std::to_string(value)
            : std::string("<unavailable>");
    }
    if (type == FeatureType::Float) {
        double value = 0.0;
        if (C4Ftr_readFloat(feature, &value) != C4HDL_ERR_SUCCESS) return "<unavailable>";
        return internal::formatFeatureFloat(value);
    }
    std::string error;
    const std::string value = readSdkString(
        [feature, type](char* buffer, std::size_t* size) {
            return type == FeatureType::Enumeration
                ? C4Ftr_readString(feature, buffer, size)
                : C4Ftr_readString(feature, buffer, size);
        },
        &error);
    return error.empty() ? value : std::string("<unavailable>");
}

} // namespace

HeliotisC4System::HeliotisC4System(const std::string& sdkRoot, LogCallback log)
    : _log(std::move(log))
{
    if (sdkRoot.empty()) throw std::runtime_error("C4Utility SDK root is empty.");
    const auto layout = internal::C4UtilitySdkRuntime::fromRoot(sdkRoot);
    if (!layout.isRuntimeComplete()) throw std::runtime_error(layout.runtimeDiagnostic());
    validateC4UtilityRootEnvironment(layout.root);

    C4_HANDLER openedHandler = nullptr;
    const C4HDL_ERROR openResult = C4Hdl_open(&openedHandler);
    C4HandlerGuard handlerGuard(openedHandler);
    std::string error;
    if (!check(openResult, &error)) {
        throw std::runtime_error(error);
    }

    std::string locationError;
    const std::string diaphusLocation = readSdkString(
        [openedHandler](char* buffer, std::size_t* size) {
            return C4Hdl_getDiaphusLocation(openedHandler, buffer, size);
        },
        &locationError);
    std::error_code equivalentError;
    const bool usesRequestedProducer = locationError.empty()
        && !diaphusLocation.empty()
        && std::filesystem::equivalent(
            layout.diaphusProducer,
            std::filesystem::path(diaphusLocation),
            equivalentError);
    if (!usesRequestedProducer || equivalentError) {
        throw std::runtime_error(
            "C4Utility loaded an unexpected Diaphus producer. Expected: "
            + layout.diaphusProducer.string() + ", actual: "
            + (diaphusLocation.empty() ? std::string("<unavailable>") : diaphusLocation)
            + (locationError.empty() ? std::string() : ". C4Utility: " + locationError));
    }

    std::string c4HdlVersionError;
    const std::string c4HdlVersion = readSdkString(
        [openedHandler](char* buffer, std::size_t* size) {
            return C4Hdl_getC4HdlVersion(openedHandler, buffer, size);
        },
        &c4HdlVersionError);
    std::string diaphusVersionError;
    const std::string diaphusVersion = readSdkString(
        [openedHandler](char* buffer, std::size_t* size) {
            return C4Hdl_getDiaphusVersion(openedHandler, buffer, size);
        },
        &diaphusVersionError);
    if (_log) {
        _log("C4Utility runtime opened: C4Hdl "
                 + (c4HdlVersion.empty() ? std::string("<unavailable>") : c4HdlVersion) + ", Diaphus "
                 + (diaphusVersion.empty() ? std::string("<unavailable>") : diaphusVersion) + ".",
             false);
    }
    _handler = handlerGuard.release();
}

HeliotisC4System::~HeliotisC4System()
{
    std::lock_guard<std::mutex> lock(_mutex);
    if (_handler) {
        C4Hdl_close(_handler);
        _handler = nullptr;
    }
}

std::vector<DeviceDescriptor> HeliotisC4System::discoverDevices(std::string* errorMessage)
{
    std::lock_guard<std::mutex> lock(_mutex);
    std::vector<DeviceDescriptor> devices;
    if (!_handler) {
        if (errorMessage) *errorMessage = "C4Utility handler is not open.";
        return devices;
    }

    std::int64_t interfaceCount = 0;
    if (!check(C4Hdl_updateInterfaceList(_handler, &interfaceCount), errorMessage)) {
        return devices;
    }

    for (std::int64_t interfaceIndex = 0; interfaceIndex < interfaceCount; ++interfaceIndex) {
        const std::string interfaceName = readSdkString(
            [this, interfaceIndex](char* buffer, std::size_t* size) {
                return C4Hdl_getInterfaceName(_handler, interfaceIndex, buffer, size);
            },
            errorMessage);
        if (interfaceName.empty() && errorMessage && !errorMessage->empty()) return {};

        C4_INTERFACE interfaceHandle = nullptr;
        if (!check(C4Hdl_openInterface(_handler, &interfaceHandle, interfaceIndex), errorMessage)) return {};

        std::int64_t deviceCount = 0;
        const bool updated = check(C4If_updateDeciveList(interfaceHandle, &deviceCount), errorMessage);
        if (!updated) {
            C4If_release(interfaceHandle);
            return {};
        }

        for (std::int64_t deviceIndex = 0; deviceIndex < deviceCount; ++deviceIndex) {
            const std::string deviceName = readSdkString(
                [interfaceHandle, deviceIndex](char* buffer, std::size_t* size) {
                    return C4If_getDeviceName(interfaceHandle, deviceIndex, buffer, size);
                },
                errorMessage);
            if (deviceName.empty() && errorMessage && !errorMessage->empty()) {
                C4If_release(interfaceHandle);
                return {};
            }
            devices.push_back({interfaceIndex, deviceIndex, interfaceName, deviceName,
                               listedSerialNumber(interfaceHandle, deviceIndex)});
        }
        C4If_release(interfaceHandle);
    }
    return devices;
}

std::unique_ptr<HeliotisC4Device> HeliotisC4System::createDevice(LogCallback log)
{
    return std::make_unique<HeliotisC4Device>(this, log ? std::move(log) : _log);
}

HeliotisC4Device::HeliotisC4Device(HeliotisC4System* system, LogCallback log)
    : _system(system)
    , _log(std::move(log))
{
}

HeliotisC4Device::~HeliotisC4Device()
{
    close();
}

bool HeliotisC4Device::open(const DeviceDescriptor& descriptor, std::string* errorMessage)
{
    std::lock_guard<std::recursive_mutex> lifecycleLock(_connectionLifecycleMutex);
    close();
    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        if (_device) {
            if (errorMessage) {
                *errorMessage = "The previous Heliotis connection is still closing; retry open after its acquisition callback completes.";
            }
            return false;
        }
    }
    if (!_system) {
        if (errorMessage) *errorMessage = "C4Utility system is unavailable.";
        return false;
    }
    if (descriptor.interfaceIndex < 0 || descriptor.deviceIndex < 0) {
        if (errorMessage) *errorMessage = "The selected Heliotis device has an invalid interface or device index.";
        return false;
    }

    C4_INTERFACE interfaceHandle = nullptr;
    C4_DEVICE deviceHandle = nullptr;
    {
        std::lock_guard<std::mutex> systemLock(_system->_mutex);
        if (!_system->_handler) {
            if (errorMessage) *errorMessage = "C4Utility handler is not open.";
            return false;
        }
        std::int64_t interfaceCount = 0;
        if (!check(C4Hdl_updateInterfaceList(_system->_handler, &interfaceCount), errorMessage)) return false;
        if (descriptor.interfaceIndex >= interfaceCount) {
            if (errorMessage) {
                *errorMessage = "The selected Heliotis interface is no longer present in the refreshed interface list.";
            }
            return false;
        }
        std::string interfaceNameError;
        const std::string currentInterfaceName = readSdkString(
            [this, &descriptor](char* buffer, std::size_t* size) {
                return C4Hdl_getInterfaceName(
                    _system->_handler, descriptor.interfaceIndex, buffer, size);
            },
            &interfaceNameError);
        if (!descriptor.interfaceName.empty()
            && (!interfaceNameError.empty() || currentInterfaceName != descriptor.interfaceName)) {
            if (errorMessage) {
                *errorMessage = "The selected Heliotis interface identity changed after discovery; "
                    "refresh the device list before connecting. expected=" + descriptor.interfaceName
                    + ", current=" + (currentInterfaceName.empty() ? "<unavailable>" : currentInterfaceName)
                    + (interfaceNameError.empty() ? std::string() : ", error=" + interfaceNameError) + ".";
            }
            return false;
        }
        if (!check(C4Hdl_openInterface(_system->_handler, &interfaceHandle, descriptor.interfaceIndex), errorMessage)) return false;
        std::int64_t deviceCount = 0;
        if (!check(C4If_updateDeciveList(interfaceHandle, &deviceCount), errorMessage)) {
            C4If_release(interfaceHandle);
            return false;
        }
        if (descriptor.deviceIndex >= deviceCount) {
            if (errorMessage) {
                *errorMessage = "The selected Heliotis device is no longer present in the refreshed interface device list.";
            }
            C4If_release(interfaceHandle);
            return false;
        }
        std::string deviceNameError;
        const std::string currentDeviceName = readSdkString(
            [interfaceHandle, &descriptor](char* buffer, std::size_t* size) {
                return C4If_getDeviceName(interfaceHandle, descriptor.deviceIndex, buffer, size);
            },
            &deviceNameError);
        if (!descriptor.deviceName.empty()
            && (!deviceNameError.empty() || currentDeviceName != descriptor.deviceName)) {
            if (errorMessage) {
                *errorMessage = "The selected Heliotis device identity changed after discovery; "
                    "refresh the device list before connecting. expected=" + descriptor.deviceName
                    + ", current=" + (currentDeviceName.empty() ? "<unavailable>" : currentDeviceName)
                    + (deviceNameError.empty() ? std::string() : ", error=" + deviceNameError) + ".";
            }
            C4If_release(interfaceHandle);
            return false;
        }
        if (!check(C4If_openDevice(interfaceHandle, &deviceHandle, descriptor.deviceIndex), errorMessage)) {
            C4If_release(interfaceHandle);
            return false;
        }
    }

    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        _interface = interfaceHandle;
        _device = deviceHandle;
        _connectedDeviceName = descriptor.deviceName;
        _panelMetadata.clear();
        _panelMetadataLoaded = false;
        _requiresReconnect = false;
        _deviceLost = false;
        _lastAcquisitionError.clear();
        _acquisitionEndError.clear();
    }
    const DeviceIdentity identity = readDeviceIdentity(deviceHandle);
    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        _identity = identity;
    }
    log("Opened " + identity.vendor + " " + identity.model + ", serial number " + identity.serialNumber
        + ", firmware " + readDeviceString(deviceHandle, "DeviceFirmwareVersion") + " (configuration preserved).");
    dispatchConnectionStatus(true);
    if (!isOpened()) {
        if (errorMessage) {
            *errorMessage = "The Heliotis connection was closed by a connection-status callback during open.";
        }
        return false;
    }
    return true;
}

void HeliotisC4Device::close()
{
    std::lock_guard<std::recursive_mutex> lifecycleLock(_connectionLifecycleMutex);
    requestCancelInitialization();
    bool callbackThread = false;
    bool initializationThread = false;
    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        callbackThread = (_activeStatusDispatching
                && _activeStatusDispatchThreadId == std::this_thread::get_id())
            || _acquisitionWorkerThreadId == std::this_thread::get_id();
        initializationThread = _initializing
            && _initializationThreadId == std::this_thread::get_id();
        if (!callbackThread && !initializationThread) _closing = true;
    }
    if (callbackThread || initializationThread) {
        requestStopAcquisition();
        return;
    }
    {
        std::unique_lock<std::mutex> stateLock(_stateMutex);
        _initializationCondition.wait(stateLock, [this] { return !_initializing; });
    }
    stopAcquisition();

    C4_INTERFACE interfaceHandle = nullptr;
    C4_DEVICE deviceHandle = nullptr;
    bool wasOpen = false;
    bool recoveryStopRequired = false;
    {
        std::scoped_lock lock(_stateMutex, _sdkMutex);
        wasOpen = _device != nullptr;
        recoveryStopRequired = _requiresReconnect;
        interfaceHandle = _interface;
        deviceHandle = _device;
        _interface = nullptr;
        _device = nullptr;
        _connectedDeviceName.clear();
        _identity = {};
        _panelMetadata.clear();
        _panelMetadataLoaded = false;
        _softwareTriggeredAcquisition = false;
        _softwareTriggerAvailable = false;
        _requiresReconnect = false;
        _activeAcquisitionId = 0;
        _lastAcquisitionError.clear();
        _acquisitionEndError.clear();
    }
    if (deviceHandle && recoveryStopRequired) {
        const C4HDL_ERROR result = C4Dev_stopAcquisition(deviceHandle);
        if (result != C4HDL_ERR_SUCCESS) {
            log("Close-time C4Dev_stopAcquisition recovery failed: "
                + operationError("C4Dev_stopAcquisition", result), true);
        }
    }
    if (deviceHandle) {
        const C4HDL_ERROR result = C4Dev_release(deviceHandle);
        if (result != C4HDL_ERR_SUCCESS) {
            log("C4Dev_release failed while closing the device: " + operationError("C4Dev_release", result), true);
        }
    }
    if (interfaceHandle) {
        const C4HDL_ERROR result = C4If_release(interfaceHandle);
        if (result != C4HDL_ERR_SUCCESS) {
            log("C4If_release failed while closing the interface: " + operationError("C4If_release", result), true);
        }
    }
    if (wasOpen) {
        dispatchConnectionStatus(false);
    }
    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        _closing = false;
    }
}

bool HeliotisC4Device::isOpened() const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _device != nullptr;
}

std::string HeliotisC4Device::connectedDeviceName() const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _connectedDeviceName;
}

bool HeliotisC4Device::configureH8SurfaceExample(std::string* errorMessage,
    const std::function<bool()>& externallyCancelled)
{
    {
        std::lock_guard<std::mutex> lock(_stateMutex);
        if (!_device) {
            if (errorMessage) *errorMessage = "Heliotis C4 device is not connected.";
            return false;
        }
        if (_closing) {
            if (errorMessage) *errorMessage = "Heliotis C4 device shutdown is in progress.";
            return false;
        }
        if (_requiresReconnect) {
            if (errorMessage) {
                *errorMessage = "The previous acquisition did not stop cleanly. Disconnect and reconnect before H8 initialization.";
            }
            return false;
        }
        if (_acquiring || _acquisitionWorkerInstalling) {
            if (errorMessage) *errorMessage = "The H8 reference profile cannot be applied while acquisition is arming or active.";
            return false;
        }
        if (_initializing) {
            if (errorMessage) *errorMessage = "H8 reference-profile initialization is already running.";
            return false;
        }
        // Clear a stale request only after this call has won initialization
        // ownership. A rejected concurrent call must not erase cancellation
        // intended for the operation that is already running.
        _cancelInitializationRequested.store(false);
        _initializing = true;
        _initializationThreadId = std::this_thread::get_id();
    }

    const auto clearInitializationState = [this] {
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            _initializing = false;
            _initializationThreadId = {};
            _cancelInitializationRequested.store(false);
        }
        _initializationCondition.notify_all();
    };

    bool configured = false;
    try {
        configured = [this, errorMessage, &externallyCancelled]() {
    const auto cancelled = [this, errorMessage, &externallyCancelled](const char* phase) {
        const bool requested = _cancelInitializationRequested.load()
            || (externallyCancelled && externallyCancelled());
        if (!requested) return false;
        const std::string message = std::string("H8 reference-profile initialization was cancelled during ")
            + phase + ".";
        if (errorMessage) *errorMessage = message;
        return true;
    };

    struct FeatureWrite final {
        const char* name;
        const char* value;
    };
    // Keep the explicit profile aligned with C4Utility 1.12's h8SurfSimple
    // configuration. Selector-dependent pairs are separate groups so one
    // unavailable component does not redirect or suppress independent setup.
    static constexpr std::array<FeatureWrite, 2> intensityWrites{{
        {"ComponentSelector", "Intensity"}, {"ComponentEnable", "0"},
    }};
    static constexpr std::array<FeatureWrite, 2> rangeWrites{{
        {"ComponentSelector", "Range"}, {"ComponentEnable", "1"},
    }};
    static constexpr std::array<FeatureWrite, 2> reflectanceWrites{{
        {"ComponentSelector", "Reflectance"}, {"ComponentEnable", "1"},
    }};
    static constexpr std::array<FeatureWrite, 2> phaseWrites{{
        {"ComponentSelector", "Phase"}, {"ComponentEnable", "0"},
    }};
    static constexpr std::array<FeatureWrite, 1> chunkModeWrites{{
        {"ChunkModeActive", "1"},
    }};
    static constexpr std::array<FeatureWrite, 2> partCountChunkWrites{{
        {"ChunkSelector", "PartCount"}, {"ChunkEnable", "1"},
    }};
    static constexpr std::array<FeatureWrite, 2> partTypeChunkWrites{{
        {"ChunkSelector", "PartType"}, {"ChunkEnable", "1"},
    }};
    static constexpr std::array<FeatureWrite, 3> recordingTriggerWrites{{
        {"TriggerSelector", "RecordingStart"},
        {"TriggerMode", "On"},
        {"TriggerSource", "Stage"},
    }};
    static constexpr std::array<FeatureWrite, 3> frameTriggerWrites{{
        {"TriggerSelector", "FrameStart"},
        {"TriggerMode", "On"},
        {"TriggerSource", "Software"},
    }};
    static constexpr std::array<FeatureWrite, 2> encoderWrites{{
        {"EncoderSelector", "Camera"},
        {"EncoderInverter", "1"},
    }};
    static constexpr std::array<FeatureWrite, 5> motionWrites{{
        {"ScanPosition", "-1.4"},
        {"ScanRange", "0.5"},
        {"ScanSpeed", "5.0"},
        {"GeneralSpeed", "10.0"},
        {"ScanMode", "Down"},
    }};
    // A Surface payload remains capturable without these physical-coordinate
    // chunks. Enable them as one selector-dependent optional group when the
    // connected firmware exposes the complete contract.
    static constexpr std::array<FeatureWrite, 8> scan3dGeometryChunkWrites{{
        {"ChunkSelector", "Scan3dDistanceUnit"}, {"ChunkEnable", "1"},
        {"ChunkSelector", "Scan3dOutputMode"}, {"ChunkEnable", "1"},
        {"ChunkSelector", "Scan3dCoordinateScale"}, {"ChunkEnable", "1"},
        {"ChunkSelector", "Scan3dCoordinateOffset"}, {"ChunkEnable", "1"},
    }};
    static constexpr std::array<FeatureWrite, 8> postStageInitWrites{{
        {"Scan3dExtractionMethod", "AcceleratedCenterOfMassIQCorrection"},
        {"Scan3dScalingMethod", "zTags"}, {"Scan3dDistanceUnit", "um"},
        {"TargetVerticalSpacing", "2.5"}, {"ExposureRatio", "1.0"},
        {"FPNCorrection", "AverageLastFrames"}, {"FPNCorrectionNFrames", "8"},
        {"ExtSimpMaxHWin", "7"},
    }};
    static constexpr std::array<FeatureWrite, 3> lightControllerWrites{{
        {"LightControllerSelector", "LightController0"},
        {"LightControllerSource", "UserOutput0"},
        {"LightBrightness", "100.0"},
    }};
    static constexpr std::array<FeatureWrite, 2> userOutputWrites{{
        {"UserOutputSelector", "UserOutput0"},
        {"UserOutputValue", "1"},
    }};

    bool optionalConfigurationWarning = false;
    bool requiredConfigurationFailed = false;
    bool initializationCancelled = false;
    std::vector<std::string> requiredErrors;
    const auto recordRequiredFailure = [&requiredConfigurationFailed, &requiredErrors](
        const char* phase,
        const std::string& detail) {
        requiredConfigurationFailed = true;
        const std::string message = std::string(phase) + ": " + detail;
        requiredErrors.push_back(message);
    };
    const auto applyRequiredGroup = [this, &cancelled, &initializationCancelled, &recordRequiredFailure](
        const auto& steps,
        const char* phase,
        const bool stopAfterFailure) {
        bool groupSucceeded = true;
        for (std::size_t index = 0; index < steps.size(); ++index) {
            if (cancelled(phase)) {
                initializationCancelled = true;
                return false;
            }
            const auto& step = steps[index];
            std::string writeError;
            if (!writeFeature(step.name, step.value, &writeError)) {
                recordRequiredFailure(phase, std::string(step.name) + "=" + step.value + " failed: "
                    + (writeError.empty() ? std::string("unknown feature-write error") : writeError));
                groupSucceeded = false;
                if (stopAfterFailure) return false;
            }
        }
        return groupSucceeded;
    };
    const auto applyOptionalGroup = [this, errorMessage, &cancelled, &optionalConfigurationWarning](
        const auto& steps,
        const char* groupName) {
        for (std::size_t index = 0; index < steps.size(); ++index) {
            if (cancelled(groupName)) return false;
            const auto& step = steps[index];
            std::string optionalError;
            if (!writeFeature(step.name, step.value, &optionalError)) {
                optionalConfigurationWarning = true;
                log(std::string("H8 optional group '") + groupName + "' stopped at "
                    + step.name + "=" + step.value + ": "
                    + (optionalError.empty()
                        ? std::string("the device does not expose a writable control")
                        : optionalError)
                    + ". Remaining writes in this selector-dependent group were skipped; capture can continue.", true);
                return true;
            }
        }
        return true;
    };

    applyRequiredGroup(intensityWrites, "component-intensity", true);
    if (initializationCancelled) return false;
    applyRequiredGroup(rangeWrites, "component-range", true);
    if (initializationCancelled) return false;
    applyRequiredGroup(reflectanceWrites, "component-reflectance", true);
    if (initializationCancelled) return false;
    applyRequiredGroup(phaseWrites, "component-phase", true);
    if (initializationCancelled) return false;
    applyRequiredGroup(chunkModeWrites, "chunk-mode", true);
    if (initializationCancelled) return false;
    applyRequiredGroup(partCountChunkWrites, "chunk-part-count", true);
    if (initializationCancelled) return false;
    applyRequiredGroup(partTypeChunkWrites, "chunk-part-type", true);
    if (initializationCancelled) return false;
    applyRequiredGroup(recordingTriggerWrites, "trigger-recording-start", true);
    if (initializationCancelled) return false;
    applyRequiredGroup(frameTriggerWrites, "trigger-frame-start", true);
    if (initializationCancelled) return false;
    const bool encoderConfigured = applyRequiredGroup(
        encoderWrites, "encoder-defaults", true);
    if (initializationCancelled) return false;
    const bool motionConfigured = applyRequiredGroup(
        motionWrites, "motion-defaults", false);
    if (initializationCancelled) return false;
    if (!applyOptionalGroup(scan3dGeometryChunkWrites, "scan3d-geometry-chunks")) return false;

    if (!encoderConfigured || !motionConfigured) {
        recordRequiredFailure("stage-init", "skipped because the encoder or motion defaults failed");
    } else {
        std::string stageCommandError;
        if (!executeCommand("StageInit", &stageCommandError)) {
            recordRequiredFailure("stage-init", stageCommandError.empty()
                ? std::string("StageInit command failed") : stageCommandError);
        } else {
            constexpr auto initializationTimeout = std::chrono::seconds(30);
            constexpr auto pollInterval = std::chrono::milliseconds(100);
            const auto deadline = std::chrono::steady_clock::now() + initializationTimeout;
            std::int64_t initialized = 0;
            bool stageStatusReadable = true;
            do {
                std::this_thread::sleep_for(pollInterval);
                if (cancelled("StageInit wait")) return false;
                std::string stageStatusError;
                {
                    std::scoped_lock lock(_stateMutex, _sdkMutex);
                    if (!_device) {
                        if (errorMessage) *errorMessage = "Heliotis C4 device disconnected during reference-profile StageInit.";
                        return false;
                    }
                    if (!check(C4Dev_readInteger(_device, "StageInitialized", &initialized), &stageStatusError)) {
                        stageStatusReadable = false;
                    }
                }
                if (!stageStatusReadable) {
                    recordRequiredFailure("stage-init-status", stageStatusError);
                }
                if (!stageStatusReadable || initialized != 0) break;
            } while (std::chrono::steady_clock::now() < deadline);
            if (stageStatusReadable && initialized == 0) {
                recordRequiredFailure("stage-init", "StageInit did not finish within 30 seconds");
            }
        }
    }

    applyRequiredGroup(postStageInitWrites, "post-stage-init", false);
    if (initializationCancelled) return false;
    if (!applyOptionalGroup(lightControllerWrites, "light-controller")) return false;
    if (!applyOptionalGroup(userOutputWrites, "user-output")) return false;
    TriggerConfigurationSnapshot triggerSnapshot;
    {
        std::scoped_lock lock(_stateMutex, _sdkMutex);
        if (!_device) {
            if (errorMessage) *errorMessage = "Heliotis C4 device disconnected before H8 profile verification.";
            return false;
        }
        triggerSnapshot = readTriggerConfigurationSnapshot(_device);
    }
    if (!triggerSnapshot.selectorReadable || !triggerSnapshot.restoreSucceeded) {
        log("H8 trigger configuration could not be verified after profile initialization; acquisition arm will fail "
            "closed until all selectors can be inspected and restored.", true);
    } else {
        const internal::AcquisitionTriggerPlan triggerPlan = internal::evaluateAcquisitionTriggerPlan(
            triggerSnapshot.acquisitionStart,
            triggerSnapshot.frameStart,
            triggerSnapshot.recordingStart);
        if (!triggerPlan.valid) {
            log("H8 profile initialization completed, but the resulting trigger configuration is not armable: "
                + triggerPlan.error, true);
        }
    }
    if (requiredConfigurationFailed) {
        std::ostringstream combinedError;
        combinedError << "H8 reference-profile initialization completed with "
                      << requiredErrors.size() << " required group failure(s)";
        for (std::size_t index = 0; index < requiredErrors.size(); ++index) {
            combinedError << (index == 0 ? ": " : "; ") << requiredErrors[index];
        }
        combinedError << ". Connection and capture controls remain available.";
        if (errorMessage) *errorMessage = combinedError.str();
        return false;
    }
    return true;
        }();
    } catch (...) {
        clearInitializationState();
        throw;
    }
    clearInitializationState();
    return configured;
}

void HeliotisC4Device::requestCancelInitialization() noexcept
{
    _cancelInitializationRequested.store(true);
}

bool HeliotisC4Device::initializeMotion(std::string* errorMessage)
{
    {
        std::lock_guard<std::mutex> lock(_stateMutex);
        if (!_device) {
            if (errorMessage) *errorMessage = "Heliotis C4 device is not connected.";
            return false;
        }
        if (_closing) {
            if (errorMessage) *errorMessage = "Heliotis C4 device shutdown is in progress.";
            return false;
        }
        if (_requiresReconnect) {
            if (errorMessage) {
                *errorMessage = "The previous acquisition did not stop cleanly. Disconnect and reconnect before motion initialization.";
            }
            return false;
        }
        if (_acquiring || _acquisitionWorkerInstalling) {
            if (errorMessage) *errorMessage = "Heliotis motion cannot be initialized while acquisition is arming or active.";
            return false;
        }
        if (_initializing) {
            if (errorMessage) *errorMessage = "Another Heliotis initialization operation is already running.";
            return false;
        }
        // Do not let a rejected concurrent motion request clear cancellation
        // for the initialization operation that currently owns the device.
        _cancelInitializationRequested.store(false);
        _initializing = true;
        _initializationThreadId = std::this_thread::get_id();
    }

    const auto clearInitializationState = [this] {
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            _initializing = false;
            _initializationThreadId = {};
            _cancelInitializationRequested.store(false);
        }
        _initializationCondition.notify_all();
    };

    bool initializedSuccessfully = false;
    try {
        initializedSuccessfully = [this, errorMessage]() {
            constexpr auto initializationTimeout = std::chrono::seconds(30);
            constexpr auto pollInterval = std::chrono::milliseconds(100);

            const auto cancelled = [this, errorMessage](const char* phase) {
                if (!_cancelInitializationRequested.load()) return false;
                const std::string message = std::string("H8 motion initialization was cancelled during ")
                    + phase + ".";
                if (errorMessage) *errorMessage = message;
                return true;
            };
            const auto readInitialized = [this](
                std::int64_t* initialized,
                std::string* statusError) {
                std::scoped_lock lock(_stateMutex, _sdkMutex);
                if (!_device) {
                    if (statusError) *statusError = "Heliotis C4 device is not connected.";
                    return false;
                }
                if (_requiresReconnect) {
                    if (statusError) {
                        *statusError = "The previous acquisition did not stop cleanly. Disconnect and reconnect before motion initialization.";
                    }
                    return false;
                }
                if (_acquiring || _acquisitionWorkerInstalling) {
                    if (statusError) *statusError = "Heliotis acquisition started arming while motion initialization was running.";
                    return false;
                }
                if (_initializing && _initializationThreadId != std::this_thread::get_id()) {
                    if (statusError) *statusError = "Another Heliotis initialization operation owns the device.";
                    return false;
                }
                if (!check(C4Dev_readInteger(_device, "StageInitialized", initialized), statusError)) {
                    if (statusError && !statusError->empty()) {
                        *statusError = "Could not read H8 StageInitialized: " + *statusError;
                    }
                    return false;
                }
                return true;
            };

            std::int64_t initialized = 0;
            {
                std::scoped_lock lock(_stateMutex, _sdkMutex);
                if (!_device) {
                    if (errorMessage) *errorMessage = "Heliotis C4 device disconnected before motion initialization.";
                    return false;
                }
                if (_cancelInitializationRequested.load()) {
                    if (errorMessage) *errorMessage = "H8 motion initialization was cancelled before StageInit.";
                    return false;
                }
                if (!check(C4Dev_executeCommand(_device, "StageInit"), errorMessage)) {
                    if (errorMessage && !errorMessage->empty()) {
                        *errorMessage = "Could not start H8 StageInit: " + *errorMessage;
                    }
                    return false;
                }
            }

            const auto deadline = std::chrono::steady_clock::now() + initializationTimeout;
            do {
                std::this_thread::sleep_for(pollInterval);
                if (cancelled("StageInit wait")) return false;
                std::string statusError;
                if (!readInitialized(&initialized, &statusError)) {
                    if (errorMessage) *errorMessage = statusError;
                    return false;
                }
                if (initialized != 0) return true;
            } while (std::chrono::steady_clock::now() < deadline);

            if (errorMessage) *errorMessage = "H8 StageInit did not finish within 30 seconds.";
            return false;
        }();
    } catch (...) {
        clearInitializationState();
        throw;
    }
    clearInitializationState();
    return initializedSuccessfully;
}

std::string HeliotisC4Device::panelIdleErrorLocked() const
{
    if (!_device) return "Heliotis C4 device is not connected.";
    if (_closing) return "Heliotis C4 device shutdown is in progress.";
    if (_requiresReconnect)
        return "The previous acquisition did not stop cleanly. Disconnect and reconnect before panel observation.";
    if (_initializing) return "Panel observation is unavailable while H8 initialization is running.";
    if (_acquiring || _acquisitionWorkerInstalling)
        return "Panel observation is unavailable while Heliotis acquisition is arming or armed.";
    return {};
}

bool HeliotisC4Device::ensurePanelMetadataLocked(std::string* errorMessage) const
{
    if (_panelMetadataLoaded) return true;
    static constexpr std::array<const char*, 15> mappedNames{{
        "StageInitialized", "StageInMotion", "Position",
        "DeviceTemperature", "DeviceTemperatureSelector",
        "LightControllerSelector", "LightControllerSource", "LightBrightness",
        "UserOutputSelector", "UserOutputValue",
        "AcquisitionStatusSelector", "AcquisitionStatus", "RecordingActive",
        "TransferStatusSelector", "TransferStatus",
    }};
    C4_FEATUREINFO* featureList = nullptr;
    if (!check(C4Dev_getFeatureList(_device, &featureList), errorMessage)) return false;
    if (!featureList) {
        if (errorMessage) *errorMessage = "C4Utility returned an empty feature list.";
        return false;
    }
    std::map<std::string, PanelFeatureInfo> loaded;
    constexpr std::size_t maximumFeatureCount = 4096;
    for (std::size_t index = 0; index < maximumFeatureCount && featureList[index] != nullptr; ++index) {
        const C4_FEATUREINFO feature = featureList[index];
        std::string metadataError;
        const std::string name = readSdkString(
            [feature](char* buffer, std::size_t* size) { return C4Ftr_getName(feature, buffer, size); },
            &metadataError);
        if (!metadataError.empty()
            || std::none_of(mappedNames.begin(), mappedNames.end(),
                            [&name](const char* mapped) { return name == mapped; })) {
            continue;
        }
        PanelFeatureInfo info;
        info.description = readSdkString(
            [feature](char* buffer, std::size_t* size) { return C4Ftr_getDescription(feature, buffer, size); },
            &metadataError);
        Type_e sdkType = C4FTR_TYPE_UNKNOWN;
        AccessMode_e sdkAccess = C4FTR_ACCESSMODE_UNKNOWN;
        C4Ftr_getType(feature, &sdkType);
        C4Ftr_getAccessMode(feature, &sdkAccess);
        info.type = featureType(sdkType);
        info.access = featureAccess(sdkAccess);
        if (info.type == FeatureType::Enumeration) {
            info.enumEntries = splitEnumEntries(readSdkString(
                [feature](char* buffer, std::size_t* size) {
                    return C4Ftr_getEnumEntryList(feature, buffer, size);
                },
                &metadataError));
        }
        loaded.emplace(name, std::move(info));
    }
    C4Ftr_release(featureList);
    _panelMetadata = std::move(loaded);
    _panelMetadataLoaded = true;
    return true;
}

bool HeliotisC4Device::readPanelObservation(PanelObservation* output, std::string* errorMessage) const
{
    if (!output) {
        if (errorMessage) *errorMessage = "A panel observation destination is required.";
        return false;
    }
    {
        // Refuse an armed device without waiting for the SDK lock the receive
        // wait may hold; the predicate is rechecked under both locks below.
        std::lock_guard<std::mutex> lock(_stateMutex);
        const std::string reason = panelIdleErrorLocked();
        if (!reason.empty()) {
            if (errorMessage) *errorMessage = reason;
            return false;
        }
    }
    std::scoped_lock lock(_stateMutex, _sdkMutex);
    const std::string reason = panelIdleErrorLocked();
    if (!reason.empty()) {
        if (errorMessage) *errorMessage = reason;
        return false;
    }
    if (!ensurePanelMetadataLocked(errorMessage)) return false;
    const internal::HeliotisPanelAccess access(makePanelOps(_device, &_panelMetadata));
    const bool sampled = access.readObservation(output, errorMessage);
    if (output->selectorRestoreFailed) {
        log("Panel observation selector restore failed; the sample is invalid.", true);
    }
    return sampled;
}

std::optional<PanelFeatureInfo> HeliotisC4Device::panelFeatureInfo(const std::string& name) const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    if (!_panelMetadataLoaded) return std::nullopt;
    const auto found = _panelMetadata.find(name);
    if (found == _panelMetadata.end()) return std::nullopt;
    return found->second;
}

void HeliotisC4Device::invalidatePanelMetadata() const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    _panelMetadata.clear();
    _panelMetadataLoaded = false;
}

bool HeliotisC4Device::setPanelLightOutput(const bool desired, bool* actual, bool* actualKnown,
                                           std::string* errorMessage, bool* selectorRestored) const
{
    {
        std::lock_guard<std::mutex> lock(_stateMutex);
        const std::string reason = panelIdleErrorLocked();
        if (!reason.empty()) {
            if (errorMessage) *errorMessage = reason;
            return false;
        }
    }
    std::scoped_lock lock(_stateMutex, _sdkMutex);
    const std::string reason = panelIdleErrorLocked();
    if (!reason.empty()) {
        if (errorMessage) *errorMessage = reason;
        return false;
    }
    if (!ensurePanelMetadataLocked(errorMessage)) return false;
    const internal::HeliotisPanelAccess access(makePanelOps(_device, &_panelMetadata));
    return access.setLightOutput(desired, actual, actualKnown, errorMessage, selectorRestored);
}

HeliotisC4::FeatureList HeliotisC4Device::readFeatures(std::string* errorMessage) const
{
    std::scoped_lock lock(_stateMutex, _sdkMutex);
    HeliotisC4::FeatureList features;
    if (!_device) {
        if (errorMessage) *errorMessage = "Heliotis C4 device is not connected.";
        return features;
    }
    if (_closing) {
        if (errorMessage) *errorMessage = "Heliotis C4 device shutdown is in progress.";
        return features;
    }
    if (_requiresReconnect) {
        if (errorMessage) {
            *errorMessage = "The previous acquisition did not stop cleanly. Disconnect and reconnect before reading features.";
        }
        return features;
    }
    if (_initializing && _initializationThreadId != std::this_thread::get_id()) {
        if (errorMessage) *errorMessage = "Feature refresh is unavailable while H8 initialization is running.";
        return features;
    }
    if (_acquiring || _acquisitionWorkerInstalling) {
        if (errorMessage) *errorMessage = "Feature refresh is unavailable while Heliotis acquisition is arming or armed.";
        return features;
    }
    C4_FEATUREINFO* featureList = nullptr;
    if (!check(C4Dev_getFeatureList(_device, &featureList), errorMessage)) return features;
    if (!featureList) return features;

    constexpr std::size_t maximumFeatureCount = 4096;
    for (std::size_t index = 0; index < maximumFeatureCount && featureList[index] != nullptr; ++index) {
        const C4_FEATUREINFO feature = featureList[index];
        std::string metadataError;
        const std::string name = readSdkString(
            [feature](char* buffer, std::size_t* size) { return C4Ftr_getName(feature, buffer, size); },
            &metadataError);
        if (!metadataError.empty() || name.empty()) continue;

        const std::string category = readSdkString(
            [feature](char* buffer, std::size_t* size) { return C4Ftr_getCategory(feature, buffer, size); },
            &metadataError);
        const std::string description = readSdkString(
            [feature](char* buffer, std::size_t* size) { return C4Ftr_getDescription(feature, buffer, size); },
            &metadataError);
        Type_e sdkType = C4FTR_TYPE_UNKNOWN;
        AccessMode_e sdkAccess = C4FTR_ACCESSMODE_UNKNOWN;
        C4Ftr_getType(feature, &sdkType);
        C4Ftr_getAccessMode(feature, &sdkAccess);
        const FeatureType type = featureType(sdkType);
        const FeatureAccess access = featureAccess(sdkAccess);
        if (access == FeatureAccess::NotImplemented) {
            continue;
        }
        std::vector<std::string> enumEntries;
        if (type == FeatureType::Enumeration) {
            std::string enumError;
            enumEntries = splitEnumEntries(readSdkString(
                [feature](char* buffer, std::size_t* size) {
                    return C4Ftr_getEnumEntryList(feature, buffer, size);
                },
                &enumError));
        }
        FeatureDescriptor descriptor{
            category,
            name,
            type == FeatureType::Command ? std::string("Execute")
                : (access == FeatureAccess::WriteOnly ? std::string("<write only>")
                    : (access == FeatureAccess::ReadOnly || access == FeatureAccess::ReadWrite
                        ? readFeatureValue(feature, type)
                        : std::string("<unavailable>"))),
            description,
            type,
            access,
            std::move(enumEntries),
        };
        // Bounds are optional metadata; a rejected query leaves the bound absent.
        if (type == FeatureType::Integer && access != FeatureAccess::NotAvailable) {
            std::int64_t bound = 0;
            if (C4Ftr_getIntMin(feature, &bound) == C4HDL_ERR_SUCCESS) descriptor.integerMinimum = bound;
            if (C4Ftr_getIntMax(feature, &bound) == C4HDL_ERR_SUCCESS) descriptor.integerMaximum = bound;
            if (C4Ftr_getIntInc(feature, &bound) == C4HDL_ERR_SUCCESS && bound > 0) descriptor.integerIncrement = bound;
        } else if (type == FeatureType::Float && access != FeatureAccess::NotAvailable) {
            double bound = 0.0;
            if (C4Ftr_getFloatMin(feature, &bound) == C4HDL_ERR_SUCCESS && std::isfinite(bound)) descriptor.floatMinimum = bound;
            if (C4Ftr_getFloatMax(feature, &bound) == C4HDL_ERR_SUCCESS && std::isfinite(bound)) descriptor.floatMaximum = bound;
            if (C4Ftr_getFloatInc(feature, &bound) == C4HDL_ERR_SUCCESS && std::isfinite(bound) && bound > 0.0) {
                descriptor.floatIncrement = bound;
            }
        }
        features.push_back(std::move(descriptor));
    }
    C4Ftr_release(featureList);
    return features;
}

bool HeliotisC4Device::writeFeature(
    const std::string& name,
    const std::string& value,
    std::string* errorMessage)
{
    const std::string trimmedValue = trim(value);
    if (name.empty() || trimmedValue.empty()) {
        if (errorMessage) *errorMessage = "Heliotis feature name and value are required.";
        return false;
    }

    std::scoped_lock lock(_stateMutex, _sdkMutex);
    if (!_device) {
        if (errorMessage) *errorMessage = "Heliotis C4 device is not connected.";
        return false;
    }
    if (_closing) {
        if (errorMessage) *errorMessage = "Heliotis C4 device shutdown is in progress.";
        return false;
    }
    if (_requiresReconnect) {
        if (errorMessage) {
            *errorMessage = "The previous acquisition did not stop cleanly. Disconnect and reconnect before writing features.";
        }
        return false;
    }
    if (_initializing && _initializationThreadId != std::this_thread::get_id()) {
        if (errorMessage) *errorMessage = "Feature writes are unavailable while H8 initialization is running.";
        return false;
    }
    if (_acquiring || _acquisitionWorkerInstalling) {
        if (errorMessage) *errorMessage = "Feature writes are unavailable while Heliotis acquisition is arming or armed.";
        return false;
    }
    FeatureType type = FeatureType::Unknown;
    FeatureAccess access = FeatureAccess::Unknown;
    if (!findFeatureMetadata(_device, name, &type, &access, errorMessage)) return false;
    if (!isWritable(access) || type == FeatureType::Command) {
        if (errorMessage) *errorMessage = "Heliotis feature is not writable: " + name;
        return false;
    }

    C4HDL_ERROR result = C4HDL_ERR_ERROR;
    switch (type) {
    case FeatureType::Integer:
    case FeatureType::Boolean: {
        std::string normalized = lowerCase(trimmedValue);
        if (type == FeatureType::Boolean) {
            if (normalized == "true") normalized = "1";
            if (normalized == "false") normalized = "0";
        }
        char* end = nullptr;
        errno = 0;
        const long long parsed = std::strtoll(normalized.c_str(), &end, 10);
        if (errno == ERANGE || end == normalized.c_str() || *end != '\0'
            || (type == FeatureType::Boolean && parsed != 0 && parsed != 1)) {
            if (errorMessage) *errorMessage = "Invalid integer value for Heliotis feature " + name + ".";
            return false;
        }
        result = C4Dev_writeInteger(_device, name.c_str(), static_cast<std::int64_t>(parsed));
        break;
    }
    case FeatureType::Float: {
        const auto parsed = internal::parseFeatureFloat(trimmedValue);
        if (!parsed) {
            if (errorMessage) *errorMessage = "Invalid floating-point value for Heliotis feature " + name + ".";
            return false;
        }
        result = C4Dev_writeFloat(_device, name.c_str(), *parsed);
        break;
    }
    case FeatureType::String:
        result = C4Dev_writeString(_device, name.c_str(), trimmedValue.c_str());
        break;
    case FeatureType::Enumeration:
        result = C4Dev_writeEnumeration(_device, name.c_str(), trimmedValue.c_str());
        break;
    default:
        if (errorMessage) *errorMessage = "Heliotis feature type is not writable: " + name;
        return false;
    }
    const bool succeeded = check(result, errorMessage);
    if (succeeded) {
        // Access modes can change with selector state; the next panel sample reloads them.
        _panelMetadata.clear();
        _panelMetadataLoaded = false;
    }
    return succeeded;
}

bool HeliotisC4Device::executeCommand(const std::string& name, std::string* errorMessage)
{
    if (name.empty()) {
        if (errorMessage) *errorMessage = "Heliotis command name is required.";
        return false;
    }

    std::scoped_lock lock(_stateMutex, _sdkMutex);
    if (!_device) {
        if (errorMessage) *errorMessage = "Heliotis C4 device is not connected.";
        return false;
    }
    if (_closing) {
        if (errorMessage) *errorMessage = "Heliotis C4 device shutdown is in progress.";
        return false;
    }
    if (_requiresReconnect) {
        if (errorMessage) {
            *errorMessage = "The previous acquisition did not stop cleanly. Disconnect and reconnect before executing commands.";
        }
        return false;
    }
    if (_initializing && _initializationThreadId != std::this_thread::get_id()) {
        if (errorMessage) *errorMessage = "Commands are unavailable while H8 initialization is running.";
        return false;
    }
    if (_acquiring || _acquisitionWorkerInstalling) {
        if (errorMessage) {
            *errorMessage = "Commands are unavailable while Heliotis acquisition is arming or armed; "
                "use triggerSoftware() for FrameStart.";
        }
        return false;
    }
    FeatureType type = FeatureType::Unknown;
    FeatureAccess access = FeatureAccess::Unknown;
    if (!findFeatureMetadata(_device, name, &type, &access, errorMessage)) return false;
    if (type != FeatureType::Command || !isWritable(access)) {
        if (errorMessage) *errorMessage = "Heliotis command is not executable: " + name;
        return false;
    }
    const bool succeeded = check(C4Dev_executeCommand(_device, name.c_str()), errorMessage);
    if (succeeded) {
        _panelMetadata.clear();
        _panelMetadataLoaded = false;
    }
    return succeeded;
}

bool HeliotisC4Device::triggerSoftware(std::string* errorMessage)
{
    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        if (!_device) {
            if (errorMessage) *errorMessage = "Heliotis C4 device is not connected.";
            return false;
        }
        if (_closing) {
            if (errorMessage) *errorMessage = "Heliotis C4 device shutdown is in progress.";
            return false;
        }
        if (_requiresReconnect) {
            if (errorMessage) {
                *errorMessage = "The previous acquisition did not stop cleanly. Disconnect and reconnect before software triggering.";
            }
            return false;
        }
        if (!_acquiring) {
            if (errorMessage) *errorMessage = "Software trigger requires an armed Heliotis acquisition.";
            return false;
        }
        if (_stopAcquisitionRequested.load()) {
            if (errorMessage) *errorMessage = "Software trigger is unavailable while Heliotis acquisition is stopping.";
            return false;
        }
        if (!_softwareTriggerAvailable) {
            if (errorMessage) {
                *errorMessage = "Software trigger is unavailable because FrameStart is not configured as On/Software.";
            }
            return false;
        }
    }

    {
        std::lock_guard<std::mutex> triggerLock(_triggerMutex);
        if (_stopAcquisitionRequested.load()) {
            if (errorMessage) *errorMessage = "Software trigger is unavailable while Heliotis acquisition is stopping.";
            return false;
        }
        if (_pendingSoftwareTriggers != 0 || _softwareTriggerInFlight) {
            if (errorMessage) {
                *errorMessage = "The previous Heliotis software trigger is still waiting for its frame.";
            }
            return false;
        }
        ++_pendingSoftwareTriggers;
    }
    _triggerCondition.notify_one();
    return true;
}

bool HeliotisC4Device::startAcquisition(
    const AcquisitionMode mode,
    FrameCallback frameCallback,
    std::string* errorMessage)
{
    if (!frameCallback) {
        if (errorMessage) *errorMessage = "Heliotis acquisition requires a frame callback.";
        return false;
    }

    std::unique_lock<std::mutex> armLock(_acquisitionArmMutex, std::try_to_lock);
    if (!armLock.owns_lock()) {
        if (errorMessage) *errorMessage = "Another Heliotis acquisition arm request is still in progress.";
        return false;
    }

    stopAcquisition();
    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        if (_acquiring || _acquisitionWorkerInstalling || _acquisitionThread.joinable()) {
            if (errorMessage) {
                *errorMessage = "The previous Heliotis acquisition worker is still completing a callback; "
                    "retry after the inactive acquisition status is delivered.";
            }
            return false;
        }
    }

    C4_DEVICE device = nullptr;
    bool softwareTriggered = false;
    bool softwareTriggerAvailable = false;
    bool restoreTriggerSelector = false;
    bool restoreAcquisitionMode = false;
    std::string originalTriggerSelector;
    std::string originalAcquisitionMode;
    std::uint64_t acquisitionId = 0;
    {
        std::scoped_lock lock(_stateMutex, _sdkMutex);
        if (!_device) {
            if (errorMessage) *errorMessage = "Heliotis C4 device is not connected.";
            return false;
        }
        if (_closing) {
            if (errorMessage) *errorMessage = "Heliotis C4 device shutdown is in progress.";
            return false;
        }
        if (_initializing) {
            if (errorMessage) *errorMessage = "Heliotis acquisition cannot start while H8 initialization is running.";
            return false;
        }
        if (_requiresReconnect) {
            if (errorMessage) {
                *errorMessage = "The previous Heliotis acquisition did not stop cleanly. "
                    "Disconnect and reconnect the device before re-arming.";
            }
            return false;
        }

        device = _device;
        acquisitionId = _nextAcquisitionId++;
        const std::string chunkModeActive = readDeviceInteger(device, "ChunkModeActive");
        if (chunkModeActive != "1") {
            log("ChunkModeActive is " + chunkModeActive + " before acquisition; frames may lack part types, "
                "timestamps and geometry. Arming leaves the device preset unchanged.", true);
        }
        const TriggerConfigurationSnapshot triggerSnapshot = readTriggerConfigurationSnapshot(device);
        originalTriggerSelector = triggerSnapshot.selectedSelector;
        if (!triggerSnapshot.selectorReadable) {
            if (errorMessage) {
                *errorMessage = "Could not inspect the Heliotis TriggerSelector before acquisition: "
                    + triggerConfigurationSnapshotSummary(triggerSnapshot);
            }
            return false;
        }
        if (!triggerSnapshot.restoreSucceeded) {
            if (errorMessage) {
                *errorMessage = "Could not restore the Heliotis TriggerSelector after diagnostic inspection: "
                    + triggerSnapshot.restoreError;
            }
            return false;
        }
        const internal::AcquisitionTriggerPlan triggerPlan = internal::evaluateAcquisitionTriggerPlan(
            triggerSnapshot.acquisitionStart,
            triggerSnapshot.frameStart,
            triggerSnapshot.recordingStart);
        if (!triggerPlan.valid) {
            if (errorMessage) *errorMessage = triggerPlan.error;
            return false;
        }
        softwareTriggerAvailable = triggerPlan.usesHostSoftwareTrigger();
        softwareTriggered = softwareTriggerAvailable;
        if (softwareTriggerAvailable) {
            std::string triggerValidationError;
            if (!validateFrameStartSoftwareTrigger(device, &triggerValidationError)) {
                if (errorMessage) *errorMessage = "TriggerSoftware is unavailable for FrameStart: "
                    + triggerValidationError;
                return false;
            }
        }
        std::string acquisitionModeError;
        if (!readDeviceEnumerationValue(
                device, "AcquisitionMode", &originalAcquisitionMode, &acquisitionModeError)) {
            if (errorMessage) {
                *errorMessage = "Could not read AcquisitionMode before arming: " + acquisitionModeError;
            }
            return false;
        }
        // The vendor H8 surface sequence acquires through Continuous mode.
        // Single is a host completion policy: stop after the first copied buffer.
        const std::string requestedAcquisitionMode = "Continuous";
        restoreAcquisitionMode = originalAcquisitionMode != requestedAcquisitionMode;
        if (softwareTriggered) {
            restoreTriggerSelector = originalTriggerSelector != "FrameStart";
        }
        _stopAcquisitionRequested.store(false);
        {
            std::lock_guard<std::mutex> triggerLock(_triggerMutex);
            _pendingSoftwareTriggers = 0;
            _softwareTriggerInFlight = false;
        }
        _softwareTriggeredAcquisition = false;
        _softwareTriggerAvailable = false;
        _acquiring = false;
        _acquisitionWorkerInstalling = true;
        _activeAcquisitionId = 0;
        _deviceLost = false;
        _lastAcquisitionError.clear();
        _acquisitionEndError.clear();
    }

    {
        std::lock_guard<std::mutex> startLock(_acquisitionStartMutex);
        _acquisitionStartCompleted = false;
        _acquisitionStartSucceeded = false;
        _acquisitionStartError.clear();
        _acquisitionWorkerReleased = false;
    }
    try {
        std::thread worker(
            &HeliotisC4Device::acquisitionLoop,
            this,
            device,
            mode,
            softwareTriggered,
            acquisitionId,
            originalTriggerSelector,
            restoreTriggerSelector,
            originalAcquisitionMode,
            restoreAcquisitionMode,
            std::move(frameCallback));
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            _acquisitionThread = std::move(worker);
        }
    } catch (const std::exception& exception) {
        std::string workerError = exception.what();
        setAcquisitionError(workerError);
        {
            std::lock_guard<std::mutex> stateLock(_stateMutex);
            _acquiring = false;
            _acquisitionWorkerInstalling = false;
            _softwareTriggeredAcquisition = false;
            _softwareTriggerAvailable = false;
            _activeAcquisitionId = 0;
        }
        _acquisitionWorkerCondition.notify_all();
        if (errorMessage) *errorMessage = workerError;
        return false;
    }

    bool sdkStartSucceeded = false;
    std::string sdkStartError;
    {
        std::unique_lock<std::mutex> startLock(_acquisitionStartMutex);
        _acquisitionStartCondition.wait(startLock, [this] {
            return _acquisitionStartCompleted;
        });
        sdkStartSucceeded = _acquisitionStartSucceeded;
        sdkStartError = _acquisitionStartError;
    }
    if (!sdkStartSucceeded) {
        std::thread failedWorker;
        {
            std::lock_guard<std::mutex> stateLock(_stateMutex);
            _acquisitionWorkerInstalling = false;
            _softwareTriggeredAcquisition = false;
            _softwareTriggerAvailable = false;
            _acquiring = false;
            _activeAcquisitionId = 0;
            if (_acquisitionThread.joinable()) failedWorker = std::move(_acquisitionThread);
        }
        _acquisitionWorkerCondition.notify_all();
        if (failedWorker.joinable()) failedWorker.join();
        if (sdkStartError.empty()) {
            sdkStartError = "The Heliotis acquisition worker could not start C4Utility acquisition.";
        }
        setAcquisitionError(sdkStartError);
        if (errorMessage) *errorMessage = sdkStartError;
        return false;
    }

    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        _softwareTriggeredAcquisition = softwareTriggered;
        _softwareTriggerAvailable = softwareTriggerAvailable;
        _acquiring = true;
        _acquisitionWorkerInstalling = false;
        _activeAcquisitionId = acquisitionId;
    }
    _acquisitionWorkerCondition.notify_all();
    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        _activeStatusDispatching = true;
        _activeStatusDispatchThreadId = std::this_thread::get_id();
    }
    dispatchStatus(Status::Acquisition, true);
    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        _activeStatusDispatching = false;
        _activeStatusDispatchThreadId = {};
    }
    {
        std::lock_guard<std::mutex> startLock(_acquisitionStartMutex);
        _acquisitionWorkerReleased = true;
    }
    _acquisitionStartCondition.notify_all();
    return true;
}

void HeliotisC4Device::requestStopAcquisition() noexcept
{
    bool shouldNotify = false;
    {
        std::lock_guard<std::mutex> lock(_stateMutex);
        shouldNotify = _acquiring || _acquisitionThread.joinable();
        if (shouldNotify) _stopAcquisitionRequested.store(true);
    }
    if (!shouldNotify) return;

    {
        std::lock_guard<std::mutex> triggerLock(_triggerMutex);
        _pendingSoftwareTriggers = 0;
    }
    _acquisitionStartCondition.notify_all();
    _triggerCondition.notify_all();
}

bool HeliotisC4Device::stopAcquisition(std::string* errorMessage)
{
    const auto endResult = [this, errorMessage] {
        std::string text;
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            text = _acquisitionEndError;
        }
        if (errorMessage != nullptr) *errorMessage = text;
        return text.empty();
    };
    bool callbackThread = false;
    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        callbackThread = (_activeStatusDispatching
                && _activeStatusDispatchThreadId == std::this_thread::get_id())
            || _acquisitionWorkerThreadId == std::this_thread::get_id();
    }
    if (callbackThread) {
        requestStopAcquisition();
        if (errorMessage != nullptr) errorMessage->clear();
        return true;
    }

    // Only one teardown owner may move/join the worker and publish the final
    // inactive state. Without this fence, two synchronous callers can let the
    // second one clear the stop flag while the first is still joining.
    std::lock_guard<std::mutex> stopLock(_acquisitionStopMutex);
    requestStopAcquisition();

    std::thread worker;
    bool workerStopSignalRequired = false;
    bool nothingRunning = false;
    {
        std::unique_lock<std::mutex> lock(_stateMutex);
        _acquisitionWorkerCondition.wait(lock, [this] {
            return !_acquisitionWorkerInstalling;
        });
        nothingRunning = !_acquisitionThread.joinable() && !_acquiring;
        if (!nothingRunning) {
            // requestStopAcquisition() may have run before the installing thread
            // was published. Reassert the stop flag after installation so moving
            // and joining a newly visible worker can never leave it waiting for a
            // trigger indefinitely.
            _stopAcquisitionRequested.store(true);
            workerStopSignalRequired = true;
            worker = std::move(_acquisitionThread);
        }
    }
    if (nothingRunning) return endResult();
    if (workerStopSignalRequired) {
        {
            std::lock_guard<std::mutex> triggerLock(_triggerMutex);
            _pendingSoftwareTriggers = 0;
        }
        _acquisitionStartCondition.notify_all();
        _triggerCondition.notify_all();
    }
    if (worker.joinable() && worker.get_id() == std::this_thread::get_id()) {
        std::lock_guard<std::mutex> lock(_stateMutex);
        _acquisitionThread = std::move(worker);
        if (errorMessage != nullptr) errorMessage->clear();
        return true;
    }
    if (worker.joinable()) {
        worker.join();
    }

    finishAcquisition();
    return endResult();
}

bool HeliotisC4Device::isAcquiring() const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _acquiring;
}

bool HeliotisC4Device::isSoftwareTriggeredAcquisition() const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _acquiring && _softwareTriggeredAcquisition;
}

bool HeliotisC4Device::isSoftwareTriggerAvailable() const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _acquiring && _softwareTriggerAvailable;
}

DeviceIdentity HeliotisC4Device::identity() const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _identity;
}

bool HeliotisC4Device::isDeviceLost() const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _deviceLost;
}

bool HeliotisC4Device::answers() const
{
    std::scoped_lock lock(_stateMutex, _sdkMutex);
    if (!_device || _closing || _initializing || _acquiring || _acquisitionWorkerInstalling) return true;
    return deviceAnswers(_device);
}

bool HeliotisC4Device::requiresReconnect() const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _requiresReconnect;
}

std::string HeliotisC4Device::lastAcquisitionError() const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _lastAcquisitionError;
}

bool HeliotisC4Device::copyFrame(
    const C4_BUFFER buffer,
    Frame* frame,
    std::string* errorMessage) const
{
    using Reason = HeliotisRangeRejection::Reason;
    if (!buffer || !frame) {
        if (errorMessage) *errorMessage = "C4Utility returned an invalid acquisition buffer.";
        return false;
    }

    std::int64_t partCount = 0;
    if (!checkBufferOperation(C4Buf_getNumParts(buffer, &partCount), "C4Buf_getNumParts", errorMessage) || partCount <= 0) {
        if (errorMessage && errorMessage->empty()) *errorMessage = "C4Utility buffer has no data parts.";
        return false;
    }

    // Device data is never rejected for a validation reason: a deviation is fitted, published
    // and counted in the fixed-capacity per-frame record, so recording it never allocates.
    Frame copied;
    const auto partCountValue = static_cast<std::uint32_t>(
        (std::min<std::int64_t>)(partCount, (std::numeric_limits<std::uint32_t>::max)()));
    std::int64_t chunkPartCount = 0;
    const C4HDL_ERROR chunkPartCountResult = C4Buf_readInteger(buffer, "ChunkPartCount", &chunkPartCount);
    if (chunkPartCountResult == C4HDL_ERR_SUCCESS && chunkPartCount != partCount) {
        copied.anomalies.note(Reason::InvalidLayout, HeliotisRangeRejection::noPart, partCountValue, 0U, 0U,
            static_cast<std::uint64_t>(partCount),
            chunkPartCount > 0 ? static_cast<std::uint64_t>(chunkPartCount) : 0U);
    }

    // h8SurfSimple requires only multipart identity chunks.  Geometry chunks
    // are optional: preserve them when the device emits them, but never reject
    // an otherwise valid payload because they are absent.
    Scan3dGeometry scan3dGeometry;
    std::string scan3dGeometryError;
    const bool hasScan3dGeometry = readScan3dGeometry(
        buffer, &scan3dGeometry, &scan3dGeometryError);
    if (!hasScan3dGeometry) {
        log("C4Utility frame has no complete Scan3d geometry metadata: "
            + (scan3dGeometryError.empty()
                ? std::string("the optional geometry chunks are unavailable")
                : scan3dGeometryError)
            + ". Range capture remains valid, but physical grid reconstruction is unavailable.", true);
    }

    std::int64_t chunkFrameId = 0;
    if (C4Buf_readInteger(buffer, "ChunkFrameID", &chunkFrameId) == C4HDL_ERR_SUCCESS && chunkFrameId >= 0) {
        copied.nativeFrameId = static_cast<std::uint64_t>(chunkFrameId);
        copied.frameId = std::to_string(chunkFrameId);
    }
    std::int64_t chunkTimestamp = 0;
    if (C4Buf_readInteger(buffer, "ChunkTimestamp", &chunkTimestamp) == C4HDL_ERR_SUCCESS && chunkTimestamp >= 0) {
        copied.timestampNs = static_cast<std::uint64_t>(chunkTimestamp);
    }
    copied.parts.reserve(static_cast<std::size_t>(partCount));
    std::string lastPartError;
    for (std::int64_t partIndex = 0; partIndex < partCount; ++partIndex) {
        const auto ordinal = static_cast<std::uint32_t>(partIndex);
        // A part with no data at all is absent and counted; every other part still publishes.
        const auto absent = [&](const std::string& detail) {
            copied.anomalies.note(Reason::MissingData, ordinal, partCountValue, 0U, 0U, 0U, 0U);
            lastPartError = detail;
        };
        const C4HDL_ERROR partSelectorResult = C4Buf_writeInteger(buffer, "ChunkPartSelector", partIndex);
        if (partSelectorResult != C4HDL_ERR_SUCCESS) {
            const std::string detail = operationError("C4Buf_writeInteger(ChunkPartSelector)", partSelectorResult);
            absent(detail);
            continue;
        }
        std::string metadataError;
        const std::string partName = readSdkString(
            [buffer](char* text, std::size_t* size) {
                return C4Buf_readString(buffer, "ChunkPartType", text, size);
            },
            &metadataError);
        const bool hasPartType = metadataError.empty() && !partName.empty();
        FramePartKind partKind = hasPartType
            ? framePartKind(partName)
            : FramePartKind::Unknown;

        std::int64_t pixelFormat = 0;
        std::string pixelFormatName;
        bool sampleStorageKnown = false;
        SampleStorage sampleStorage = SampleStorage::Uint16;
        const C4HDL_ERROR pixelFormatResult = C4Buf_getPartPixelformat(
            buffer, partIndex, &pixelFormat);
        if (pixelFormatResult == C4HDL_ERR_SUCCESS) {
            std::string pixelFormatError;
            pixelFormatName = readSdkString(
                [buffer, pixelFormat](char* text, std::size_t* size) {
                    return C4Buf_getPixelformatName(buffer, pixelFormat, text, size);
                },
                &pixelFormatError);
            if (pixelFormatError.empty() && !pixelFormatName.empty()) {
                if (usesFloatingPointSamples(pixelFormatName)) {
                    sampleStorage = SampleStorage::Float64;
                    sampleStorageKnown = true;
                } else if (sourceBitsPerSample(pixelFormatName) != 0
                           || lowerCase(pixelFormatName).find("mono") != std::string::npos
                           || lowerCase(pixelFormatName).find("uint") != std::string::npos
                           || lowerCase(pixelFormatName).find("int") != std::string::npos) {
                    sampleStorage = SampleStorage::Uint16;
                    sampleStorageKnown = true;
                }
            }
        }

        std::vector<std::int64_t> dimensions;
        std::string dimensionDiagnostic;
        const bool dimensionsRead = readBufferPartDimensions(
            buffer, partIndex, &dimensions, &dimensionDiagnostic);
        std::uint64_t declaredSamples = 1;
        bool usableDimensions = dimensionsRead && !dimensions.empty();
        if (usableDimensions) {
            for (const std::int64_t dimension : dimensions) {
                if (dimension <= 0
                    || dimension > static_cast<std::int64_t>((std::numeric_limits<std::uint32_t>::max)())
                    || declaredSamples > (std::numeric_limits<std::uint32_t>::max)() / static_cast<std::uint64_t>(dimension)) {
                    usableDimensions = false;
                    break;
                }
                declaredSamples *= static_cast<std::uint64_t>(dimension);
            }
            usableDimensions = usableDimensions && declaredSamples > 0;
        }

        // A format the SDK does not name is mapped to the nearest storage: the typed getter that
        // reports data, Uint16 when both do. Bytes that are not a whole number of samples publish
        // as raw Mono8 below. Nothing is dropped because the format is unknown.
        bool formatFitted = false;
        std::optional<std::uint32_t> probedBytes;
        if (!sampleStorageKnown) {
            formatFitted = true;
            std::string uint16Diagnostic;
            std::string floatDiagnostic;
            const auto uint16Bytes = queryBufferPartBytes<std::uint16_t>(
                "C4Buf_getDataPartUint16",
                [buffer, partIndex](std::uint16_t* data, std::uint32_t* capacity) {
                    return C4Buf_getDataPartUint16(buffer, partIndex, data, capacity);
                },
                &uint16Diagnostic);
            const auto floatBytes = queryBufferPartBytes<double>(
                "C4Buf_getDataPartFloat",
                [buffer, partIndex](double* data, std::uint32_t* capacity) {
                    return C4Buf_getDataPartFloat(buffer, partIndex, data, capacity);
                },
                &floatDiagnostic);
            if (!uint16Bytes && !floatBytes) {
                const std::string detail = "neither typed data getter supplied a size."
                    + (uint16Diagnostic.empty() ? std::string() : " Uint16: " + uint16Diagnostic)
                    + (floatDiagnostic.empty() ? std::string() : " Float: " + floatDiagnostic);
                absent(detail);
                continue;
            }
            sampleStorageKnown = true;
            sampleStorage = uint16Bytes ? SampleStorage::Uint16 : SampleStorage::Float64;
            probedBytes = uint16Bytes ? uint16Bytes : floatBytes;
        }
        const std::size_t sampleSize = sampleStorage == SampleStorage::Float64
            ? sizeof(double) : sizeof(std::uint16_t);

        // Offer the declared size first; the SDK reports the size it really holds, so a short
        // or longer payload is read as delivered. Without a usable declared shape, or when the
        // declaration exceeds the SDK's 32-bit capacity, offer the size the SDK reports.
        const std::uint64_t declaredBytes = usableDimensions ? declaredSamples * sampleSize : 0U;
        std::uint64_t offerBytes = declaredBytes;
        if (!usableDimensions || offerBytes > (std::numeric_limits<std::uint32_t>::max)()) {
            std::string sizeDiagnostic;
            std::optional<std::uint32_t> reported = probedBytes;
            if (!reported) {
                reported = sampleStorage == SampleStorage::Float64
                    ? queryBufferPartBytes<double>(
                        "C4Buf_getDataPartFloat",
                        [buffer, partIndex](double* data, std::uint32_t* capacity) {
                            return C4Buf_getDataPartFloat(buffer, partIndex, data, capacity);
                        },
                        &sizeDiagnostic)
                    : queryBufferPartBytes<std::uint16_t>(
                        "C4Buf_getDataPartUint16",
                        [buffer, partIndex](std::uint16_t* data, std::uint32_t* capacity) {
                            return C4Buf_getDataPartUint16(buffer, partIndex, data, capacity);
                        },
                        &sizeDiagnostic);
            }
            if (!reported) {
                absent(sizeDiagnostic.empty() ? dimensionDiagnostic : sizeDiagnostic);
                continue;
            }
            offerBytes = *reported;
        }

        double fixedPointScale = 1.0;
        if (sampleStorage == SampleStorage::Uint16
            && C4Buf_readFloat(buffer, "ChunkPartFixpointScaling", &fixedPointScale) == C4HDL_ERR_SUCCESS) {
            if (!std::isfinite(fixedPointScale)) {
                if (partKind == FramePartKind::Range) {
                    log("Preserving typed Range part [index=" + std::to_string(partIndex)
                        + "] as an uncalibrated raw preview because ChunkPartFixpointScaling is not finite.", true);
                    partKind = FramePartKind::Unknown;
                }
                fixedPointScale = 1.0;
            }
        }

        std::vector<std::uint16_t> words;
        std::vector<double> doubles;
        std::uint32_t reportedBeyondBuffer = 0;
        std::string copyDiagnostic;
        const auto deliveredBytes = sampleStorage == SampleStorage::Float64
            ? copyBufferPartBytes<double>(
                static_cast<std::uint32_t>(offerBytes),
                "C4Buf_getDataPartFloat",
                [buffer, partIndex](double* data, std::uint32_t* capacity) {
                    return C4Buf_getDataPartFloat(buffer, partIndex, data, capacity);
                },
                &doubles, &reportedBeyondBuffer, &copyDiagnostic)
            : copyBufferPartBytes<std::uint16_t>(
                static_cast<std::uint32_t>(offerBytes),
                "C4Buf_getDataPartUint16",
                [buffer, partIndex](std::uint16_t* data, std::uint32_t* capacity) {
                    return C4Buf_getDataPartUint16(buffer, partIndex, data, capacity);
                },
                &words, &reportedBeyondBuffer, &copyDiagnostic);
        if (!deliveredBytes) {
            absent(copyDiagnostic);
            continue;
        }

        const std::uint64_t requiredBytes = usableDimensions ? declaredBytes : *deliveredBytes;
        const auto whole = partfit::wholeSamples(*deliveredBytes, sampleSize);
        FramePart part;
        partfit::Shape shape;
        if (whole.remainderBytes != 0U) {
            // Not a whole number of samples: no sample format fits, so publish the bytes as raw Mono8.
            part.samples = partfit::rawBytes(
                sampleStorage == SampleStorage::Float64
                    ? static_cast<const void*>(doubles.data()) : static_cast<const void*>(words.data()),
                *deliveredBytes);
            shape = partfit::fitShape(false, 0U, 0U, *deliveredBytes);
            partKind = FramePartKind::Unknown;
            fixedPointScale = 1.0;
            copied.anomalies.note(Reason::UnsupportedFormat, ordinal, partCountValue,
                shape.width, shape.height, *deliveredBytes, requiredBytes);
        } else {
            if (sampleStorage == SampleStorage::Float64) {
                doubles.resize(static_cast<std::size_t>(whole.samples));
                part.samples = std::move(doubles);
            } else {
                words.resize(static_cast<std::size_t>(whole.samples));
                part.samples = std::move(words);
            }
            shape = partfit::fitShape(usableDimensions,
                usableDimensions ? static_cast<std::uint64_t>(dimensions[0]) : 0U,
                declaredSamples, whole.samples);
            const Reason shapeReason = partfit::anomalyReason(shape.outcome);
            if (shapeReason != Reason::None) {
                copied.anomalies.note(shapeReason, ordinal, partCountValue, shape.width, shape.height,
                    *deliveredBytes, requiredBytes);
            } else if (formatFitted) {
                copied.anomalies.note(Reason::UnsupportedFormat, ordinal, partCountValue,
                    shape.width, shape.height, *deliveredBytes, requiredBytes);
            }
        }
        if (reportedBeyondBuffer != 0U) {
            // The SDK claimed more bytes than the buffer offered; only the offered bytes are read.
            copied.anomalies.note(Reason::TruncatedData, ordinal, partCountValue, shape.width, shape.height,
                *deliveredBytes, reportedBeyondBuffer);
        }
        part.kind = partKind;
        part.name = partName;
        part.pixelFormat = pixelFormatName;
        part.width = shape.width;
        part.height = shape.height;
        part.bitsPerSample = whole.remainderBytes != 0U ? std::uint8_t{8} : sourceBitsPerSample(pixelFormatName);
        part.sampleScale = fixedPointScale;
        if (pixelFormatResult == C4HDL_ERR_SUCCESS) part.reportedPixelFormatCode = pixelFormat;
        part.reportedPartIndex = partIndex;
        if (dimensionsRead) part.reportedDimensions = std::move(dimensions);
        part.reportedGetter = sampleStorage == SampleStorage::Float64
            ? FramePartGetter::Float64 : FramePartGetter::Uint16;
        copied.parts.push_back(std::move(part));
    }

    if (copied.parts.empty()) {
        // Every part held no data at all; there is nothing to publish.
        if (errorMessage) {
            *errorMessage = "C4Utility returned no data in any part."
                + (lastPartError.empty() ? std::string() : " Last part error: " + lastPartError);
        }
        return false;
    }
    if (hasScan3dGeometry) {
        copied.scan3dGeometry = std::move(scan3dGeometry);
    }
    *frame = std::move(copied);
    return true;
}

void HeliotisC4Device::acquisitionLoop(
    const C4_DEVICE device,
    const AcquisitionMode mode,
    const bool softwareTriggered,
    const std::uint64_t acquisitionId,
    std::string originalTriggerSelector,
    const bool restoreTriggerSelector,
    std::string originalAcquisitionMode,
    const bool restoreAcquisitionMode,
    FrameCallback frameCallback)
{
    constexpr std::int64_t bufferCount = 4;
    {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        _acquisitionWorkerThreadId = std::this_thread::get_id();
    }

    bool sdkStartSucceeded = false;
    std::string sdkStartError;
    bool triggerSelectorApplyAttempted = false;
    {
        std::lock_guard<std::mutex> lock(_sdkMutex);
        if (restoreAcquisitionMode) {
            std::string modeApplyError;
            if (!writeAndVerifyEnumeration(
                    device, "AcquisitionMode", "Continuous", &modeApplyError)) {
                sdkStartError = "AcquisitionMode=Continuous apply failed: " + modeApplyError;
            }
        }
        if (sdkStartError.empty() && softwareTriggered) {
            triggerSelectorApplyAttempted = true;
            std::string selectorApplyError;
            if (!writeAndVerifyEnumeration(
                    device, "TriggerSelector", "FrameStart", &selectorApplyError)) {
                sdkStartError = "TriggerSelector=FrameStart apply failed: " + selectorApplyError;
            }
        }
        if (sdkStartError.empty()) {
            const C4HDL_ERROR startResult = C4Dev_startAcquisition(device, bufferCount);
            sdkStartSucceeded = startResult == C4HDL_ERR_SUCCESS;
            if (!sdkStartSucceeded) {
                sdkStartError = operationError("C4Dev_startAcquisition", startResult);
            }
        }
        if (!sdkStartSucceeded) {
            if (triggerSelectorApplyAttempted && restoreTriggerSelector) {
                std::string restoreError;
                if (!writeAndVerifyEnumeration(
                        device, "TriggerSelector", originalTriggerSelector, &restoreError)) {
                    sdkStartError += "; TriggerSelector rollback failed: " + restoreError;
                }
            }
            if (restoreAcquisitionMode) {
                std::string restoreError;
                if (!writeAndVerifyEnumeration(
                        device, "AcquisitionMode", originalAcquisitionMode, &restoreError)) {
                    sdkStartError += "; AcquisitionMode rollback failed: " + restoreError;
                }
            }
        }
    }
    {
        std::lock_guard<std::mutex> startLock(_acquisitionStartMutex);
        _acquisitionStartSucceeded = sdkStartSucceeded;
        _acquisitionStartError = sdkStartError;
        _acquisitionStartCompleted = true;
    }
    _acquisitionStartCondition.notify_all();
    if (!sdkStartSucceeded) {
        std::lock_guard<std::mutex> stateLock(_stateMutex);
        _acquisitionWorkerThreadId = {};
        return;
    }

    {
        std::unique_lock<std::mutex> startLock(_acquisitionStartMutex);
        _acquisitionStartCondition.wait(startLock, [this] {
            return _acquisitionWorkerReleased;
        });
    }
    // C4Dev_getBuffer takes milliseconds. The vendor H8 surface sequence calls
    // TriggerSoftware and immediately enters one uninterrupted ten-second wait.
    // No feature access or logging may split those two SDK calls. Automatic and
    // external paths retain short polls for responsive cancellation. The library
    // has no call that ends a wait, so a stop during the software wait lasts as
    // long as that wait.
    constexpr auto bufferTimeout = std::chrono::seconds(10);
    constexpr auto bufferPollTimeout = std::chrono::milliseconds(100);
    std::size_t receivedFrameCount = 0;
    bool waitingLogged = false;
    bool lost = false;
    // A software request ends by itself after its one wait. Only the other routes can
    // poll for ever, so only they ask whether the device is still there.
    using Watch = internal::ConnectionWatch;
    std::optional<Watch> watch;
    if (!softwareTriggered) {
        watch.emplace(
            [this, device] {
                std::lock_guard<std::mutex> lock(_sdkMutex);
                return deviceAnswers(device);
            },
            Watch::Clock::now());
    }
    while (!_stopAcquisitionRequested.load()) {
        bool executeSoftwareTrigger = softwareTriggered;
        if (softwareTriggered) {
            std::unique_lock<std::mutex> triggerLock(_triggerMutex);
            _triggerCondition.wait(triggerLock, [this] {
                return _stopAcquisitionRequested.load() || _pendingSoftwareTriggers != 0;
            });
            if (_stopAcquisitionRequested.load()) break;
            --_pendingSoftwareTriggers;
            _softwareTriggerInFlight = true;
        }

        C4_BUFFER buffer = nullptr;
        Frame frame;
        std::string error;
        C4HDL_ERROR result = C4HDL_ERR_ERROR;
        auto logicalWaitStarted = std::chrono::steady_clock::now();
        const auto sdkBufferWaitTimeout = softwareTriggered
            ? std::chrono::duration_cast<std::chrono::milliseconds>(bufferTimeout)
            : bufferPollTimeout;
        bool triggerIssued = !executeSoftwareTrigger;
        while (!_stopAcquisitionRequested.load()) {
            const auto pollStarted = std::chrono::steady_clock::now();
            error.clear();
            result = C4HDL_ERR_SUCCESS;
            C4HDL_ERROR getBufferResult = C4HDL_ERR_SUCCESS;
            bool getBufferFailed = false;
            {
                std::lock_guard<std::mutex> lock(_sdkMutex);
                if (_stopAcquisitionRequested.load()) {
                    result = C4HDL_ERR_ERROR;
                    error = "Acquisition stop requested before the next C4Utility operation.";
                } else if (!triggerIssued) {
                    logicalWaitStarted = std::chrono::steady_clock::now();
                    // Match the installed C h8SurfSimple hot path here:
                    // TriggerSelector was pinned before SDK start, so execute
                    // the command without another selector write and enter
                    // getBuffer immediately afterward.
                    triggerIssued = true;
                    const C4HDL_ERROR triggerResult = C4Dev_executeCommand(device, "TriggerSoftware");
                    if (triggerResult != C4HDL_ERR_SUCCESS) {
                        result = triggerResult;
                        error = operationError("C4Dev_executeCommand(TriggerSoftware)", triggerResult);
                    }
                }
                if (result == C4HDL_ERR_SUCCESS) {
                    // Keep this call immediately after TriggerSoftware. In
                    // particular, do not add feature reads, selector writes, or
                    // logging between these two SDK operations.
                    getBufferResult = C4Dev_getBuffer(device, &buffer, sdkBufferWaitTimeout.count());
                    result = getBufferResult;
                    getBufferFailed = getBufferResult != C4HDL_ERR_SUCCESS;
                    if (getBufferFailed) {
                        error = operationError("C4Dev_getBuffer", getBufferResult);
                    }
                }
                if (result == C4HDL_ERR_SUCCESS) {
                    bool copied = false;
                    try {
                        copied = copyFrame(buffer, &frame, &error);
                    } catch (const std::exception& exception) {
                        error = exception.what();
                    } catch (...) {
                        error = "An unknown exception occurred while copying a C4Utility buffer.";
                    }
                    const C4HDL_ERROR releaseResult = C4Buf_release(buffer);
                    buffer = nullptr;
                    if (!copied && error.empty()) error = "C4Utility could not copy an acquisition buffer.";
                    if (releaseResult != C4HDL_ERR_SUCCESS && error.empty()) {
                        error = operationError("C4Buf_release", releaseResult);
                    }
                    if (!error.empty()) result = C4HDL_ERR_ERROR;
                } else if (error.empty()) {
                    error = operationError("C4Utility acquisition", result);
                }
            }

            if (result == C4HDL_ERR_SUCCESS) break;
            if (_stopAcquisitionRequested.load()) break;

            const auto now = std::chrono::steady_clock::now();
            const auto pollWait = std::chrono::duration_cast<std::chrono::milliseconds>(now - pollStarted);
            // Only a failed getBuffer wait may be treated as a timeout. Copy,
            // metadata, release, and software-command failures must terminate
            // with their real error even when they took longer than one poll.
            if (getBufferFailed
                && isLikelyTimeoutError(error, getBufferResult, pollWait, sdkBufferWaitTimeout)) {
                if (softwareTriggered) {
                    std::string diagnosis;
                    {
                        // The vendor wait has already completed. Diagnostics are
                        // safe here because this logical request is now terminal.
                        std::lock_guard<std::mutex> lock(_sdkMutex);
                        diagnosis = acquisitionStallDiagnosis(device);
                    }
                    log("Software-triggered frame timed out: " + diagnosis + ".", true);
                    error = "TriggerSoftware succeeded, but C4Dev_getBuffer timed out after "
                        + std::to_string(sdkBufferWaitTimeout.count())
                        + " ms; this acquisition is being stopped so the completed request cannot block the next arm. "
                        + error;
                    break;
                }
                // A stop that began while the device was asked is not a loss.
                if (watch->lost(now) && !_stopAcquisitionRequested.load()) {
                    lost = true;
                    error = internal::kDeviceLostMessage;
                    break;
                }
                if (!waitingLogged && now - logicalWaitStarted >= bufferTimeout) {
                    waitingLogged = true;
                    log("No image arrived for 10 seconds; the acquisition keeps waiting for the device.");
                }
                continue;
            }
            break;
        }

        // Host-side Live may accept the next command as soon as its frame has
        // been copied. Host-side Single keeps the command in flight until
        // disarm so a fast caller cannot queue a second command that the worker
        // would necessarily discard after delivering its one frame.
        if (executeSoftwareTrigger && mode == AcquisitionMode::Continuous) {
            std::lock_guard<std::mutex> triggerLock(_triggerMutex);
            _softwareTriggerInFlight = false;
        }

        if (result != C4HDL_ERR_SUCCESS) {
            if (_stopAcquisitionRequested.load()) break;
            if (lost) {
                std::lock_guard<std::mutex> lock(_stateMutex);
                _deviceLost = true;
            }
            setAcquisitionError(error.empty() ? "C4Utility acquisition failed." : error);
            break;
        }

        if (watch) watch->heard(Watch::Clock::now());
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            frame.sequence = _nextFrameSequence++;
        }
        ++receivedFrameCount;
        try {
            frameCallback(std::move(frame));
        } catch (const std::exception& exception) {
            setAcquisitionError(exception.what());
            break;
        } catch (...) {
            setAcquisitionError("An unknown exception occurred in the Heliotis frame callback.");
            break;
        }
        if (mode == AcquisitionMode::SingleFrame) break;
    }

    C4HDL_ERROR stopResult = C4HDL_ERR_ERROR;
    std::string sdkStopError;
    std::string triggerSelectorRestoreError;
    std::string acquisitionModeRestoreError;
    {
        std::lock_guard<std::mutex> lock(_sdkMutex);
        stopResult = C4Dev_stopAcquisition(device);
        if (stopResult != C4HDL_ERR_SUCCESS) {
            sdkStopError = operationError("C4Dev_stopAcquisition", stopResult);
        } else {
            if (restoreTriggerSelector) {
                (void)writeAndVerifyEnumeration(
                    device, "TriggerSelector", originalTriggerSelector, &triggerSelectorRestoreError);
            }
            if (restoreAcquisitionMode) {
                (void)writeAndVerifyEnumeration(
                    device, "AcquisitionMode", originalAcquisitionMode, &acquisitionModeRestoreError);
            }
        }
    }
    if (stopResult != C4HDL_ERR_SUCCESS) {
        const std::string endError = "Acquisition stop failed [arm=" + std::to_string(acquisitionId)
            + "]: " + sdkStopError + ". Disconnect and reconnect before re-arming.";
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            _requiresReconnect = true;
            _acquisitionEndError = endError;
        }
        // Ending the acquisition of a lost device fails as a matter of course; its loss stays the reason.
        if (!lost) setAcquisitionError(endError);
    } else if (!triggerSelectorRestoreError.empty() || !acquisitionModeRestoreError.empty()) {
        std::string restorationError;
        if (!triggerSelectorRestoreError.empty()) {
            restorationError = "TriggerSelector restore failed: " + triggerSelectorRestoreError;
        }
        if (!acquisitionModeRestoreError.empty()) {
            if (!restorationError.empty()) restorationError += "; ";
            restorationError += "AcquisitionMode restore failed: " + acquisitionModeRestoreError;
        }
        const std::string endError = "Acquisition restoration failed [arm="
            + std::to_string(acquisitionId) + "]: " + restorationError;
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            _acquisitionEndError = endError;
        }
        const std::string existingError = lastAcquisitionError();
        if (!lost) setAcquisitionError((existingError.empty() ? std::string() : existingError + "; ") + endError);
    }
    finishAcquisition();
}

void HeliotisC4Device::finishAcquisition()
{
    bool wasAcquiring = false;
    {
        std::lock_guard<std::mutex> lock(_stateMutex);
        wasAcquiring = _acquiring;
        _acquiring = false;
        _acquisitionWorkerInstalling = false;
        _softwareTriggeredAcquisition = false;
        _softwareTriggerAvailable = false;
        _activeAcquisitionId = 0;
    }
    _acquisitionWorkerCondition.notify_all();
    {
        std::lock_guard<std::mutex> triggerLock(_triggerMutex);
        _pendingSoftwareTriggers = 0;
        _softwareTriggerInFlight = false;
    }
    _stopAcquisitionRequested.store(false);
    if (wasAcquiring) dispatchStatus(Status::Acquisition, false);
    {
        std::lock_guard<std::mutex> lock(_stateMutex);
        if (_acquisitionWorkerThreadId == std::this_thread::get_id()) {
            _acquisitionWorkerThreadId = {};
        }
    }
}

void HeliotisC4Device::log(const std::string& message, const bool warning) const
{
    if (_log) _log(message, warning);
}

void HeliotisC4Device::setAcquisitionError(std::string message)
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    _lastAcquisitionError = std::move(message);
}

HeliotisC4Device::CallbackId HeliotisC4Device::registerStatusCallback(StatusCallback callback)
{
    if (!callback) return 0;
    std::lock_guard<std::mutex> lock(_stateMutex);
    const CallbackId id = _nextCallbackId++;
    _statusCallbacks.emplace(id, std::move(callback));
    return id;
}

bool HeliotisC4Device::deregisterStatusCallback(const CallbackId id)
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _statusCallbacks.erase(id) != 0;
}

void HeliotisC4Device::dispatchConnectionStatus(const bool connected)
{
    dispatchStatus(Status::Connection, connected);
}

void HeliotisC4Device::dispatchStatus(const Status status, const bool active)
{
    std::vector<StatusCallback> callbacks;
    {
        std::lock_guard<std::mutex> lock(_stateMutex);
        callbacks.reserve(_statusCallbacks.size());
        for (const auto& [id, callback] : _statusCallbacks) callbacks.push_back(callback);
    }
    for (std::size_t index = 0; index < callbacks.size(); ++index) {
        try {
            callbacks[index](status, active);
        } catch (const std::exception& exception) {
            log("Status callback " + std::to_string(index)
                + " threw an exception: " + exception.what(), true);
        } catch (...) {
            log("Status callback " + std::to_string(index)
                + " threw an unknown exception.", true);
        }
    }
}

} // namespace heliotis
