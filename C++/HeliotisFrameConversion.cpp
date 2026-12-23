#include "HeliotisFrameConversion.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using heliotis::Frame;
using heliotis::FramePart;
using heliotis::FramePartKind;
using Reason = heliotis::HeliotisRangeRejection::Reason;

// One source and one region, so every resource forms one cohort.
constexpr const char* kResourceGroup = "0:0";
constexpr std::size_t kIntMax = static_cast<std::size_t>((std::numeric_limits<int>::max)());

[[nodiscard]] std::string resourceId(const char* kind, const std::size_t partIndex)
{
    return std::string(kind) + "." + kResourceGroup + "." + std::to_string(partIndex);
}

[[nodiscard]] std::optional<std::size_t> findPartIndex(const Frame& frame, const FramePartKind kind) noexcept
{
    const auto it = std::find_if(frame.parts.cbegin(), frame.parts.cend(),
                                 [kind](const auto& part) { return part.kind == kind; });
    if (it == frame.parts.cend()) return std::nullopt;
    return static_cast<std::size_t>(std::distance(frame.parts.cbegin(), it));
}

template <typename T>
[[nodiscard]] float convertedSample(const T value, const double scale) noexcept
{
    return static_cast<float>(static_cast<double>(value) * scale);
}

[[nodiscard]] std::size_t elementSize(const FramePart& part) noexcept
{
    return std::visit([](const auto& values) {
        return sizeof(typename std::decay_t<decltype(values)>::value_type);
    }, part.samples);
}

/** How one part fits onto a GraphicsEngine grid; missing samples stay zero. */
struct Fit {
    int width = 0;
    int height = 0;
    std::size_t expected = 0;
    std::size_t available = 0;
    bool oneRow = false;
};

[[nodiscard]] std::optional<Fit> fitPart(const FramePart& part) noexcept
{
    const std::size_t count = part.sampleCount();
    if (count == 0U) return std::nullopt;
    Fit fit;
    const bool declared = part.width != 0U && part.height != 0U && part.width <= kIntMax
        && part.height <= kIntMax
        && static_cast<std::uint64_t>(part.width) * part.height <= kIntMax;
    if (declared) {
        fit.width = static_cast<int>(part.width);
        fit.height = static_cast<int>(part.height);
        fit.expected = static_cast<std::size_t>(part.width) * part.height;
    } else {
        fit.oneRow = true;
        fit.width = static_cast<int>((std::min)(count, kIntMax));
        fit.height = 1;
        fit.expected = static_cast<std::size_t>(fit.width);
    }
    fit.available = (std::min)(count, fit.expected);
    return fit;
}

/** Fixed-capacity deviation recorder; recording never allocates past the record. */
struct AnomalyContext {
    heliotis::HeliotisFrameAnomalies* list = nullptr;
    std::size_t partCount = 0;
    std::uint64_t sequence = 0;
    std::array<std::uint64_t, heliotis::HeliotisFrameAnomalies::reasonCount> noted{};

    void note(const Reason reason, const std::size_t partIndex, const int width, const int height,
              const std::uint64_t readableBytes, const std::uint64_t requiredBytes) noexcept
    {
        if (!list) return;
        const auto slot = static_cast<std::size_t>(reason);
        if (slot >= noted.size()) return;
        if (partIndex < 64U) {
            const std::uint64_t bit = std::uint64_t{1} << partIndex;
            if ((noted[slot] & bit) != 0U) return;
            noted[slot] |= bit;
        }
        heliotis::HeliotisRangeRejection evidence;
        evidence.reason = reason;
        evidence.partCount = static_cast<std::uint32_t>(partCount);
        evidence.affectedPart = static_cast<std::uint32_t>(partIndex);
        evidence.width = width > 0 ? static_cast<std::uint32_t>(width) : 0U;
        evidence.height = height > 0 ? static_cast<std::uint32_t>(height) : 0U;
        evidence.frameSequence = sequence;
        evidence.readableBytes = readableBytes;
        evidence.requiredBytes = requiredBytes;
        list->add(evidence);
    }

    void noteFit(const FramePart& part, const std::size_t partIndex, const Fit& fit) noexcept
    {
        const std::uint64_t size = elementSize(part);
        const std::uint64_t readable = part.sampleBytes();
        const std::uint64_t required = static_cast<std::uint64_t>(fit.expected) * size;
        if (fit.oneRow) {
            note(Reason::InvalidDimensions, partIndex, fit.width, fit.height, readable, required);
        } else if (part.sampleCount() < fit.expected) {
            note(Reason::TruncatedData, partIndex, fit.width, fit.height, readable, required);
        } else if (part.sampleCount() > fit.expected) {
            note(Reason::InvalidLayout, partIndex, fit.width, fit.height, readable, required);
        }
    }
};

[[nodiscard]] bool hasNonFiniteSamples(const FramePart& part, const std::size_t limit)
{
    return std::visit([&](const auto& values) {
        const std::size_t count = (std::min)(values.size(), limit);
        for (std::size_t index = 0; index < count; ++index) {
            if (!std::isfinite(convertedSample(values[index], part.sampleScale))) return true;
        }
        return false;
    }, part.samples);
}

void writeConvertedSamples(const FramePart& part, const Fit& fit, float* destination, std::uint8_t* mask)
{
    if (destination == nullptr) return;
    std::visit([&](const auto& values) {
        for (std::size_t index = 0; index < fit.available; ++index) {
            const float value = convertedSample(values[index], part.sampleScale);
            destination[index] = value;
            if (mask != nullptr) mask[index] = std::isfinite(value) ? 1U : 0U;
        }
    }, part.samples);
    for (std::size_t index = fit.available; index < fit.expected; ++index) {
        destination[index] = 0.0F;
        if (mask != nullptr) mask[index] = 1U;
    }
}

void writeRawSamples(const FramePart& part, const Fit& fit, std::uint16_t* destination)
{
    if (destination == nullptr) return;
    const auto* values = std::get_if<std::vector<std::uint16_t>>(&part.samples);
    if (values != nullptr && fit.available != 0U) {
        std::memcpy(destination, values->data(), fit.available * sizeof(std::uint16_t));
    }
    if (fit.available < fit.expected) {
        std::memset(destination + fit.available, 0, (fit.expected - fit.available) * sizeof(std::uint16_t));
    }
}

[[nodiscard]] bool holdsRawSamples(const FramePart& part) noexcept
{
    return std::holds_alternative<std::vector<std::uint16_t>>(part.samples);
}

[[nodiscard]] std::uint8_t graphicsBitDepth(const FramePart& part) noexcept
{
    return part.bitsPerSample == 0
        ? std::uint8_t{0}
        : static_cast<std::uint8_t>((std::min)(std::uint16_t{part.bitsPerSample}, std::uint16_t{255U}));
}

[[nodiscard]] std::string lowerCase(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return value;
}

[[nodiscard]] MeasurementFieldDescriptor fieldDescriptor(const FramePart& part, const char* fallbackName,
                                                         const MeasurementValueDomain domain)
{
    const std::string displayName = part.name.empty() ? std::string(fallbackName) : part.name;
    return {std::string("heliotis.") + lowerCase(displayName), displayName, "", domain,
            MeasurementSampleKind::GridSample, graphicsBitDepth(part)};
}

[[nodiscard]] std::optional<GraphicsLengthUnit> distanceUnit(const std::string& value) noexcept
{
    const std::string unit = lowerCase(value);
    if (unit == "nm") return GraphicsLengthUnit::Nanometer;
    if (unit == "um") return GraphicsLengthUnit::Micrometer;
    if (unit == "mm") return GraphicsLengthUnit::Millimeter;
    return std::nullopt;
}

[[nodiscard]] bool isRectifiedOutput(const std::string& outputMode) noexcept
{
    return lowerCase(outputMode) == "rectifiedc";
}

[[nodiscard]] bool hasUsableScan3dGeometry(const heliotis::Scan3dGeometry& geometry) noexcept
{
    if (!distanceUnit(geometry.distanceUnit).has_value() || !std::isfinite(geometry.zScale)
        || !std::isfinite(geometry.zOffset)) {
        return false;
    }
    return !isRectifiedOutput(geometry.outputMode)
        || (std::isfinite(geometry.xScale) && std::isfinite(geometry.yScale)
            && std::isfinite(geometry.xOffset) && std::isfinite(geometry.yOffset));
}

/** PFNC Mono code describing the sensor bit depth. */
[[nodiscard]] int monoPfnc(const std::uint8_t bits) noexcept
{
    switch (bits) {
    case 8: return 0x01080001;
    case 10: return 0x01100003;
    case 12: return 0x01100005;
    case 14: return 0x01100025;
    default: return 0x01100007;
    }
}

/** One image part planned for the builder; the builder copies and zero-fills. */
struct ImagePlan {
    std::size_t partIndex = 0;
    GraphicsImageSource source;
    int sourceFormat = 0;
    bool leastSignificant = false;
};

[[nodiscard]] std::optional<ImagePlan> planPartImage(const FramePart& part, const std::size_t partIndex,
                                                     AnomalyContext& anomalies)
{
    const auto fit = fitPart(part);
    if (!fit) {
        anomalies.note(Reason::MissingData, partIndex,
                       static_cast<int>((std::min)(std::size_t{part.width}, kIntMax)),
                       static_cast<int>((std::min)(std::size_t{part.height}, kIntMax)), 0U, 0U);
        return std::nullopt;
    }
    anomalies.noteFit(part, partIndex, *fit);

    ImagePlan plan;
    plan.partIndex = partIndex;
    GraphicsImageSource& source = plan.source;
    if (const auto* values = std::get_if<std::vector<std::uint16_t>>(&part.samples)) {
        const std::uint8_t bits = part.bitsPerSample == 0
            ? std::uint8_t{16}
            : (std::min)(part.bitsPerSample, std::uint8_t{16});
        const bool eightBit = bits <= 8;
        if (static_cast<std::size_t>(fit->width) > kIntMax / 2U) {
            anomalies.note(Reason::SizeLimitExceeded, partIndex, fit->width, fit->height,
                           part.sampleBytes(), static_cast<std::uint64_t>(fit->expected) * 2U);
            return std::nullopt;
        }
        source.data = values->data();
        source.bytes = fit->available * sizeof(std::uint16_t);
        source.width = fit->width;
        source.height = fit->height;
        source.stride = fit->width * 2;
        source.format = GraphicsImagePixelFormat::Mono16;
        source.conversion = eightBit ? GraphicsImageConversion::NarrowMono16To8
                                     : GraphicsImageConversion::Copy;
        source.significantBits = eightBit || bits >= 16 ? std::uint8_t{0} : bits;
        plan.sourceFormat = monoPfnc(eightBit ? std::uint8_t{8} : bits);
        plan.leastSignificant = source.significantBits != 0;
    } else {
        const std::size_t size = elementSize(part);
        if (static_cast<std::size_t>(fit->width) > kIntMax / size) {
            anomalies.note(Reason::SizeLimitExceeded, partIndex, fit->width, fit->height,
                           part.sampleBytes(), static_cast<std::uint64_t>(fit->expected) * size);
            return std::nullopt;
        }
        const int rowBytes = fit->width * static_cast<int>(size);
        source.data = std::visit([](const auto& payload) -> const void* { return payload.data(); },
                                 part.samples);
        source.bytes = fit->available * size;
        source.width = rowBytes;
        source.height = fit->height;
        source.stride = rowBytes;
        source.format = GraphicsImagePixelFormat::Mono8;
        source.conversion = GraphicsImageConversion::Copy;
        plan.sourceFormat = monoPfnc(8);
        if (size != sizeof(std::uint8_t)) {
            // Floating samples have no integer image format: bytes publish as raw Mono8.
            anomalies.note(Reason::UnsupportedFormat, partIndex, fit->width, fit->height,
                           part.sampleBytes(), static_cast<std::uint64_t>(fit->expected) * size);
        }
    }
    return plan;
}

/** Planned range: channels that fit the grid plus every non-sample field. */
struct PlannedRange {
    std::size_t partIndex = 0;
    int width = 0;
    int height = 0;
    GraphicsRangeChannel channels = GraphicsRangeChannel::None;
    RangeFrame fields;
    const FramePart* rangePart = nullptr;
    const FramePart* intensityPart = nullptr;
    const FramePart* confidencePart = nullptr;
    Fit rangeFit;
    Fit intensityFit;
    Fit confidenceFit;
};

[[nodiscard]] const FramePart* attachChannel(const Frame& frame, const FramePartKind kind, const Fit& grid,
                                             AnomalyContext& anomalies, Fit& channelFit)
{
    const auto index = findPartIndex(frame, kind);
    if (!index) return nullptr;
    const FramePart& part = frame.parts[*index];
    const auto fit = fitPart(part);
    if (!fit) return nullptr;
    if (part.width != static_cast<std::uint32_t>(grid.width)
        || part.height != static_cast<std::uint32_t>(grid.height)) {
        anomalies.note(Reason::InvalidLayout, *index, grid.width, grid.height, part.sampleBytes(),
                       static_cast<std::uint64_t>(grid.expected) * elementSize(part));
        return nullptr;
    }
    anomalies.noteFit(part, *index, *fit);
    channelFit = *fit;
    return &part;
}

[[nodiscard]] std::optional<PlannedRange> planRange(const Frame& frame, AnomalyContext& anomalies)
{
    const std::optional<std::size_t> typedRangeIndex = findPartIndex(frame, FramePartKind::Range);
    std::optional<std::size_t> rangeIndex;
    bool rawPartPreview = true;
    if (typedRangeIndex && frame.parts[*typedRangeIndex].sampleCount() != 0U) {
        rangeIndex = typedRangeIndex;
        rawPartPreview = frame.scan3dGeometry.has_value() && !hasUsableScan3dGeometry(*frame.scan3dGeometry);
    }
    if (!rangeIndex) {
        for (std::size_t index = 0; index < frame.parts.size(); ++index) {
            if (frame.parts[index].sampleCount() != 0U) {
                rangeIndex = index;
                break;
            }
        }
    }
    if (!rangeIndex) return std::nullopt;
    if (rangeIndex != typedRangeIndex) rawPartPreview = true;
    const FramePart& rangePart = frame.parts[*rangeIndex];

    const Fit rangeFit = *fitPart(rangePart);
    anomalies.noteFit(rangePart, *rangeIndex, rangeFit);
    rawPartPreview = rawPartPreview || rangeFit.oneRow;

    PlannedRange planned;
    planned.rangeFit = rangeFit;
    planned.intensityPart = attachChannel(frame, FramePartKind::Intensity, rangeFit, anomalies,
                                          planned.intensityFit);
    planned.confidencePart = attachChannel(frame, FramePartKind::Confidence, rangeFit, anomalies,
                                           planned.confidenceFit);

    GraphicsRangeChannel channels = GraphicsRangeChannel::None;
    if (hasNonFiniteSamples(rangePart, rangeFit.available)) channels |= GraphicsRangeChannel::ValidMask;
    if (holdsRawSamples(rangePart)) channels |= GraphicsRangeChannel::RangeRaw;
    if (planned.intensityPart != nullptr) {
        channels |= GraphicsRangeChannel::Intensity;
        if (hasNonFiniteSamples(*planned.intensityPart, planned.intensityFit.available)) {
            channels |= GraphicsRangeChannel::IntensityValidMask;
        }
        if (holdsRawSamples(*planned.intensityPart)) channels |= GraphicsRangeChannel::IntensityRaw;
    }
    if (planned.confidencePart != nullptr) {
        channels |= GraphicsRangeChannel::Confidence;
        if (hasNonFiniteSamples(*planned.confidencePart, planned.confidenceFit.available)) {
            channels |= GraphicsRangeChannel::ConfidenceValidMask;
        }
        if (holdsRawSamples(*planned.confidencePart)) channels |= GraphicsRangeChannel::ConfidenceRaw;
    }

    planned.channels = channels;
    planned.partIndex = *rangeIndex;
    planned.width = rangeFit.width;
    planned.height = rangeFit.height;
    planned.rangePart = &rangePart;

    RangeFrame& range = planned.fields;
    const bool hasCalibratedZ = !rawPartPreview && frame.scan3dGeometry.has_value();
    range.width = rangeFit.width;
    range.height = rangeFit.height;
    range.rangeField = fieldDescriptor(rangePart, rawPartPreview ? "Raw Part" : "Range",
                                       hasCalibratedZ ? MeasurementValueDomain::Calibrated
                                                      : MeasurementValueDomain::Native);
    range.rangeBits = graphicsBitDepth(rangePart);
    range.zScale = 1.0;
    range.zOffset = 0.0;
    range.xScale = (std::numeric_limits<double>::quiet_NaN)();
    range.yScale = (std::numeric_limits<double>::quiet_NaN)();
    range.xOffset = (std::numeric_limits<double>::quiet_NaN)();
    range.yOffset = (std::numeric_limits<double>::quiet_NaN)();
    if (hasCalibratedZ) {
        const heliotis::Scan3dGeometry& geometry = *frame.scan3dGeometry;
        range.lengthUnit = *distanceUnit(geometry.distanceUnit);
        range.zScale = geometry.zScale;
        range.zOffset = geometry.zOffset;
        if (isRectifiedOutput(geometry.outputMode)) {
            range.xScale = geometry.xScale;
            range.yScale = geometry.yScale;
            range.xOffset = geometry.xOffset;
            range.yOffset = geometry.yOffset;
        } else {
            // CalibratedC has physical Z and pixel X/Y; do not invent a pitch.
            range.xyCoordinateMode = RangeFrameXYCoordinateMode::PixelGrid;
        }
    } else if (!rangeFit.oneRow) {
        range.xyCoordinateMode = RangeFrameXYCoordinateMode::PixelGrid;
    }
    range.sensorType = rawPartPreview
        ? "Heliotis H8 (raw part preview)"
        : (frame.scan3dGeometry
               ? (range.xyCoordinateMode == RangeFrameXYCoordinateMode::PixelGrid
                      ? "Heliotis H8 (CalibratedC pixel grid)"
                      : "Heliotis H8")
               : "Heliotis H8 (raw range)");
    range.frameId = frame.frameId;
    if (planned.intensityPart != nullptr) {
        range.intensityField = fieldDescriptor(*planned.intensityPart, "Intensity",
                                               MeasurementValueDomain::Native);
        range.intensityBits = graphicsBitDepth(*planned.intensityPart);
    }
    if (planned.confidencePart != nullptr) {
        range.confidenceField = fieldDescriptor(*planned.confidencePart, "Confidence",
                                                MeasurementValueDomain::Native);
        range.confidenceBits = graphicsBitDepth(*planned.confidencePart);
    }
    return planned;
}

[[nodiscard]] std::string imageName(const FramePart& part)
{
    if (!part.name.empty()) return part.name;
    switch (part.kind) {
    case FramePartKind::Intensity: return "Intensity";
    case FramePartKind::Confidence: return "Confidence";
    case FramePartKind::Range: return "Range";
    case FramePartKind::Unknown: break;
    }
    return "Raw Part";
}

/** Device-reported chunk facts of this capture, on every resource. */
template <typename Resource>
void stampCapture(Resource& resource, const Frame& frame)
{
    GraphicsCaptureInfo& capture = resource.capture();
    if (frame.timestampNs) {
        capture.time.ticks = *frame.timestampNs;
        capture.time.ticksPerSecond = 1000000000ULL;
        capture.time.clock = GraphicsClock::Device;
        capture.attributes.setInteger("ChunkTimestamp",
                                      static_cast<std::int64_t>(*frame.timestampNs));
    }
    if (frame.nativeFrameId
        && *frame.nativeFrameId <= static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) {
        capture.attributes.setInteger("ChunkFrameID", static_cast<std::int64_t>(*frame.nativeFrameId));
    }
}

} // namespace

namespace heliotis {

const char* frameFitWarning(const HeliotisRangeRejection::Reason reason) noexcept
{
    switch (reason) {
    case HeliotisRangeRejection::Reason::None:
        return nullptr;
    case HeliotisRangeRejection::Reason::MissingRange:
        return "[Heliotis C4] The frame carried no usable range part.";
    case HeliotisRangeRejection::Reason::MissingData:
        return "[Heliotis C4] A frame part carried no data and was omitted.";
    case HeliotisRangeRejection::Reason::InvalidDimensions:
        return "[Heliotis C4] Frame dimensions were unusable; the delivered samples were published as one row.";
    case HeliotisRangeRejection::Reason::UnsupportedFormat:
        return "[Heliotis C4] A frame part had no matching image format; its bytes were published as raw Mono8.";
    case HeliotisRangeRejection::Reason::InvalidLayout:
        return "[Heliotis C4] Frame data did not match the declared layout; it was fitted to the declared shape.";
    case HeliotisRangeRejection::Reason::StrideBelowMinimum:
        return "[Heliotis C4] Frame data stride was below the minimum; the data was fitted to the declared shape.";
    case HeliotisRangeRejection::Reason::TruncatedData:
        return "[Heliotis C4] Frame data was shorter than the declared size; the missing samples were filled with zeros.";
    case HeliotisRangeRejection::Reason::MissingCalibration:
    case HeliotisRangeRejection::Reason::InvalidCalibration:
    case HeliotisRangeRejection::Reason::UnsupportedGeometry:
    case HeliotisRangeRejection::Reason::UnsupportedUnit:
        return "[Heliotis C4] Frame calibration was unusable; the range was published in its native domain.";
    case HeliotisRangeRejection::Reason::SizeLimitExceeded:
        return "[Heliotis C4] A frame part exceeded the size limit and was omitted.";
    case HeliotisRangeRejection::Reason::StorageRefused:
        return "[Heliotis C4] Frame storage was refused.";
    }
    return "[Heliotis C4] Frame calibration was unusable; the range was published in its native domain.";
}

FrameConversion convertFrame(const Frame& frame, GraphicsFrameBuilder& builder)
{
    FrameConversion outcome;
    outcome.anomalies = frame.anomalies;
    for (std::size_t index = 0; index < outcome.anomalies.count; ++index) {
        outcome.anomalies.entries[index].frameSequence = frame.sequence;
    }
    if (frame.parts.empty()) {
        outcome.frame = GraphicsFrameError::InvalidInput;
        return outcome;
    }

    AnomalyContext anomalies;
    anomalies.list = &outcome.anomalies;
    anomalies.partCount = frame.parts.size();
    anomalies.sequence = frame.sequence;

    // Plan first: a floating intensity part attached to the grid stays a channel.
    const std::optional<PlannedRange> rangePlan = planRange(frame, anomalies);
    std::vector<ImagePlan> imagePlans;
    for (std::size_t partIndex = 0; partIndex < frame.parts.size(); ++partIndex) {
        const FramePart& part = frame.parts[partIndex];
        bool imagePart = false;
        switch (part.kind) {
        case FramePartKind::Intensity:
            imagePart = !(rangePlan && rangePlan->intensityPart == &part && !holdsRawSamples(part));
            break;
        case FramePartKind::Confidence:
            imagePart = !(rangePlan && rangePlan->confidencePart == &part);
            break;
        case FramePartKind::Range:
            imagePart = part.sampleCount() != 0U && !(rangePlan && rangePlan->rangePart == &part);
            break;
        case FramePartKind::Unknown:
            imagePart = !(rangePlan && rangePlan->rangePart == &part);
            break;
        }
        if (!imagePart) continue;
        if (auto plan = planPartImage(part, partIndex, anomalies)) imagePlans.push_back(*plan);
    }
    if (!rangePlan && imagePlans.empty()) {
        outcome.frame = GraphicsFrameError::InvalidInput;
        return outcome;
    }

    builder.metadata().frameId = frame.frameId;

    std::vector<GraphicsFrameBuilder::Image> images;
    images.reserve(imagePlans.size());
    std::size_t imageOrdinal = 0;
    for (const ImagePlan& plan : imagePlans) {
        const FramePart& part = frame.parts[plan.partIndex];
        std::string name = imageName(part);
        std::size_t duplicates = 0;
        for (const ImagePlan& other : imagePlans) {
            if (imageName(frame.parts[other.partIndex]) == name) ++duplicates;
        }
        if (duplicates > 1) name += " " + std::to_string(imageOrdinal + 1);
        ++imageOrdinal;
        auto image = builder.addImage(resourceId("image", plan.partIndex), plan.source, name, kResourceGroup);
        image->sourceFormat = plan.sourceFormat;
        image->bitsPerPixel = GraphicsImageValidation::packedBitsPerPixel(image->pixelFormat);
        image->frameSequence = frame.sequence;
        if (plan.leastSignificant) image->bitAlignment = GraphicsImageBitAlignment::LeastSignificant;
        stampCapture(image, frame);
        images.push_back(image);
    }

    std::optional<GraphicsFrameBuilder::Range> rangeResource;
    if (rangePlan) {
        auto range = builder.addRange(resourceId("range", rangePlan->partIndex), rangePlan->width,
                                      rangePlan->height, rangePlan->channels, "Range", kResourceGroup);
        RangeFrame& fields = *range;
        fields = rangePlan->fields;
        stampCapture(range, frame);
        rangeResource = range;
    }

    if (rangeResource) {
        const GraphicsRangeChannel channels = rangePlan->channels;
        const auto has = [channels](const GraphicsRangeChannel channel) {
            return hasGraphicsRangeChannel(channels, channel);
        };
        writeConvertedSamples(*rangePlan->rangePart, rangePlan->rangeFit, rangeResource->z(),
                              has(GraphicsRangeChannel::ValidMask) ? rangeResource->validMask() : nullptr);
        if (has(GraphicsRangeChannel::RangeRaw)) {
            writeRawSamples(*rangePlan->rangePart, rangePlan->rangeFit, rangeResource->rangeRaw());
        }
        if (rangePlan->intensityPart != nullptr) {
            writeConvertedSamples(*rangePlan->intensityPart, rangePlan->intensityFit,
                                  rangeResource->intensity(),
                                  has(GraphicsRangeChannel::IntensityValidMask)
                                      ? rangeResource->intensityValidMask()
                                      : nullptr);
            if (has(GraphicsRangeChannel::IntensityRaw)) {
                writeRawSamples(*rangePlan->intensityPart, rangePlan->intensityFit,
                                rangeResource->intensityRaw());
            }
        }
        if (rangePlan->confidencePart != nullptr) {
            writeConvertedSamples(*rangePlan->confidencePart, rangePlan->confidenceFit,
                                  rangeResource->confidence(),
                                  has(GraphicsRangeChannel::ConfidenceValidMask)
                                      ? rangeResource->confidenceValidMask()
                                      : nullptr);
            if (has(GraphicsRangeChannel::ConfidenceRaw)) {
                writeRawSamples(*rangePlan->confidencePart, rangePlan->confidenceFit,
                                rangeResource->confidenceRaw());
            }
        }
    }

    outcome.frame = builder.publish();
    return outcome;
}

} // namespace heliotis
