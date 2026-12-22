#include "HeliotisFrameMetadata.h"

#include <charconv>
#include <optional>
#include <system_error>
#include <utility>

namespace heliotis {

namespace {

void setError(std::string* error, const char* message)
{
    if (error) *error = message;
}

/** Reads the legacy textual frame id only when it is a complete unsigned decimal. */
std::optional<std::uint64_t> nativeFrameIdOf(const Frame& frame)
{
    if (frame.nativeFrameId) return frame.nativeFrameId;
    if (frame.frameId.empty()) return std::nullopt;
    std::uint64_t value = 0;
    const char* const begin = frame.frameId.data();
    const char* const end = begin + frame.frameId.size();
    const auto parsed = std::from_chars(begin, end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
    return value;
}

} // namespace

const DeviceFrameFieldDictionary& heliotisFrameFieldDictionary()
{
    static const DeviceFrameFieldDictionary dictionary = [] {
        DeviceFrameFieldDictionaryBuilder builder(
            heliotisFrameFieldDictionaryRevision, heliotisFrameFieldPackageId);
        DeviceFrameFieldDescriptor frameId;
        frameId.id = deviceFrameFieldCaptureFrameId;
        frameId.type = DeviceFrameFieldType::UInt64;
        frameId.name = std::string(deviceFrameFieldCaptureFrameName);
        if (!builder.addField(std::move(frameId))) return DeviceFrameFieldDictionary{};
        DeviceFrameFieldDescriptor timestamp;
        timestamp.id = deviceFrameFieldCaptureTimestampTicks;
        timestamp.type = DeviceFrameFieldType::UInt64;
        timestamp.name = std::string(deviceFrameFieldCaptureTimestampTicksName);
        timestamp.unit = "tick";
        if (!builder.addField(std::move(timestamp))) return DeviceFrameFieldDictionary{};
        DeviceFrameFieldDescriptor sequence;
        sequence.id = heliotisFrameFieldAcquisitionSequence;
        sequence.type = DeviceFrameFieldType::UInt64;
        sequence.name = heliotisFrameFieldAcquisitionSequenceName;
        if (!builder.addField(std::move(sequence))) return DeviceFrameFieldDictionary{};
        DeviceFrameFieldDictionary built;
        if (!builder.build(&built)) return DeviceFrameFieldDictionary{};
        return built;
    }();
    return dictionary;
}

bool buildHeliotisFrameMetadata(
    const Frame& frame,
    DeviceFrameMetadata* metadata,
    std::string* error)
{
    if (!metadata) {
        setError(error, "A metadata output is required.");
        return false;
    }
    const auto& dictionary = heliotisFrameFieldDictionary();
    if (dictionary.revision() == 0U) {
        setError(error, "The Heliotis frame field dictionary is unavailable.");
        return false;
    }
    DeviceFrameMetadataBuilder builder(dictionary);
    bool added = true;
    if (const auto nativeFrameId = nativeFrameIdOf(frame)) {
        added = builder.addUInt64(deviceFrameFieldCaptureFrameId, *nativeFrameId, false, error);
    }
    if (added && frame.timestampNs) {
        added = builder.addUInt64(
            deviceFrameFieldCaptureTimestampTicks, *frame.timestampNs, false, error);
    }
    if (added) {
        added = builder.addUInt64(
            heliotisFrameFieldAcquisitionSequence, frame.sequence, false, error);
    }
    DeviceFrameMetadata built;
    if (!added || !builder.build(&built, error)) return false;
    *metadata = std::move(built);
    return true;
}

} // namespace heliotis
