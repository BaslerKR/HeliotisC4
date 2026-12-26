#pragma once

#include "HeliotisFrameAnomalies.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace heliotis {

/** @brief Per-run producer diagnostics; waiting for a trigger is not a failed frame. */
struct RuntimeDiagnostics {
    bool grabbing = false;
    std::uint64_t delivered = 0;
    std::uint64_t failed = 0;
};

enum class FeatureType {
    Unknown,
    Integer,
    Float,
    String,
    Enumeration,
    Command,
    Boolean
};

enum class FeatureAccess {
    Unknown,
    NotImplemented,
    NotAvailable,
    ReadOnly,
    WriteOnly,
    ReadWrite
};

/** Selects host-side Single or Live completion; device acquisition stays Continuous. */
enum class AcquisitionMode {
    SingleFrame,
    Continuous
};

/** Receives the few messages the user has to read; `warning` marks a problem. Called from any thread. */
using LogCallback = std::function<void(const std::string& message, bool warning)>;

/** Fixed facts of an opened device; a value the device does not give stays empty. */
struct DeviceIdentity {
    std::string vendor;
    std::string model;
    std::string serialNumber;
};

struct DeviceDescriptor {
    std::int64_t interfaceIndex = -1;
    std::int64_t deviceIndex = -1;
    std::string interfaceName;
    std::string deviceName;
    /** Serial number of the device; empty when the producer gives none. */
    std::string serialNumber;
};

// SDK-neutral, deep-owned payload types. C4 buffers must be copied into this
// contract before C4Buf_release(), so hosts can consume a frame independently
// of the C4Utility lifetime.
enum class FramePartKind {
    Unknown,
    Range,
    Intensity,
    Confidence
};

enum class FramePartGetter { Unknown, Uint16, Float64 };

/**
 * One copied buffer part.
 *
 * `width` and `height` are the declared shape. `samples` holds exactly what the
 * SDK delivered, so a short or longer payload is kept as delivered and the
 * consumer fits it to the declared shape (zero-filling a short tail and, for
 * channel data, marking it invalid). The
 * `std::uint8_t` alternative carries bytes whose length is not a whole number of
 * samples, or whose format is unknown; a derived raw preview may represent
 * those bytes as Mono8.
 */
struct FramePart {
    FramePartKind kind = FramePartKind::Unknown;
    std::string name;
    std::string pixelFormat;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint8_t bitsPerSample = 0;
    std::variant<std::vector<std::uint16_t>, std::vector<double>, std::vector<std::uint8_t>> samples;
    double sampleScale = 1.0;
    // Facts reported by C4Hdl before fitting the part. No PFNC namespace is
    // implied by the numeric value or the vendor's format name.
    std::optional<std::int64_t> reportedPixelFormatCode;
    std::optional<std::int64_t> reportedPartIndex;
    std::vector<std::int64_t> reportedDimensions;
    // The C4Hdl getter's host representation, including raw remainder bytes.
    // This does not assert the physical transport/storage encoding.
    FramePartGetter reportedGetter = FramePartGetter::Unknown;

    /** Samples (or raw bytes) the part carries, independent of its declared shape. */
    [[nodiscard]] std::size_t sampleCount() const noexcept
    {
        return std::visit([](const auto& values) { return values.size(); }, samples);
    }

    /** Bytes the part carries, independent of its declared shape. */
    [[nodiscard]] std::uint64_t sampleBytes() const noexcept
    {
        return std::visit([](const auto& values) {
            using Value = typename std::decay_t<decltype(values)>::value_type;
            return static_cast<std::uint64_t>(values.size()) * sizeof(Value);
        }, samples);
    }

    /** True when the payload is exactly the declared shape; a shape mismatch is still deliverable. */
    [[nodiscard]] bool isValid() const noexcept
    {
        if (width == 0 || height == 0 || !std::isfinite(sampleScale))
        {
            return false;
        }

        const auto unsignedWidth = static_cast<std::size_t>(width);
        const auto unsignedHeight = static_cast<std::size_t>(height);
        if (unsignedHeight > (std::numeric_limits<std::size_t>::max)() / unsignedWidth)
        {
            return false;
        }

        const std::size_t expectedSampleCount = unsignedWidth * unsignedHeight;
        return sampleCount() == expectedSampleCount;
    }
};

// Deep-owned Scan3d chunk metadata for an H8 Surface part.  The values use
// the unit named by distanceUnit and transform a sample as value * scale +
// offset.  RectifiedC supplies a uniform A/B grid; CalibratedC does not.
struct Scan3dGeometry {
    std::string outputMode;
    std::string distanceUnit;
    double xScale = std::numeric_limits<double>::quiet_NaN();
    double yScale = std::numeric_limits<double>::quiet_NaN();
    double zScale = std::numeric_limits<double>::quiet_NaN();
    double xOffset = std::numeric_limits<double>::quiet_NaN();
    double yOffset = std::numeric_limits<double>::quiet_NaN();
    double zOffset = std::numeric_limits<double>::quiet_NaN();
};

struct Frame {
    /** Acquisition sequence assigned by the acquisition worker for this received capture. */
    std::uint64_t sequence = 0;
    /** Textual frame ID derived from ChunkFrameID for GraphicsEngine metadata. */
    std::string frameId;
    /** Native ChunkFrameID when the SDK reported a non-negative integer; zero is valid. */
    std::optional<std::uint64_t> nativeFrameId;
    std::vector<FramePart> parts;
    std::optional<Scan3dGeometry> scan3dGeometry;
    /** Native ChunkTimestamp in nanoseconds when the SDK reported a non-negative integer. */
    std::optional<std::uint64_t> timestampNs;
    /** Deviations seen while copying the SDK buffer; the frame was fitted, not rejected. */
    HeliotisFrameAnomalies anomalies;

    /** True when every part is exactly its declared shape; an incomplete frame is still deliverable. */
    [[nodiscard]] bool isValid() const noexcept
    {
        if (parts.empty())
        {
            return false;
        }

        for (const auto& part : parts)
        {
            if (!part.isValid())
            {
                return false;
            }
        }
        return true;
    }
};

// A deep-owned, SDK-neutral view of C4 feature metadata for the Qt control tree.
struct FeatureDescriptor {
    std::string categoryPath;
    std::string displayName;
    std::string valueText;
    std::string description;
    FeatureType type = FeatureType::Unknown;
    FeatureAccess access = FeatureAccess::Unknown;
    std::vector<std::string> enumEntries;
    // Optional SDK-reported numeric bounds. Absent values were not reported.
    std::optional<std::int64_t> integerMinimum;
    std::optional<std::int64_t> integerMaximum;
    std::optional<std::int64_t> integerIncrement;
    std::optional<double> floatMinimum;
    std::optional<double> floatMaximum;
    std::optional<double> floatIncrement;
};

/** @brief Typed kind of one compact panel observation entry. */
enum class PanelObservationKind {
    Integer,
    Float,
    Boolean,
    String
};

/** @brief Neutral emphasis assigned from the entry semantics. */
enum class PanelObservationTone {
    Neutral,
    Positive,
    Active,
    Attention
};

/** @brief Panel row of one observation entry. */
enum class PanelObservationPlacement {
    Telemetry,
    Indicator,
    ActionState
};

/** @brief Cached SDK metadata of one mapped feature, without its live value. */
struct PanelFeatureInfo {
    FeatureType type = FeatureType::Unknown;
    FeatureAccess access = FeatureAccess::Unknown;
    std::vector<std::string> enumEntries;
    std::string description;
};

/**
 * @brief One targeted panel observation.
 * @note `available` is true exactly when `value` was read in this sample; an
 *       unavailable entry carries the reason and no value so unknown is never
 *       rendered as OFF. Unsupported features are omitted by the producer.
 */
struct PanelObservationEntry {
    std::string id;
    std::string label;
    std::string sourceFeature;
    std::string unit;
    std::string icon;
    std::string compactLabel;
    std::string stateLabel;
    PanelObservationKind kind = PanelObservationKind::String;
    PanelObservationTone tone = PanelObservationTone::Neutral;
    PanelObservationPlacement placement = PanelObservationPlacement::Indicator;
    bool supported = false;
    bool available = false;
    std::optional<std::variant<std::int64_t, double, bool, std::string>> value;
    std::string unavailableReason;
};

/** @brief One targeted sample plus whether a selector restore failed during it. */
struct PanelObservation {
    std::vector<PanelObservationEntry> entries;
    bool selectorRestoreFailed = false;
};

class HeliotisC4 {
public:
    using FeatureList = std::vector<FeatureDescriptor>;
};

} // namespace heliotis
