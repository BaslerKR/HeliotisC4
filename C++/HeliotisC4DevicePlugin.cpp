// HeliotisC4 plugin for the Playground Plugin SDK v1: discovery, parameters,
// actions and status of one heliInspect H8 device through the neutral core.
#include "HeliotisC4.h"
#include "HeliotisC4System.h"
#include "HeliotisFrameConversion.h"
#include "Internal/C4UtilitySdkRuntime.h"
#include "Internal/HeliotisConnectionWatch.h"
#include "Internal/HeliotisFeatureFloat.h"

#include <Playground/DevicePlugin.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

using namespace playground;
namespace fs = std::filesystem;

constexpr const char* kParameterScope = "Device";
constexpr const char* kInitConfirmMessage = "StageInit can move the stage. Confirm that the cell is clear.";
constexpr const char* kStaleWhileCapturing = "Not current while acquisition is running.";

[[nodiscard]] std::string envValue(const char* name)
{
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

void setEnvValue(const char* name, const std::string& value)
{
#if defined(_WIN32)
    _putenv_s(name, value.c_str());
#else
    ::setenv(name, value.c_str(), 1);
#endif
}

[[nodiscard]] std::string trimmed(std::string value)
{
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

[[nodiscard]] fs::path normalizedAbsolute(const fs::path& path)
{
    std::error_code error;
    fs::path absolute = fs::absolute(path, error);
    return (error ? path : absolute).lexically_normal();
}

[[nodiscard]] bool samePath(const fs::path& left, const fs::path& right)
{
    if (left.empty() || right.empty()) return false;
    std::error_code error;
    const fs::path a = fs::weakly_canonical(left, error);
    const fs::path b = fs::weakly_canonical(right, error);
    std::string x = (error ? normalizedAbsolute(left) : a).generic_string();
    std::string y = (error ? normalizedAbsolute(right) : b).generic_string();
#if defined(_WIN32)
    std::transform(x.begin(), x.end(), x.begin(), ::tolower);
    std::transform(y.begin(), y.end(), y.begin(), ::tolower);
#endif
    return x == y;
}

[[nodiscard]] bool isCompleteRuntime(const std::string& root)
{
    return !root.empty()
        && heliotis::internal::C4UtilitySdkRuntime::fromRoot(fs::path(root)).isRuntimeComplete();
}

[[nodiscard]] std::string encodeIdPart(const std::string& part)
{
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string encoded;
    for (const unsigned char c : part) {
        if (c == '%' || c == '|' || c == '\n' || c == '\r' || c == '\0' || c < 0x20U || c == 0x7FU) {
            encoded.push_back('%');
            encoded.push_back(hex[c >> 4U]);
            encoded.push_back(hex[c & 0xFU]);
        } else {
            encoded.push_back(static_cast<char>(c));
        }
    }
    return encoded;
}

/** Stable device id from the interface and device names; never from search indexes. */
[[nodiscard]] std::string stableId(const heliotis::DeviceDescriptor& device)
{
    return encodeIdPart(device.interfaceName) + "|" + encodeIdPart(device.deviceName);
}

[[nodiscard]] DeviceErrorKind kindForError(const std::string& message)
{
    const auto contains = [&message](const char* text) { return message.find(text) != std::string::npos; };
    if (contains("no longer present") || contains("identity changed")) return DeviceErrorKind::NotFound;
    if (contains("did not stop cleanly") || contains("Disconnect and reconnect")) {
        return DeviceErrorKind::Unavailable;
    }
    if (contains("was cancelled")) return DeviceErrorKind::Cancelled;
    if (contains("is not connected")) return DeviceErrorKind::Disconnected;
    if (contains("unavailable while") || contains("shutdown is in progress")) return DeviceErrorKind::Busy;
    if (contains("Invalid")) return DeviceErrorKind::InvalidValue;
    return DeviceErrorKind::Failed;
}

[[nodiscard]] DeviceError deviceError(const std::string& message)
{
    return DeviceError(message.empty() ? std::string("The Heliotis C4 operation failed.") : message,
                       kindForError(message));
}

/** Category text to the bounded tree path, as the retired panel built it. */
[[nodiscard]] std::vector<std::string> categorySegments(const std::string& path)
{
    constexpr std::size_t depthLimit = 8;
    constexpr std::size_t segmentLimit = 96;
    std::vector<std::string> segments;
    std::size_t begin = 0;
    while (begin <= path.size() && segments.size() < depthLimit) {
        const std::size_t end = path.find('/', begin);
        const std::size_t length = end == std::string::npos ? path.size() - begin : end - begin;
        std::string segment = trimmed(path.substr(begin, length));
        if (segment.size() > segmentLimit) {
            std::size_t cut = segmentLimit;
            while (cut > 0 && (static_cast<unsigned char>(segment[cut]) & 0xC0U) == 0x80U) --cut;
            segment.resize(cut);
        }
        if (!segment.empty() && segment.find('\0') == std::string::npos) segments.push_back(std::move(segment));
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    return segments;
}

[[nodiscard]] std::optional<ParameterType> parameterType(const heliotis::FeatureType type)
{
    switch (type) {
    case heliotis::FeatureType::Integer: return ParameterType::Integer;
    case heliotis::FeatureType::Float: return ParameterType::Real;
    case heliotis::FeatureType::Boolean: return ParameterType::Boolean;
    case heliotis::FeatureType::String: return ParameterType::Text;
    case heliotis::FeatureType::Enumeration: return ParameterType::Choice;
    case heliotis::FeatureType::Command: return ParameterType::Text;
    default: return std::nullopt;
    }
}

/** Parses the value text of one feature snapshot entry. */
[[nodiscard]] std::optional<ParameterValue> parameterValue(const heliotis::FeatureType type,
                                                           const std::string& text)
{
    switch (type) {
    case heliotis::FeatureType::Integer: {
        char* end = nullptr;
        const long long value = std::strtoll(text.c_str(), &end, 10);
        if (text.empty() || end == text.c_str() || *end != '\0') return std::nullopt;
        return ParameterValue{static_cast<std::int64_t>(value)};
    }
    case heliotis::FeatureType::Float: {
        const auto value = heliotis::internal::parseFeatureFloat(text);
        return value ? std::optional<ParameterValue>{ParameterValue{*value}} : std::nullopt;
    }
    case heliotis::FeatureType::Boolean:
        if (text == "1" || text == "true") return ParameterValue{true};
        if (text == "0" || text == "false") return ParameterValue{false};
        return std::nullopt;
    case heliotis::FeatureType::String:
    case heliotis::FeatureType::Enumeration:
        return ParameterValue{text};
    default:
        return std::nullopt;
    }
}

/** Encodes a validated value as feature text; floats stay locale-independent. */
[[nodiscard]] std::string parameterText(const ParameterValue& value)
{
    if (const auto* integer = std::get_if<std::int64_t>(&value)) return std::to_string(*integer);
    if (const auto* flag = std::get_if<bool>(&value)) return *flag ? "1" : "0";
    if (const auto* number = std::get_if<double>(&value)) {
        return heliotis::internal::formatFeatureFloat(*number);
    }
    return std::get<std::string>(value);
}

#if defined(_WIN32)
/** Owns the selected C4Hdl module and its registered DLL directories. */
struct RuntimeLibrary {
    ~RuntimeLibrary()
    {
        if (module != nullptr) FreeLibrary(module);
        for (auto it = cookies.crbegin(); it != cookies.crend(); ++it) RemoveDllDirectory(*it);
    }

    HMODULE module = nullptr;
    std::vector<DLL_DIRECTORY_COOKIE> cookies;
};

[[nodiscard]] std::unique_ptr<RuntimeLibrary> loadSelectedLibrary(const fs::path& root)
{
    if (SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_USER_DIRS) == FALSE) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "Could not configure the C4Utility DLL search policy");
    }
    auto library = std::make_unique<RuntimeLibrary>();
    for (const fs::path& directory : {root / "c4hdl" / "win64-x64" / "c" / "bin",
                                      root / "c4hdl" / "win64-x64" / "genicam" / "bin"}) {
        const DLL_DIRECTORY_COOKIE cookie = AddDllDirectory(directory.c_str());
        if (cookie == nullptr) {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                    "Could not register a selected C4Utility DLL directory");
        }
        library->cookies.push_back(cookie);
    }
    const fs::path expected = root / "c4hdl" / "win64-x64" / "c" / "bin" / "C4HdlC.dll";
    library->module = LoadLibraryExW(expected.c_str(), nullptr,
                                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_USER_DIRS
                                         | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library->module == nullptr) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "Could not load C4HdlC from the selected C4Utility runtime");
    }
    std::wstring loaded(32768U, L'\0');
    const DWORD length = GetModuleFileNameW(library->module, loaded.data(),
                                            static_cast<DWORD>(loaded.size()));
    if (length == 0U || length >= loaded.size()
        || !samePath(fs::path(loaded.substr(0, length)), expected)) {
        throw std::runtime_error(
            "C4HdlC was already loaded from a different runtime. Expected: " + expected.string());
    }
    return library;
}
#endif

/** The one C4 handle shared by discovery and every device of this plugin. */
struct Runtime {
    std::function<void(LogLevel, const std::string&)> note;
    std::mutex mutex;
#if defined(_WIN32)
    std::unique_ptr<RuntimeLibrary> library;
#endif
    std::shared_ptr<heliotis::HeliotisC4System> system;
    std::vector<DeviceInfo> lastInfos;
    std::map<std::string, heliotis::DeviceDescriptor> byId;
    int openDevices = 0;

    void log(const LogLevel level, const std::string& message) const
    {
        if (note) note(level, message);
    }

    [[nodiscard]] std::shared_ptr<heliotis::HeliotisC4System> systemLocked()
    {
        if (system) return system;
        const auto [root, source] = selectRoot();
        const auto layout = heliotis::internal::C4UtilitySdkRuntime::fromRoot(root);
        setEnvValue("C4UTILITY_ROOT",
                    heliotis::internal::C4UtilitySdkRuntime::processRootEnvironmentValue(root));
        setEnvValue("DIAPHUS_GENTL64_FILE", layout.diaphusProducer.u8string());
        const std::string diaphusDirectory = layout.diaphusProducer.parent_path().u8string();
#if defined(_WIN32)
        constexpr char separator = ';';
#else
        constexpr char separator = ':';
#endif
        std::string gentlPath = envValue("GENICAM_GENTL64_PATH");
        bool present = false;
        for (std::size_t begin = 0; begin <= gentlPath.size();) {
            const std::size_t end = gentlPath.find(separator, begin);
            const std::string entry =
                gentlPath.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
            if (samePath(fs::path(entry), fs::path(diaphusDirectory))) present = true;
            if (end == std::string::npos) break;
            begin = end + 1;
        }
        if (!present) {
            gentlPath = gentlPath.empty() ? diaphusDirectory
                                          : diaphusDirectory + separator + gentlPath;
        }
        setEnvValue("GENICAM_GENTL64_PATH", gentlPath);
#if defined(_WIN32)
        auto loaded = loadSelectedLibrary(root);
#endif
        log(LogLevel::Info,
            "C4Utility runtime selected: source=" + source
                + ", root=" + root.u8string() + ", C4UTILITY_ROOT=" + envValue("C4UTILITY_ROOT")
                + ", DIAPHUS_GENTL64_FILE=" + envValue("DIAPHUS_GENTL64_FILE") + ".");
        auto created = std::make_shared<heliotis::HeliotisC4System>(
            root.u8string(), [this](const std::string& message, const bool warning) {
                log(warning ? LogLevel::Warning : LogLevel::Info, message);
            });
#if defined(_WIN32)
        library = std::move(loaded);
#endif
        system = std::move(created);
        return system;
    }

    [[nodiscard]] std::pair<fs::path, std::string> selectRoot()
    {
        const std::string explicitRoot = trimmed(envValue("HELIOTISC4_C4UTILITY_ROOT"));
        if (!explicitRoot.empty()) {
            if (!isCompleteRuntime(explicitRoot)) {
                throw std::runtime_error(
                    "HELIOTISC4_C4UTILITY_ROOT does not contain a complete C4Utility runtime: "
                    + explicitRoot);
            }
            return {fs::path(explicitRoot), "explicit-override"};
        }

        // Playground sets this from the package ENVIRONMENT before the plugin loads.
        const fs::path packageFallback =
            fs::path(trimmed(envValue("PLAYGROUND_HELIOTISC4_RUNTIME_ROOT")));
        const auto isFallback = [&packageFallback](const fs::path& candidate) {
            return !packageFallback.empty() && samePath(candidate, packageFallback);
        };

        const std::string vendorRoot = trimmed(envValue("C4UTILITY_ROOT"));
        if (!vendorRoot.empty() && isCompleteRuntime(vendorRoot) && !isFallback(fs::path(vendorRoot))) {
            return {fs::path(vendorRoot), "vendor-environment"};
        }
        if (!vendorRoot.empty() && isFallback(fs::path(vendorRoot))) {
            log(LogLevel::Warning,
                "Ignoring an inherited package C4UTILITY_ROOT; "
                "an installed or configured SDK remains preferred: "
                    + vendorRoot);
        }

#if defined(_WIN32)
        for (const char* name : {"ProgramW6432", "ProgramFiles"}) {
            const std::string programFiles = trimmed(envValue(name));
            if (programFiles.empty()) continue;
            const fs::path installed = fs::path(programFiles) / "C4Utility";
            if (installed.u8string().empty() || isFallback(installed)) continue;
            if (isCompleteRuntime(installed.u8string())) {
                return {installed, "standard-installation"};
            }
        }
#elif defined(__linux__)
        const fs::path installed("/opt/Heliotis/C4Utility");
        if (!isFallback(installed) && isCompleteRuntime(installed.u8string())) {
            return {installed, "standard-installation"};
        }
#endif

        const std::string configured = HELIOTISC4_SDK_ROOT;
        if (isCompleteRuntime(configured)) return {fs::path(configured), "configured-sdk"};

        if (!packageFallback.empty() && isCompleteRuntime(packageFallback.u8string())) {
            log(LogLevel::Warning,
                "No complete installed C4Utility runtime is available; "
                "using the package fallback: "
                    + packageFallback.u8string());
            return {normalizedAbsolute(packageFallback), "package-fallback"};
        }

        throw std::runtime_error(
            "No complete C4Utility runtime is available. HELIOTISC4_C4UTILITY_ROOT='" + explicitRoot
            + "', C4UTILITY_ROOT='" + vendorRoot + "', configured SDK='" + configured
            + "', package fallback='" + packageFallback.u8string() + "'.");
    }
};

[[nodiscard]] StatusTone toneOf(const heliotis::PanelObservationTone tone) noexcept
{
    switch (tone) {
    case heliotis::PanelObservationTone::Positive: return StatusTone::Good;
    case heliotis::PanelObservationTone::Active: return StatusTone::Active;
    case heliotis::PanelObservationTone::Attention: return StatusTone::Attention;
    case heliotis::PanelObservationTone::Neutral: return StatusTone::Neutral;
    }
    return StatusTone::Neutral;
}

class HeliotisDevice final : public Device
{
public:
    explicit HeliotisDevice(std::shared_ptr<Runtime> runtime)
        : m_runtime(std::move(runtime))
    {
    }

    ~HeliotisDevice() override { closeInternal(); }

protected:
    void open() override
    {
        std::shared_ptr<heliotis::HeliotisC4System> system;
        try {
            std::lock_guard<std::mutex> lock(m_runtime->mutex);
            system = m_runtime->systemLocked();
        } catch (const std::exception& exception) {
            throw deviceError(exception.what());
        }
        const heliotis::DeviceDescriptor descriptor = resolveDescriptor();
        m_c4 = system->createDevice([this](const std::string& message, const bool warning) {
            log(warning ? LogLevel::Warning : LogLevel::Info, message);
        });
        m_statusId = m_c4->registerStatusCallback(
            [this](const heliotis::HeliotisC4Device::Status status, const bool active) {
                if (status != heliotis::HeliotisC4Device::Status::Acquisition) return;
                if (active) {
                    m_capturing.store(true);
                    return;
                }
                const bool wasCapturing = m_capturing.exchange(false);
                if (m_closing.load() || !wasCapturing) return;
                const std::string error = m_c4 ? m_c4->lastAcquisitionError() : std::string();
                if (error.empty()) return;
                if (m_c4->isDeviceLost()) {
                    deviceLost(error);
                } else {
                    captureFailed(error);
                }
            });
        std::string error;
        if (!m_c4->open(descriptor, &error)) throw deviceError(error);
        m_opened = true;
        {
            std::lock_guard<std::mutex> lock(m_runtime->mutex);
            ++m_runtime->openDevices;
            m_counted = true;
        }
        if (!fetchFeatures()) throw deviceError(m_fetchError);
        declareParameters();
        declareActions();
        sampleStatus();
        m_identity = m_c4->identity();
        m_watch.emplace([this] { return m_c4->answers(); }, heliotis::internal::ConnectionWatch::Clock::now());
        scheduleStatusTick();
    }

    void close() override { closeInternal(); }

    void start(const CaptureMode mode) override
    {
        if (!m_opened || !m_c4) {
            throw DeviceError("Heliotis C4 device is not connected.", DeviceErrorKind::Disconnected);
        }
        if (m_c4->requiresReconnect()) {
            throw DeviceError(
                "The previous Heliotis acquisition did not stop cleanly. "
                "Disconnect and reconnect before re-arming.",
                DeviceErrorKind::Unavailable);
        }
        const bool single = mode == CaptureMode::Single;
        std::string error;
        const bool started = m_c4->startAcquisition(
            single ? heliotis::AcquisitionMode::SingleFrame : heliotis::AcquisitionMode::Continuous,
            [this](heliotis::Frame&& frame) { onFrame(std::move(frame)); }, &error);
        if (!started) throw deviceError(error);
        markStatusStale(kStaleWhileCapturing);
        updateActionAvailability();
        parametersChanged();
        if (single && m_c4->isSoftwareTriggeredAcquisition()) {
            std::string triggerError;
            if (!m_c4->triggerSoftware(&triggerError)) {
                std::string stopText;
                try {
                    stop(); // Playground does not call it after a failed start().
                } catch (const DeviceError& stopFailure) {
                    stopText = stopFailure.what();
                } catch (const std::exception& stopFailure) {
                    stopText = stopFailure.what();
                }
                std::string message = triggerError.empty()
                    ? std::string("The Heliotis software trigger was refused.")
                    : triggerError;
                if (!stopText.empty()) message += " " + stopText;
                throw deviceError(message);
            }
        }
    }

    void stop() override
    {
        std::string endError;
        const bool stopped = !m_c4 || m_c4->stopAcquisition(&endError);
        // The device answered, so the checks before the capture say nothing any more.
        if (stopped && m_watch) m_watch->heard(heliotis::internal::ConnectionWatch::Clock::now());
        if (m_opened) {
            parametersChanged();
            sampleStatus();
            updateActionAvailability();
        }
        if (!stopped) {
            throw DeviceError(endError.empty() ? "Heliotis acquisition did not stop cleanly." : endError,
                              DeviceErrorKind::Failed);
        }
    }

    void beforeReading() override
    {
        // One feature-list fetch serves every read of the batch. While the
        // device captures, the vendor refuses feature access, so the last
        // fetched list stays authoritative until capture ends.
        if (m_capturing.load() || !m_c4) return;
        if (!fetchFeatures()) {
            log(LogLevel::Warning, "Feature refresh failed: " + m_fetchError);
        }
    }

private:
    [[nodiscard]] heliotis::DeviceDescriptor resolveDescriptor()
    {
        std::lock_guard<std::mutex> lock(m_runtime->mutex);
        const auto found = m_runtime->byId.find(info().id);
        if (found != m_runtime->byId.end()) return found->second;
        throw DeviceError("The selected Heliotis device was not found in the last search; "
                          "search again before connecting.",
                          DeviceErrorKind::NotFound);
    }

    void closeInternal()
    {
        if (!m_c4 && !m_counted) return;
        m_closing.store(true);
        m_watch.reset();
        if (m_c4) {
            std::string endError;
            bool stopped = true;
            try {
                stopped = m_c4->stopAcquisition(&endError);
            } catch (const std::exception& exception) {
                log(LogLevel::Warning, std::string("Stopping acquisition during close failed: ")
                                           + exception.what());
                stopped = false;
            } catch (...) {
                log(LogLevel::Warning, "Stopping acquisition during close failed unexpectedly.");
                stopped = false;
            }
            if (!stopped && !endError.empty()) {
                log(LogLevel::Warning, "Acquisition did not stop cleanly during close: " + endError);
            }
            if (m_statusId != 0) {
                m_c4->deregisterStatusCallback(m_statusId);
                m_statusId = 0;
            }
            m_c4->close();
            m_c4.reset();
        }
        if (m_counted) {
            std::lock_guard<std::mutex> lock(m_runtime->mutex);
            if (m_runtime->openDevices > 0) --m_runtime->openDevices;
            m_counted = false;
        }
        m_opened = false;
        m_features.clear();
        m_featureIndex.clear();
        m_declared.clear();
        m_lastStatus.clear();
        m_closing.store(false);
    }

    [[nodiscard]] bool fetchFeatures()
    {
        if (!m_c4) {
            m_fetchError = "Heliotis C4 device is not connected.";
            return false;
        }
        std::string error;
        auto features = m_c4->readFeatures(&error);
        if (!error.empty()) {
            m_fetchError = error;
            return false;
        }
        m_features = std::move(features);
        m_fetchError.clear();
        m_featureIndex.clear();
        for (std::size_t index = 0; index < m_features.size(); ++index) {
            m_featureIndex.emplace(m_features[index].displayName, index);
        }
        return true;
    }

    [[nodiscard]] const heliotis::FeatureDescriptor* featureByName(const std::string& name) const
    {
        const auto found = m_featureIndex.find(name);
        return found == m_featureIndex.end() ? nullptr : &m_features[found->second];
    }

    [[nodiscard]] ParameterState stateFor(const std::string& name) const
    {
        ParameterState state;
        const bool capturing = m_capturing.load();
        const heliotis::FeatureDescriptor* feature = featureByName(name);
        if (feature == nullptr) {
            state.unavailableReason = capturing && name != "TriggerSoftware"
                ? "Stop the acquisition first."
                : "Feature is not currently accessible.";
            return state;
        }
        const bool readableAccess = feature->access == heliotis::FeatureAccess::ReadOnly
            || feature->access == heliotis::FeatureAccess::ReadWrite;
        const bool writableAccess = feature->access == heliotis::FeatureAccess::WriteOnly
            || feature->access == heliotis::FeatureAccess::ReadWrite;
        state.readable = readableAccess && feature->type != heliotis::FeatureType::Command;
        state.writable = writableAccess;
        if (name == "TriggerSoftware" && m_capturing.load() && m_c4) {
            state.writable = m_c4->isSoftwareTriggerAvailable();
            if (!state.writable) {
                state.unavailableReason =
                    "Software trigger is unavailable because FrameStart is not configured as On/Software.";
                return state;
            }
        }
        if (!state.readable && !state.writable) {
            state.unavailableReason = "Feature is not currently accessible.";
        } else if (state.readable) {
            state.value = parameterValue(feature->type, feature->valueText);
            if (!state.value) state.unavailableReason = "The feature value could not be read.";
        }
        if (capturing && name != "TriggerSoftware") {
            state.writable = false;
            state.unavailableReason = "Stop the acquisition first.";
        }
        if (feature->type == heliotis::FeatureType::Integer) {
            state.minimum = feature->integerMinimum;
            state.maximum = feature->integerMaximum;
            state.step = feature->integerIncrement;
        } else if (feature->type == heliotis::FeatureType::Float) {
            state.minimum = feature->floatMinimum;
            state.maximum = feature->floatMaximum;
            state.step = feature->floatIncrement;
        }
        if (feature->type == heliotis::FeatureType::Enumeration) state.choices = feature->enumEntries;
        return state;
    }

    void declareParameters()
    {
        m_declared.clear();
        const std::vector<heliotis::FeatureDescriptor> features = m_features;
        for (const auto& feature : features) {
            const auto type = parameterType(feature.type);
            if (!type) continue;
            m_declared.push_back(
                {feature.displayName, feature.type, feature.categoryPath, feature.description});
            Parameter parameter;
            parameter.name = feature.displayName;
            parameter.type = *type;
            parameter.displayName = feature.displayName;
            parameter.description = feature.description;
            parameter.group = categorySegments(feature.categoryPath);
            parameter.scope = kParameterScope;
            const std::string name = feature.displayName;
            if (feature.type == heliotis::FeatureType::Command) {
                addCommand(parameter, [this, name] { runCommand(name); },
                           [this, name] { return stateFor(name); });
            } else {
                addParameter(parameter, [this, name] { return stateFor(name); },
                             [this, name](const ParameterValue& value) { writeParameter(name, value); });
            }
        }
    }

    [[nodiscard]] bool declaredDiffers() const
    {
        std::vector<DeclaredFeature> fresh;
        for (const auto& feature : m_features) {
            if (!parameterType(feature.type)) continue;
            fresh.push_back({feature.displayName, feature.type, feature.categoryPath, feature.description});
        }
        return fresh != m_declared;
    }

    /** Refetches the feature list; redeclares when the declared set changed. */
    void refreshAfterChange(const char* context)
    {
        if (m_capturing.load()) {
            parametersChanged();
            return;
        }
        if (!fetchFeatures()) {
            log(LogLevel::Warning,
                std::string("Feature refresh after ") + context + " failed: " + m_fetchError);
            parametersChanged();
            return;
        }
        if (declaredDiffers()) {
            removeParameters(kParameterScope);
            declareParameters();
        } else {
            parametersChanged();
        }
    }

    void writeParameter(const std::string& name, const ParameterValue& value)
    {
        if (const auto* text = std::get_if<std::string>(&value);
            text != nullptr
            && (text->empty() || text->find_first_not_of(" \t\r\n") != 0
                || text->find_last_not_of(" \t\r\n") != text->size() - 1)) {
            throw DeviceError(
                "Heliotis features accept only non-empty string values without surrounding whitespace.",
                DeviceErrorKind::InvalidValue);
        }
        if (!m_c4) {
            throw DeviceError("Heliotis C4 device is not connected.", DeviceErrorKind::Disconnected);
        }
        std::string error;
        if (!m_c4->writeFeature(name, parameterText(value), &error)) throw deviceError(error);
        refreshAfterChange("write");
        sampleStatus();
    }

    void runCommand(const std::string& name)
    {
        if (!m_c4) {
            throw DeviceError("Heliotis C4 device is not connected.", DeviceErrorKind::Disconnected);
        }
        std::string error;
        const bool applied = name == "TriggerSoftware" && m_capturing.load()
            ? m_c4->triggerSoftware(&error)
            : m_c4->executeCommand(name, &error);
        if (!applied) throw deviceError(error);
        refreshAfterChange("command");
        sampleStatus();
    }

    void onFrame(heliotis::Frame&& frame)
    {
        try {
            GraphicsFrameBuilder builder = frameBuilder();
            heliotis::FrameConversion outcome = heliotis::convertFrame(frame, builder, m_identity);
            if (outcome.anomalies.total() > 0U) {
                std::set<heliotis::HeliotisRangeRejection::Reason> seen;
                const auto warn = [this, &seen](const heliotis::HeliotisRangeRejection::Reason reason) {
                    if (!seen.insert(reason).second) return;
                    if (const char* text = heliotis::frameFitWarning(reason)) log(LogLevel::Warning, text);
                };
                for (std::size_t index = 0; index < outcome.anomalies.count; ++index) {
                    warn(outcome.anomalies.entries[index].reason);
                }
                for (std::size_t reason = 0; reason < outcome.anomalies.overflowByReason.size(); ++reason) {
                    if (outcome.anomalies.overflowByReason[reason] != 0U) {
                        warn(static_cast<heliotis::HeliotisRangeRejection::Reason>(reason));
                    }
                }
            }
            if (!outcome.frame && outcome.frame.error() == GraphicsFrameError::InvalidInput) {
                frameFailed("Heliotis C4 could not publish a frame without a usable part.");
            } else {
                deliver(outcome.frame); // Also without memory: that is a dropped frame, not a failed one.
            }
        } catch (const std::exception& exception) {
            frameFailed(std::string("Heliotis C4 frame conversion failed: ") + exception.what());
        } catch (...) {
            frameFailed("Heliotis C4 frame conversion failed unexpectedly.");
        }
    }

    void declareActions()
    {
        Action init;
        init.name = "init";
        init.displayName = "Initialize H8";
        init.description =
            "Apply the complete C4Utility H8 surface capture profile and run StageInit. "
            "This can move the stage; the call requires an explicit confirm.";
        init.cancellable = true;
        init.confirmation = kInitConfirmMessage;
        addAction(init, [this](ActionCall& call) { runInit(call); });

        Action stageInit;
        stageInit.name = "stage-init";
        stageInit.displayName = "Initialize stage";
        stageInit.description =
            "Run motion-only StageInit without applying the capture profile. "
            "This can move the stage; the call requires an explicit confirm and the "
            "cell must be clear. Presets, trigger, illumination and processing are not changed.";
        stageInit.cancellable = false;
        stageInit.confirmation = kInitConfirmMessage;
        stageInit.icon = "stage-init-48";
        addAction(stageInit, [this](ActionCall& call) { runStageInit(call); });

        Action light;
        light.name = "light";
        light.displayName = "Light";
        light.description =
            "Sets the UserOutput0 light output for LightController0 and reports the "
            "confirmed readback. Routing and brightness are never changed.";
        light.arguments = {{"on", ParameterType::Boolean, "Light", "Desired light output state.", true}};
        light.cancellable = false;
        light.icon = "light-48";
        addAction(light, [this](ActionCall& call) { runLight(call); });

        updateActionAvailability();
    }

    void requireIdleForAction(const char* reconnectReason, const char* busyReason)
    {
        if (!m_opened || !m_c4) {
            throw DeviceError("Heliotis C4 device is not connected.", DeviceErrorKind::Disconnected);
        }
        if (m_c4->requiresReconnect()) throw DeviceError(reconnectReason, DeviceErrorKind::Unavailable);
        if (m_capturing.load()) throw DeviceError(busyReason, DeviceErrorKind::Busy);
    }

    void runInit(ActionCall& call)
    {
        requireIdleForAction("Reconnect after the failed acquisition stop before Init.",
                             "Stop the active acquisition before Init.");
        call.progress(0, 0, "Applying the H8 defaults; StageInit can move the stage.");
        std::string error;
        const bool initialized = m_c4->configureH8SurfaceExample(
            &error, [this, &call] { return call.cancelled(); });
        refreshAfterChange("Init");
        sampleStatus();
        if (!initialized) {
            throw DeviceError(error.empty() ? "H8 initialization failed." : error,
                              call.cancelled() ? DeviceErrorKind::Cancelled : DeviceErrorKind::Failed);
        }
        call.progress(1, 1, "Applying the H8 defaults; StageInit can move the stage.");
        call.result("initialized", true);
    }

    void runStageInit(ActionCall& call)
    {
        requireIdleForAction("Reconnect after the failed acquisition stop before Stage Init.",
                             "Stop the active acquisition before Stage Init.");
        call.progress(0, 0, "Initializing stage; the stage may move.");
        // initializeMotion polls only its own cancellation flag, so forward the
        // action cancellation to it from a watcher.
        std::atomic<bool> done{false};
        std::thread watcher([this, &call, &done] {
            while (!done.load()) {
                if (call.cancelled()) {
                    if (m_c4) m_c4->requestCancelInitialization();
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
        std::string error;
        bool initialized = false;
        try {
            initialized = m_c4->initializeMotion(&error);
        } catch (...) {
            done.store(true);
            watcher.join();
            throw;
        }
        done.store(true);
        watcher.join();
        refreshAfterChange("Stage Init");
        sampleStatus();
        if (!initialized) {
            throw DeviceError(error.empty() ? "Stage Init failed." : error,
                              call.cancelled() ? DeviceErrorKind::Cancelled : DeviceErrorKind::Failed);
        }
        call.result("initialized", true);
    }

    void runLight(ActionCall& call)
    {
        requireIdleForAction("Reconnect after the failed acquisition stop before using the light.",
                             "Stop the active acquisition before using the light.");
        const ParameterValue* argument = call.argument("on");
        if (argument == nullptr || !std::holds_alternative<bool>(*argument)) {
            throw DeviceError("The desired light state must be a boolean.",
                              DeviceErrorKind::InvalidValue);
        }
        if (call.cancelled()) {
            throw DeviceError("The light action was cancelled.", DeviceErrorKind::Cancelled);
        }
        const bool desired = std::get<bool>(*argument);
        bool actual = false;
        bool actualKnown = false;
        bool selectorRestored = true;
        std::string error;
        const bool written =
            m_c4->setPanelLightOutput(desired, &actual, &actualKnown, &error, &selectorRestored);
        publishLightState(written && selectorRestored && actualKnown, actual);
        refreshAfterChange("light action");
        if (!written) {
            throw deviceError(error.empty() ? "The light output could not be confirmed." : error);
        }
        call.result("on", actual);
    }

    void publishLightState(const bool confirmed, const bool on)
    {
        DeviceStatus status;
        const auto found = m_lastStatus.find("light");
        if (found != m_lastStatus.end()) status = found->second;
        status.id = "light";
        if (status.label.empty()) status.label = "Light";
        status.actions = {"light"};
        if (confirmed) {
            status.value = on;
            status.tone = on ? StatusTone::Active : StatusTone::Neutral;
            status.unavailableReason.clear();
        } else {
            status.value.reset();
            status.state.clear();
            status.tone = StatusTone::Neutral;
            status.unavailableReason = "The light output could not be confirmed.";
        }
        m_lastStatus[status.id] = status;
        setStatus(status);
        updateActionAvailability();
    }

    void updateActionAvailability()
    {
        if (!m_opened || !m_c4) return;
        const bool reconnect = m_c4->requiresReconnect();
        const bool capturing = m_capturing.load();

        setActionUnavailable(
            "init", reconnect ? "Reconnect after the failed acquisition stop before Init."
                              : capturing ? "Stop the active acquisition before Init."
                                          : "");
        if (reconnect) {
            setActionUnavailable("stage-init",
                                 "Reconnect after the failed acquisition stop before Stage Init.");
        } else if (capturing) {
            setActionUnavailable("stage-init", "Stop the active acquisition before Stage Init.");
        } else {
            setActionUnavailable("stage-init", stageInitCapabilityReason());
        }

        std::string lightReason;
        if (reconnect) {
            lightReason = "Reconnect after the failed acquisition stop before using the light.";
        } else if (capturing) {
            lightReason = "Stop the active acquisition before using the light.";
        } else {
            const auto found = m_lastStatus.find("light");
            if (found != m_lastStatus.end() && found->second.value && found->second.unavailableReason.empty()) {
                lightReason.clear();
            } else if (found != m_lastStatus.end() && !found->second.unavailableReason.empty()) {
                lightReason = found->second.unavailableReason;
            } else {
                lightReason = "The light output cannot be observed yet.";
            }
        }
        setActionUnavailable("light", lightReason);
    }

    [[nodiscard]] std::string stageInitCapabilityReason() const
    {
        const auto command = m_c4->panelFeatureInfo("StageInit");
        if (!command) return "StageInit capability has not been verified yet.";
        const bool writable = command->access == heliotis::FeatureAccess::ReadWrite
            || command->access == heliotis::FeatureAccess::WriteOnly;
        if (command->type != heliotis::FeatureType::Command || !writable) {
            return "StageInit is not an implemented writable command on this device.";
        }
        const auto status = m_c4->panelFeatureInfo("StageInitialized");
        const bool readable = status && (status->access == heliotis::FeatureAccess::ReadWrite
                                         || status->access == heliotis::FeatureAccess::ReadOnly);
        if (!status
            || (status->type != heliotis::FeatureType::Integer
                && status->type != heliotis::FeatureType::Boolean)
            || !readable) {
            return "StageInitialized completion state is not readable on this device.";
        }
        return {};
    }

    [[nodiscard]] static DeviceStatus statusOf(const heliotis::PanelObservationEntry& entry,
                                               const bool restoreFailed)
    {
        DeviceStatus status;
        status.id = entry.id;
        status.label = entry.label;
        status.shortLabel = entry.compactLabel;
        status.unit = entry.unit;
        status.state = entry.stateLabel;
        status.tone = toneOf(entry.tone);
        status.icon = entry.icon == "thermometer" ? "thermometer-48" : entry.icon;
        if (entry.id == "light") status.actions = {"light"};
        if (restoreFailed) {
            status.tone = StatusTone::Neutral;
            status.state.clear();
            status.unavailableReason = "The selector could not be restored; the sample is invalid.";
        } else if (entry.available && entry.value) {
            status.value = *entry.value;
        } else {
            status.state.clear();
            status.tone = StatusTone::Neutral;
            status.unavailableReason = entry.unavailableReason;
            if (status.unavailableReason.empty()) {
                status.unavailableReason = "The feature value could not be read.";
            }
        }
        return status;
    }

    void sampleStatus()
    {
        if (!m_opened || !m_c4 || m_capturing.load()) return;
        heliotis::PanelObservation sample;
        std::string error;
        if (!m_c4->readPanelObservation(&sample, &error)) {
            markStatusStale(error.empty() ? "The status could not be read." : error);
            updateActionAvailability();
            return;
        }
        std::set<std::string> seen;
        for (const auto& entry : sample.entries) {
            DeviceStatus status = statusOf(entry, sample.selectorRestoreFailed);
            seen.insert(status.id);
            m_lastStatus[status.id] = status;
            setStatus(status);
        }
        for (auto it = m_lastStatus.begin(); it != m_lastStatus.end();) {
            if (seen.find(it->first) != seen.end()) {
                ++it;
            } else {
                removeStatus(it->first);
                it = m_lastStatus.erase(it);
            }
        }
        updateActionAvailability();
    }

    void markStatusStale(const std::string& reason)
    {
        for (auto& [id, status] : m_lastStatus) {
            DeviceStatus stale = status;
            stale.unavailableReason = reason;
            m_lastStatus[id] = stale;
            setStatus(stale);
        }
    }

    void scheduleStatusTick()
    {
        if (m_closing.load() || !m_opened) return;
        runLater(
            [this] {
                if (m_closing.load() || !m_opened) return;
                // While capturing, the acquisition itself notices a lost device.
                if (!m_capturing.load()) {
                    if (m_watch && m_watch->lost(heliotis::internal::ConnectionWatch::Clock::now())) {
                        deviceLost(heliotis::internal::kDeviceLostMessage);
                        return;
                    }
                    sampleStatus();
                }
                scheduleStatusTick();
            },
            std::chrono::seconds(1));
    }

    struct DeclaredFeature {
        std::string name;
        heliotis::FeatureType type = heliotis::FeatureType::Unknown;
        std::string categoryPath;
        std::string description;

        bool operator==(const DeclaredFeature& other) const
        {
            return name == other.name && type == other.type && categoryPath == other.categoryPath
                && description == other.description;
        }
    };

    std::shared_ptr<Runtime> m_runtime;
    std::unique_ptr<heliotis::HeliotisC4Device> m_c4;
    heliotis::HeliotisC4Device::CallbackId m_statusId = 0;
    /** Asks an idle device whether it is still there; the library reports no removal. */
    std::optional<heliotis::internal::ConnectionWatch> m_watch;
    /** Camera facts of the capture information; written only while no capture runs. */
    heliotis::DeviceIdentity m_identity;
    std::vector<heliotis::FeatureDescriptor> m_features;
    std::unordered_map<std::string, std::size_t> m_featureIndex;
    std::vector<DeclaredFeature> m_declared;
    std::string m_fetchError;
    std::map<std::string, DeviceStatus> m_lastStatus;
    std::atomic<bool> m_capturing{false};
    std::atomic<bool> m_closing{false};
    bool m_opened = false;
    bool m_counted = false;
};

class HeliotisPlugin final : public DevicePlugin
{
public:
    HeliotisPlugin()
        : m_runtime(std::make_shared<Runtime>())
    {
        m_runtime->note = [this](const LogLevel level, const std::string& message) { log(level, message); };
    }

    ~HeliotisPlugin() override
    {
        std::lock_guard<std::mutex> lock(m_runtime->mutex);
        m_runtime->system.reset();
#if defined(_WIN32)
        m_runtime->library.reset();
#endif
    }

protected:
    std::vector<DeviceInfo> findDevices() override
    {
        std::lock_guard<std::mutex> lock(m_runtime->mutex);
        std::shared_ptr<heliotis::HeliotisC4System> system;
        try {
            system = m_runtime->systemLocked();
        } catch (const std::exception& exception) {
            throw deviceError(exception.what());
        }
        // Discovery and devices share the one C4 handle; while a device is
        // open the search would disturb it, so the cached result stands.
        if (m_runtime->openDevices > 0) return m_runtime->lastInfos;
        std::string error;
        const auto devices = system->discoverDevices(&error);
        if (!error.empty()) throw deviceError(error);
        std::vector<DeviceInfo> infos;
        infos.reserve(devices.size());
        m_runtime->byId.clear();
        std::set<std::string> seenIds;
        for (const auto& device : devices) {
            DeviceInfo info;
            info.id = stableId(device);
            if (!seenIds.insert(info.id).second) {
                searchProblem("Search returned the device '" + device.deviceName
                              + "' twice; the duplicate was omitted.");
                continue;
            }
            info.name = device.deviceName;
            info.details = {{"Interface", device.interfaceName}, {"Device", device.deviceName}};
            if (!device.serialNumber.empty()) {
                info.details.push_back({"Serial number", device.serialNumber});
                info.exclusiveKey = cameraKey(device.serialNumber);
            }
            m_runtime->byId[info.id] = device;
            infos.push_back(std::move(info));
        }
        m_runtime->lastInfos = infos;
        return infos;
    }

    std::unique_ptr<Device> createDevice(const DeviceInfo&) override
    {
        return std::make_unique<HeliotisDevice>(m_runtime);
    }

private:
    std::shared_ptr<Runtime> m_runtime;
};

} // namespace

PLAYGROUND_DEVICE_PLUGIN(HeliotisPlugin)
