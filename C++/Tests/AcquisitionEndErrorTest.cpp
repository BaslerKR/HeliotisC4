// Regression test for stopAcquisition() end-of-acquisition errors, the serial
// number read at search time and a device that stops answering, against a
// fake C4HdlC instead of the vendor library. The core sources are compiled
// into this test; SWIG (the vendor header's own switch, defined by CMake)
// turns the vendor declarations into plain symbols that the fakes below define.

#include "HeliotisC4System.h"
#include "Internal/C4UtilitySdkRuntime.h"
#include "Internal/HeliotisConnectionWatch.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct _C4Handler_Hdl {
    int magic = 1;
};
struct _C4Interface_Hdl {
    int magic = 2;
};
struct _C4Device_Hdl {
    int magic = 3;
};
struct _C4Buffer_Hdl {
    std::int64_t selector = 0;
};
struct _C4FeatureInfo_Hdl {
    int magic = 5;
    const char* name = "";
};

namespace {

struct FakeState {
    std::mutex mutex;
    std::string diaphusPath;
    std::string acquisitionMode = "Continuous";
    std::string triggerSelector = "FrameStart";
    std::map<std::string, std::string> modeBySelector{
        {"AcquisitionStart", "Off"}, {"FrameStart", "Off"}, {"RecordingStart", "Off"}};
    std::map<std::string, std::string> sourceBySelector{
        {"AcquisitionStart", "Off"}, {"FrameStart", "Off"}, {"RecordingStart", "Off"}};
    std::map<std::string, std::string> enums;
    std::map<std::string, std::int64_t> integers{{"ChunkModeActive", 1}};
    bool failStopAcquisition = false;
    bool failModeRestore = false;
    bool deliverBuffers = true;
    bool bufferDelivered = false;
    /** False once the fake device is unplugged: its registers no longer answer. */
    bool connected = true;
    std::int64_t selectedDevice = -1;
};

/** The two interface features that describe the listed devices. */
_C4FeatureInfo_Hdl deviceSelector{10, "DeviceSelector"};
_C4FeatureInfo_Hdl deviceSerialNumber{11, "DeviceSerialNumber"};

FakeState& state()
{
    static FakeState instance;
    return instance;
}

thread_local std::string lastError = "fake C4Utility error";

C4HDL_ERROR fail(const char* message)
{
    lastError = message;
    return C4HDL_ERR_ERROR;
}

C4HDL_ERROR writeText(char* buffer, std::size_t* size, const std::string& text)
{
    if (buffer == nullptr || size == nullptr) return fail("missing text buffer");
    if (*size <= text.size()) {
        *size = text.size() + 1;
        return fail("text buffer too small");
    }
    std::memcpy(buffer, text.c_str(), text.size() + 1);
    *size = text.size() + 1;
    return C4HDL_ERR_SUCCESS;
}

bool check(const bool condition, const char* message)
{
    if (!condition) std::cerr << message << '\n';
    return condition;
}

struct Recorder {
    std::mutex mutex;
    std::condition_variable changed;
    int frames = 0;
    std::size_t lastParts = 0;
    bool sourceFacts = false;

    void onFrame(heliotis::Frame&& frame)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++frames;
            lastParts = frame.parts.size();
            sourceFacts = false;
            if (lastParts == 1U) {
                const auto& part = frame.parts.front();
                const auto* words = std::get_if<std::vector<std::uint16_t>>(&part.samples);
                sourceFacts = part.reportedPixelFormatCode == 0x01100007
                    && part.reportedPartIndex == 0
                    && part.pixelFormat == "Mono16"
                    && part.reportedDimensions == std::vector<std::int64_t>{2, 2}
                    && part.reportedGetter == heliotis::FramePartGetter::Uint16
                    && words && *words == std::vector<std::uint16_t>{1U, 2U, 3U, 4U};
            }
        }
        changed.notify_all();
    }

    bool waitFrames(const int target)
    {
        std::unique_lock<std::mutex> lock(mutex);
        return changed.wait_for(lock, std::chrono::seconds(10), [this, target] { return frames >= target; });
    }

    bool sourceFactsPreserved()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return sourceFacts;
    }

    int frameCount()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return frames;
    }
};

void setEnv(const char* name, const std::string& value)
{
#if defined(_WIN32)
    _putenv_s(name, value.c_str());
#else
    ::setenv(name, value.c_str(), 1);
#endif
}

} // namespace

const char* C4Hdl_getLastError()
{
    return lastError.c_str();
}

C4HDL_ERROR C4Hdl_open(C4_HANDLER* handler)
{
    if (handler == nullptr) return fail("missing handler destination");
    *handler = new _C4Handler_Hdl();
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Hdl_close(C4_HANDLER handler)
{
    delete handler;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Hdl_getC4HdlVersion(const C4_HANDLER, char* buffer, std::size_t* size)
{
    return writeText(buffer, size, "fake-1.0");
}

C4HDL_ERROR C4Hdl_getDiaphusVersion(const C4_HANDLER, char* buffer, std::size_t* size)
{
    return writeText(buffer, size, "fake-1.0");
}

C4HDL_ERROR C4Hdl_getDiaphusLocation(const C4_HANDLER, char* buffer, std::size_t* size)
{
    std::lock_guard<std::mutex> lock(state().mutex);
    return writeText(buffer, size, state().diaphusPath);
}

C4HDL_ERROR C4Hdl_updateInterfaceList(const C4_HANDLER, std::int64_t* count)
{
    *count = 1;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Hdl_getInterfaceName(const C4_HANDLER, std::int64_t, char* buffer, std::size_t* size)
{
    return writeText(buffer, size, "FakeInterface");
}

C4HDL_ERROR C4Hdl_openInterface(const C4_HANDLER, C4_INTERFACE* iface, std::int64_t)
{
    *iface = new _C4Interface_Hdl();
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4If_release(C4_INTERFACE iface)
{
    delete iface;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4If_updateDeciveList(const C4_INTERFACE, std::int64_t* count)
{
    *count = 1;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4If_getFeatureList(const C4_INTERFACE, C4_FEATUREINFO** list)
{
    auto* features = static_cast<C4_FEATUREINFO*>(std::malloc(3U * sizeof(C4_FEATUREINFO)));
    features[0] = &deviceSelector;
    features[1] = &deviceSerialNumber;
    features[2] = nullptr;
    *list = features;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4If_getDeviceName(const C4_INTERFACE, std::int64_t, char* buffer, std::size_t* size)
{
    return writeText(buffer, size, "FakeDevice");
}

C4HDL_ERROR C4If_openDevice(const C4_INTERFACE, C4_DEVICE* device, std::int64_t)
{
    *device = new _C4Device_Hdl();
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_release(C4_DEVICE device)
{
    delete device;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_getFeatureList(const C4_DEVICE, C4_FEATUREINFO** list)
{
    auto* features = static_cast<C4_FEATUREINFO*>(std::malloc(sizeof(C4_FEATUREINFO)));
    features[0] = nullptr;
    *list = features;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_readInteger(const C4_DEVICE, const char* name, std::int64_t* value)
{
    std::lock_guard<std::mutex> lock(state().mutex);
    if (std::string(name) == "Timestamp") {
        if (!state().connected) return fail("the device does not answer (fake)");
        *value = 123;
        return C4HDL_ERR_SUCCESS;
    }
    const auto found = state().integers.find(name);
    if (found == state().integers.end()) return fail("unknown integer feature");
    *value = found->second;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_writeInteger(const C4_DEVICE, const char* name, const std::int64_t value)
{
    std::lock_guard<std::mutex> lock(state().mutex);
    state().integers[name] = value;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_readFloat(const C4_DEVICE, const char*, double*)
{
    return fail("unknown float feature");
}

C4HDL_ERROR C4Dev_writeFloat(const C4_DEVICE, const char*, const double)
{
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_readString(const C4_DEVICE, const char* name, char* buffer, std::size_t* size)
{
    const std::string key = name;
    if (key == "DeviceVendorName") return writeText(buffer, size, "Heliotis");
    if (key == "DeviceModelName") return writeText(buffer, size, "H8 (fake)");
    if (key == "DeviceSerialNumber") return writeText(buffer, size, "SN-1234");
    return fail("unknown string feature");
}

C4HDL_ERROR C4Dev_writeString(const C4_DEVICE, const char*, const char*)
{
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_readEnumeration(const C4_DEVICE, const char* name, char* buffer, std::size_t* size)
{
    std::string value;
    {
        std::lock_guard<std::mutex> lock(state().mutex);
        const std::string key = name;
        if (key == "TriggerSelector") {
            value = state().triggerSelector;
        } else if (key == "TriggerMode") {
            value = state().modeBySelector[state().triggerSelector];
        } else if (key == "TriggerSource") {
            value = state().sourceBySelector[state().triggerSelector];
        } else if (key == "AcquisitionMode") {
            value = state().acquisitionMode;
        } else {
            const auto found = state().enums.find(key);
            if (found == state().enums.end()) return fail("unknown enumeration feature");
            value = found->second;
        }
    }
    return writeText(buffer, size, value);
}

C4HDL_ERROR C4Dev_writeEnumeration(const C4_DEVICE, const char* name, const char* value)
{
    std::lock_guard<std::mutex> lock(state().mutex);
    const std::string key = name;
    const std::string text = value;
    if (key == "TriggerSelector") {
        state().triggerSelector = text;
        return C4HDL_ERR_SUCCESS;
    }
    if (key == "AcquisitionMode") {
        if (state().failModeRestore && text != "Continuous") {
            return fail("AcquisitionMode restore refused (fake)");
        }
        state().acquisitionMode = text;
        return C4HDL_ERR_SUCCESS;
    }
    if (key == "TriggerMode") {
        state().modeBySelector[state().triggerSelector] = text;
        return C4HDL_ERR_SUCCESS;
    }
    if (key == "TriggerSource") {
        state().sourceBySelector[state().triggerSelector] = text;
        return C4HDL_ERR_SUCCESS;
    }
    state().enums[key] = text;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_executeCommand(const C4_DEVICE, const char*)
{
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_startAcquisition(const C4_DEVICE, std::int64_t)
{
    std::lock_guard<std::mutex> lock(state().mutex);
    state().bufferDelivered = false;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_stopAcquisition(const C4_DEVICE)
{
    std::lock_guard<std::mutex> lock(state().mutex);
    if (state().failStopAcquisition) return fail("SDK stop failed (fake)");
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Dev_getBuffer(const C4_DEVICE, C4_BUFFER* buffer, std::int64_t)
{
    {
        std::lock_guard<std::mutex> lock(state().mutex);
        if (state().deliverBuffers && !state().bufferDelivered) {
            state().bufferDelivered = true;
            *buffer = new _C4Buffer_Hdl();
            return C4HDL_ERR_SUCCESS;
        }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    return fail("getBuffer timed out (fake)");
}

C4HDL_ERROR C4Buf_release(C4_BUFFER buffer)
{
    delete buffer;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Buf_readInteger(const C4_BUFFER, const char* name, std::int64_t* value)
{
    const std::string key = name;
    if (key == "ChunkPartCount") {
        *value = 1;
        return C4HDL_ERR_SUCCESS;
    }
    if (key == "ChunkFrameID") {
        *value = 7;
        return C4HDL_ERR_SUCCESS;
    }
    if (key == "ChunkTimestamp") {
        *value = 1000;
        return C4HDL_ERR_SUCCESS;
    }
    return fail("unknown buffer integer");
}

C4HDL_ERROR C4Buf_writeInteger(C4_BUFFER buffer, const char* name, const std::int64_t value)
{
    if (std::string(name) == "ChunkPartSelector" && buffer != nullptr) buffer->selector = value;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Buf_readFloat(const C4_BUFFER, const char*, double*)
{
    return fail("unknown buffer float");
}

C4HDL_ERROR C4Buf_readString(const C4_BUFFER, const char* name, char* buffer, std::size_t* size)
{
    if (std::string(name) == "ChunkPartType") return writeText(buffer, size, "Range");
    return fail("unknown buffer string");
}

C4HDL_ERROR C4Buf_writeString(const C4_BUFFER, const char*, const char*)
{
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Buf_getNumParts(const C4_BUFFER, std::int64_t* count)
{
    *count = 1;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Buf_getPartPixelformat(const C4_BUFFER, std::int64_t, std::int64_t* pixelformat)
{
    *pixelformat = 0x01100007;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Buf_getPixelformatName(const C4_BUFFER, std::int64_t, char* buffer, std::size_t* size)
{
    return writeText(buffer, size, "Mono16");
}

C4HDL_ERROR C4Buf_getDataPartUint16(const C4_BUFFER, std::int64_t, std::uint16_t* data,
                                    std::uint32_t* capacity)
{
    if (*capacity < 8U) {
        *capacity = 8U;
        return fail("buffer too small");
    }
    const std::uint16_t samples[4] = {1U, 2U, 3U, 4U};
    std::memcpy(data, samples, sizeof(samples));
    *capacity = 8U;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Buf_getDataPartFloat(const C4_BUFFER, std::int64_t, double* data, std::uint32_t* capacity)
{
    if (*capacity < 32U) {
        *capacity = 32U;
        return fail("buffer too small");
    }
    const double samples[4] = {1.0, 2.0, 3.0, 4.0};
    std::memcpy(data, samples, sizeof(samples));
    *capacity = 32U;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Buf_getPartDimension(const C4_BUFFER, std::int64_t, std::int64_t* dimensions,
                                   std::uint32_t* capacity)
{
    if (*capacity < 16U) {
        *capacity = 16U;
        return fail("buffer too small");
    }
    dimensions[0] = 2;
    dimensions[1] = 2;
    *capacity = 16U;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Ftr_release(C4_FEATUREINFO* list)
{
    std::free(list);
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Ftr_getType(const C4_FEATUREINFO, Type_e* type)
{
    *type = C4FTR_TYPE_UNKNOWN;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Ftr_getName(const C4_FEATUREINFO feature, char* buffer, std::size_t* size)
{
    return writeText(buffer, size, feature->name);
}

C4HDL_ERROR C4Ftr_writeInteger(const C4_FEATUREINFO feature, const std::int64_t value)
{
    if (feature != &deviceSelector) return fail("only the device selector is written");
    std::lock_guard<std::mutex> lock(state().mutex);
    state().selectedDevice = value;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Ftr_getCategory(const C4_FEATUREINFO, char* buffer, std::size_t* size)
{
    return writeText(buffer, size, "");
}

C4HDL_ERROR C4Ftr_getDescription(const C4_FEATUREINFO, char* buffer, std::size_t* size)
{
    return writeText(buffer, size, "");
}

C4HDL_ERROR C4Ftr_getAccessMode(const C4_FEATUREINFO, AccessMode_e* access)
{
    *access = C4FTR_ACCESSMODE_UNKNOWN;
    return C4HDL_ERR_SUCCESS;
}

C4HDL_ERROR C4Ftr_getIntMin(const C4_FEATUREINFO, std::int64_t*)
{
    return fail("no integer bound");
}

C4HDL_ERROR C4Ftr_getIntMax(const C4_FEATUREINFO, std::int64_t*)
{
    return fail("no integer bound");
}

C4HDL_ERROR C4Ftr_getIntInc(const C4_FEATUREINFO, std::int64_t*)
{
    return fail("no integer increment");
}

C4HDL_ERROR C4Ftr_getFloatMin(const C4_FEATUREINFO, double*)
{
    return fail("no float bound");
}

C4HDL_ERROR C4Ftr_getFloatMax(const C4_FEATUREINFO, double*)
{
    return fail("no float bound");
}

C4HDL_ERROR C4Ftr_getFloatInc(const C4_FEATUREINFO, double*)
{
    return fail("no float increment");
}

C4HDL_ERROR C4Ftr_getEnumEntryList(const C4_FEATUREINFO, char* buffer, std::size_t* size)
{
    return writeText(buffer, size, "");
}

C4HDL_ERROR C4Ftr_readInteger(const C4_FEATUREINFO, std::int64_t*)
{
    return fail("feature value unavailable");
}

C4HDL_ERROR C4Ftr_readFloat(const C4_FEATUREINFO, double*)
{
    return fail("feature value unavailable");
}

C4HDL_ERROR C4Ftr_readString(const C4_FEATUREINFO feature, char* buffer, std::size_t* size)
{
    if (feature != &deviceSerialNumber) return writeText(buffer, size, "");
    std::lock_guard<std::mutex> lock(state().mutex);
    return writeText(buffer, size, state().selectedDevice == 0 ? "SN-1234" : "");
}

int main(int argc, char** argv)
{
    const bool sourceMetadataOnly = argc == 2 && std::string(argv[1]) == "--source-metadata";
    if (argc != 1 && !sourceMetadataOnly) return 2;
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path(ec) / ("heli-fake-" + std::to_string(stamp));
    if (ec) return 1;
    const auto layout = heliotis::internal::C4UtilitySdkRuntime::fromRoot(root);
    for (const fs::path& missing : layout.missingRuntimePaths()) {
        fs::create_directories(missing.parent_path(), ec);
        std::ofstream(missing) << "";
        if (ec) return 1;
    }
    setEnv("C4UTILITY_ROOT", heliotis::internal::C4UtilitySdkRuntime::processRootEnvironmentValue(root));
    setEnv("GENICAM_GENTL64_PATH", layout.diaphusProducer.parent_path().u8string());
    {
        std::lock_guard<std::mutex> lock(state().mutex);
        state().diaphusPath = layout.diaphusProducer.u8string();
    }

    std::mutex logMutex;
    std::vector<std::string> messages;
    const heliotis::LogCallback keep = [&logMutex, &messages](const std::string& message, bool) {
        std::lock_guard<std::mutex> lock(logMutex);
        messages.push_back(message);
    };
    const auto logged = [&logMutex, &messages](const char* text) {
        std::lock_guard<std::mutex> lock(logMutex);
        return std::any_of(messages.begin(), messages.end(), [text](const std::string& message) {
            return message.find(text) != std::string::npos;
        });
    };

    auto system = std::make_unique<heliotis::HeliotisC4System>(root.u8string(), keep);
    std::string error;
    const auto devices = system->discoverDevices(&error);
    if (!check(error.empty() && devices.size() == 1U, "fake discovery must find one device")) return 1;
    if (!check(devices.front().serialNumber == "SN-1234", "the search must give the serial number")) return 1;
    auto device = system->createDevice();
    if (!check(device->open(devices.front(), &error), "fake device must open")) return 1;
    {
        const heliotis::DeviceIdentity identity = device->identity();
        if (!check(identity.vendor == "Heliotis" && identity.model == "H8 (fake)"
                       && identity.serialNumber == "SN-1234" && logged("serial number SN-1234"),
                   "open must keep and log the identity of the device")) {
            return 1;
        }
    }
    const auto connect = [](const bool connected) {
        std::lock_guard<std::mutex> lock(state().mutex);
        state().connected = connected;
    };
    if (!check(device->answers(), "a connected idle device answers")) return 1;
    if (!sourceMetadataOnly) {
        connect(false);
        if (!check(!device->answers(), "an unplugged idle device does not answer")) return 1;
        connect(true);
    }

    Recorder recorder;
    const auto frameCallback = [&recorder](heliotis::Frame&& frame) { recorder.onFrame(std::move(frame)); };
    const auto script = [](const char* mode, const bool failStop, const bool failRestore, const bool deliver) {
        std::lock_guard<std::mutex> lock(state().mutex);
        state().acquisitionMode = mode;
        state().failStopAcquisition = failStop;
        state().failModeRestore = failRestore;
        state().deliverBuffers = deliver;
    };
    const auto runSingle = [&]() {
        std::string startError;
        return device->startAcquisition(heliotis::AcquisitionMode::SingleFrame, frameCallback, &startError);
    };

    // (a) Single with a delivered frame, everything well: no end error.
    script("Continuous", false, false, true);
    if (!check(runSingle(), "single (a) must start") || !check(recorder.waitFrames(1), "single (a) must deliver")) {
        return 1;
    }
    if (!check(recorder.sourceFactsPreserved(),
               "A normal typed C4Hdl delivery must retain its reported code, ordinal, dimensions and getter bytes"))
        return 1;
    {
        std::string endError = "unset";
        const bool stopped = device->stopAcquisition(&endError);
        if (!check(stopped && endError.empty() && !device->requiresReconnect()
                       && device->lastAcquisitionError().empty(),
                   "(a) a clean Single must stop without an end error")) {
            return 1;
        }
    }

    if (sourceMetadataOnly) {
        device->close();
        system.reset();
        fs::remove_all(root, ec);
        return 0;
    }

    // (b) Single delivered, SDK stop fails: kept end error, reconnect required.
    script("Continuous", true, false, true);
    if (!check(runSingle(), "single (b) must start") || !check(recorder.waitFrames(2), "single (b) must deliver")) {
        return 1;
    }
    std::string stopError;
    {
        const bool stopped = device->stopAcquisition(&stopError);
        if (!check(!stopped && stopError.find("Acquisition stop failed") != std::string::npos
                       && device->requiresReconnect()
                       && device->lastAcquisitionError().find("Acquisition stop failed")
                           != std::string::npos,
                   "(b) a failed SDK stop must be reported and latch reconnect")) {
            return 1;
        }
        std::string again;
        const bool stoppedAgain = device->stopAcquisition(&again);
        if (!check(!stoppedAgain && again == stopError,
                   "(b) the kept end error must survive a second stop call")) {
            return 1;
        }
    }
    script("Continuous", false, false, true);
    device->close();
    if (!check(device->open(devices.front(), &error) && !device->requiresReconnect(),
               "(b) reopening must clear the reconnect latch")) {
        return 1;
    }

    // (c) Single delivered, AcquisitionMode restore fails: end error, no latch.
    script("SingleFrame", false, true, true);
    if (!check(runSingle(), "single (c) must start") || !check(recorder.waitFrames(3), "single (c) must deliver")) {
        return 1;
    }
    {
        std::string endError;
        const bool stopped = device->stopAcquisition(&endError);
        if (!check(!stopped && endError.find("restoration failed") != std::string::npos
                       && !device->requiresReconnect(),
                   "(c) a failed restore must be reported without latching reconnect")) {
            return 1;
        }
    }
    // The next successful start clears the kept end error.
    script("Continuous", false, false, true);
    if (!check(runSingle(), "single (c2) must start") || !check(recorder.waitFrames(4), "single (c2) must deliver")) {
        return 1;
    }
    {
        std::string endError = "unset";
        const bool stopped = device->stopAcquisition(&endError);
        if (!check(stopped && endError.empty(), "(c2) a clean start must clear the old end error")) return 1;
    }

    // User stop during Live without a failure: no end error, no frame.
    script("Continuous", false, false, false);
    {
        std::string startError;
        const bool started =
            device->startAcquisition(heliotis::AcquisitionMode::Continuous, frameCallback, &startError);
        if (!check(started, "live must start")) return 1;
        bool armed = false;
        for (int attempt = 0; attempt < 200 && !armed; ++attempt) {
            armed = device->isAcquiring();
            if (!armed) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (!check(armed, "live must arm")) return 1;
        const int before = recorder.frameCount();
        std::string endError = "unset";
        const bool stopped = device->stopAcquisition(&endError);
        if (!check(stopped && endError.empty() && recorder.frameCount() == before && !device->isAcquiring(),
                   "a user stop during Live must end without an error")) {
            return 1;
        }
    }

    // A Live without images goes on while the device answers ...
    const auto startLive = [&]() {
        std::string startError;
        return device->startAcquisition(heliotis::AcquisitionMode::Continuous, frameCallback, &startError);
    };
    const auto lossTime = std::chrono::seconds(heliotis::internal::ConnectionWatch::kInterval
                                               * (heliotis::internal::ConnectionWatch::kMisses + 1));
    if (!check(startLive(), "silent live must start")) return 1;
    std::this_thread::sleep_for(lossTime);
    if (!check(device->isAcquiring() && !device->isDeviceLost() && device->lastAcquisitionError().empty(),
               "a healthy device that waits for a trigger must stay armed")) {
        return 1;
    }
    // ... and ends with the reason once it no longer does, also when the SDK stop fails then.
    script("Continuous", true, false, false);
    connect(false);
    const auto deadline = std::chrono::steady_clock::now() + lossTime * 2;
    while (device->isAcquiring() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!check(!device->isAcquiring() && device->isDeviceLost()
                   && device->lastAcquisitionError() == heliotis::internal::kDeviceLostMessage,
               "an unplugged device must end the Live with the reason")) {
        return 1;
    }
    // Opening again forgets the loss.
    connect(true);
    script("Continuous", false, false, true);
    static_cast<void>(device->stopAcquisition());
    device->close();
    if (!check(device->open(devices.front(), &error) && !device->isDeviceLost(), "reopening must clear the loss")) {
        return 1;
    }

    device->close();
    system.reset();
    fs::remove_all(root, ec);
    return 0;
}
