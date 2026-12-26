#include "HeliotisFrameConversion.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <vector>

namespace {

bool check(const bool condition, const char* message)
{
    if (!condition) std::cerr << message << '\n';
    return condition;
}

[[nodiscard]] heliotis::FrameConversion convert(const heliotis::Frame& frame)
{
    GraphicsFrameBuilder builder;
    return heliotis::convertFrame(frame, builder);
}

[[nodiscard]] const RangeFrame* rangeOf(const heliotis::FrameConversion& conversion)
{
    if (!conversion.frame) return nullptr;
    const GraphicsRangeResource* resource = conversion.frame.value().firstRange();
    return resource ? &resource->payload : nullptr;
}

using Reason = heliotis::HeliotisRangeRejection::Reason;

} // namespace

int main()
{
    heliotis::Frame frame;
    frame.sequence = 7;
    frame.frameId = "h8-7";
    frame.parts = {
        {heliotis::FramePartKind::Range, "Range", "Coord3D_ABC32f", 2, 2, 64,
         std::vector<double>{1.5, 2.5, 3.5, 4.5}},
        {heliotis::FramePartKind::Intensity, "Intensity", "Mono16", 2, 2, 16,
         std::vector<std::uint16_t>{10U, 20U, 30U, 40U}},
    };
    frame.scan3dGeometry = heliotis::Scan3dGeometry{"RectifiedC", "um", 2.0, 3.0, 0.5, 100.0, 200.0, -10.0};
    frame.parts.at(1).sampleScale = 0.5;

    const auto scene = convert(frame);
    const RangeFrame* rangePointer = rangeOf(scene);
    if (!check(rangePointer != nullptr, "A valid H8 range part must produce a range.")) return 1;
    const GraphicsFrame& published = scene.frame.value();
    const RangeFrame& range = *rangePointer;
    const std::array<std::uint8_t, 8> mono16Bytes{10U, 0U, 20U, 0U, 30U, 0U, 40U, 0U};
    if (!check(range.width == 2 && range.height == 2 && range.zValues.size() == 4U
                   && range.intensity.size() == 4U && range.rangeField.displayName == "Range"
                   && range.intensityField.displayName == "Intensity"
                   && std::fabs(range.zValues.at(3) - 4.5F) < 0.0000001F
                   && std::fabs(range.intensity.at(1) - 10.0F) < 0.0001F && range.intensityBits == 16U
                   && range.lengthUnit == GraphicsLengthUnit::Micrometer
                   && std::fabs(range.xScale - 2.0) < 0.0000001 && std::fabs(range.yScale - 3.0) < 0.0000001
                   && std::fabs(range.zScale - 0.5) < 0.0000001
                   && std::fabs(range.xOffset - 100.0) < 0.0000001
                   && std::fabs(range.yOffset - 200.0) < 0.0000001
                   && std::fabs(range.zOffset + 10.0) < 0.0000001
                   && std::fabs(range.physicalXAt(3, 1, GraphicsLengthUnit::Millimeter) - 0.102F) < 0.0000001F
                   && std::fabs(range.physicalYAt(3, 1, GraphicsLengthUnit::Millimeter) - 0.203F) < 0.0000001F
                   && std::fabs(range.physicalZAt(3, GraphicsLengthUnit::Millimeter) + 0.00775F) < 0.0000001F,
               "The frame must preserve H8 geometry, values and metadata.")
        || !check(published.ranges().size() == 1U && published.images().size() == 1U
                      && published.ranges().front().descriptor.id == "range.0:0.0"
                      && published.ranges().front().descriptor.groupId == "0:0"
                      && published.images().front().descriptor.id == "image.0:0.1"
                      && published.images().front().descriptor.groupId == "0:0"
                      && published.images().front().descriptor.displayName == "Intensity"
                      && published.images().front().descriptor.registration
                          == GraphicsImageRegistration::Unspecified
                      && range.canDerivePointCloud(),
                  "One grouped range and intensity image must publish.")
        || !check(published.images().front().payload.pixelFormat == GraphicsImagePixelFormat::Mono16
                      && published.images().front().payload.width == 2
                      && published.images().front().payload.height == 2
                      && published.images().front().payload.stride == 4
                      && published.images().front().payload.pixels.size() == mono16Bytes.size()
                      && published.images().front().payload.declaredMonoSourceBits == 0
                      && published.images().front().payload.packing
                          == GraphicsImagePacking::Packed
                      && published.images().front().payload.frameSequence == 7U
                      && std::memcmp(published.images().front().payload.data(), mono16Bytes.data(),
                                     mono16Bytes.size())
                          == 0,
                  "The intensity image must keep unscaled Mono16 sensor codes.")) {
        return 1;
    }

    // The C4Hdl typed getter exposes host samples, not confirmed original
    // transport packing. A numeric value resembling PFNC is still a vendor
    // report; a missing report is distinct from a reported zero.
    {
        auto reported = frame;
        auto& height = reported.parts[0];
        height.reportedPixelFormatCode = 0;
        height.reportedPartIndex = 2;
        height.reportedDimensions = {2, 2};
        height.reportedGetter = heliotis::FramePartGetter::Float64;
        auto& intensity = reported.parts[1];
        intensity.pixelFormat = "Mono12";
        intensity.bitsPerSample = 12;
        intensity.reportedPixelFormatCode = 0x01100005;
        intensity.reportedPartIndex = 4;
        intensity.reportedDimensions = {2, 2};
        intensity.reportedGetter = heliotis::FramePartGetter::Uint16;
        reported.parts.push_back({heliotis::FramePartKind::Confidence, "Confidence", "", 2, 2, 64,
                                  std::vector<double>{0.25, 0.5, 0.75, 1.0}});
        reported.parts.back().reportedGetter = heliotis::FramePartGetter::Float64;
        reported.parts.back().reportedPartIndex = 5;
        reported.parts.back().reportedDimensions = {2, 2};
        reported.parts.push_back({heliotis::FramePartKind::Unknown, "Vendor Extra", "Vendor Extra", 3, 1, 8,
                                  std::vector<std::uint8_t>{0x10, 0x20, 0x30}});
        constexpr std::uint64_t wideCode = 0x100000001ULL;
        reported.parts.back().reportedPixelFormatCode = static_cast<std::int64_t>(wideCode);
        reported.parts.back().reportedPartIndex = 6;
        reported.parts.back().reportedDimensions = {3, 1};
        reported.parts.back().reportedGetter = heliotis::FramePartGetter::Uint16;
        const auto converted = convert(reported);
        if (!check(static_cast<bool>(converted.frame), "Source-bearing C4 frame must publish.")) return 1;
        const auto& result = converted.frame.value();
        const auto sources = result.sourceComponents();
        if (!check(sources.size() == 4 && result.ranges().size() == 1 && result.images().size() == 2,
                   "Retain four delivered source parts alongside existing interpreted resources.")) return 1;

        for (std::size_t i = 0; i < reported.parts.size(); ++i) {
            const auto& part = reported.parts[i];
            const auto& source = sources[i];
            const auto& layout = source.payload.layout;
            const auto& sample = layout.parts.at(0);
            const auto& bytes = source.payload.partBytes.at(0);
            const auto* expected = std::visit([](const auto& data) -> const void* { return data.data(); },
                                               part.samples);
            const auto* ordinal = source.descriptor.capture.attributes.find("C4Hdl.PartIndex");
            const auto* dimensions = source.descriptor.capture.attributes.find("C4Hdl.ReportedDimensions");
            if (!check(layout.format.has_value() == part.reportedPixelFormatCode.has_value()
                           && !layout.standardLayoutFormat && !sample.standardLayoutFormat
                           && layout.reportedFormatName == part.pixelFormat
                           && !sample.raster && !sample.source.partId
                           && sample.source.reportedWidth == static_cast<std::uint64_t>(part.reportedDimensions[0])
                           && sample.source.reportedHeight == static_cast<std::uint64_t>(part.reportedDimensions[1])
                           && bytes.size() == part.sampleBytes()
                           && std::memcmp(bytes.data(), expected, bytes.size()) == 0
                           && ordinal && ordinal->integer == *part.reportedPartIndex
                           && dimensions && dimensions->text == (i == 3 ? "3,1" : "2,2"),
                       "Retain exact C4Hdl getter bytes and report, without inferred transport layout.")) return 1;
            if (layout.format
                && !check(layout.format->authority == GraphicsFormatAuthority::Vendor
                              && layout.format->vendorAuthority == "Heliotis.C4Hdl"
                              && layout.format->code == static_cast<std::uint64_t>(*part.reportedPixelFormatCode)
                              && !layout.format->namespaceCode,
                          "Retain vendor identity without labelling it PFNC.")) return 1;
        }
        const auto& interpreted = result.ranges().front();
        const auto& image = result.images().front();
        if (!check(sources[0].payload.layout.format->code == 0
                       && !sources[2].payload.layout.format
                       && sources[3].payload.layout.format->code == wideCode
                       && interpreted.descriptor.sampleAliases.empty()
                       && interpreted.descriptor.derivedFromSources.size() == 3
                       && image.descriptor.sampleAliases.empty()
                       && image.descriptor.derivedFromSources.size() == 1
                       && image.descriptor.derivedFromSources.front().sourceComponentId == sources[1].descriptor.id
                       && image.payload.sourceFormat == 0x01100005
                       && image.payload.declaredMonoSourceBits == 12U
                       && result.images()[1].payload.sourceFormat == 0
                       && interpreted.payload.zValues.at(3) == 4.5F
                       && interpreted.payload.intensity.at(1) == 10.0F,
                   "Vendor identity and derived storage remain distinct, calibrated values remain unchanged.")) return 1;
    }

    frame.parts.at(1).bitsPerSample = 12;
    const auto twelveBit = convert(frame);
    if (!check(twelveBit.frame && twelveBit.frame.value().images().size() == 1U
                   && twelveBit.frame.value().images().front().payload.declaredMonoSourceBits == 12U,
               "A 12-bit intensity part must declare its bits in Mono16 samples.")) {
        return 1;
    }

    frame.parts.at(1).bitsPerSample = 8;
    frame.parts.at(1).samples = std::vector<std::uint16_t>{10U, 300U, 30U, 40U};
    const std::array<std::uint8_t, 4> mono8Bytes{10U, 255U, 30U, 40U};
    const auto eightBit = convert(frame);
    if (!check(eightBit.frame && eightBit.frame.value().images().size() == 1U
                   && eightBit.frame.value().images().front().payload.pixelFormat
                       == GraphicsImagePixelFormat::Mono8
                   && eightBit.frame.value().images().front().payload.stride == 2
                   && eightBit.frame.value().images().front().payload.pixels.size() == mono8Bytes.size()
                   && std::memcmp(eightBit.frame.value().images().front().payload.data(),
                                  mono8Bytes.data(), mono8Bytes.size())
                       == 0,
               "An 8-bit intensity part must become a saturated Mono8 image.")) {
        return 1;
    }

    frame.parts.at(1).samples = std::vector<std::uint16_t>{10U, 300U, 30U};
    const std::array<std::uint8_t, 4> shortMono8Bytes{10U, 255U, 30U, 0U};
    const auto shortPart = convert(frame);
    if (!check(shortPart.frame && shortPart.frame.value().ranges().size() == 1U
                   && shortPart.frame.value().images().size() == 1U
                   && shortPart.frame.value().images().front().payload.width == 2
                   && shortPart.frame.value().images().front().payload.height == 2
                   && std::memcmp(shortPart.frame.value().images().front().payload.data(),
                                  shortMono8Bytes.data(), shortMono8Bytes.size())
                       == 0,
               "A short part must publish zero-filled at its declared shape.")) {
        return 1;
    }

    auto malformed = frame;
    malformed.parts.at(1).width = 0;
    const auto oneRow = convert(malformed);
    const std::array<std::uint8_t, 3> oneRowBytes{10U, 255U, 30U};
    if (!check(oneRow.frame && oneRow.frame.value().images().size() == 1U
                   && oneRow.frame.value().images().front().payload.width == 3
                   && oneRow.frame.value().images().front().payload.height == 1
                   && std::memcmp(oneRow.frame.value().images().front().payload.data(),
                                  oneRowBytes.data(), oneRowBytes.size())
                       == 0,
               "A part without a declared shape must publish as one row.")) {
        return 1;
    }
    frame.parts.at(1).bitsPerSample = 16;
    frame.parts.at(1).samples = std::vector<std::uint16_t>{10U, 20U, 30U, 40U};

    auto twoImages = frame;
    twoImages.parts.push_back(twoImages.parts.at(1));
    const auto pairedImages = convert(twoImages);
    if (!check(pairedImages.frame && pairedImages.frame.value().images().size() == 2U
                   && pairedImages.frame.value().images()[0].descriptor.displayName == "Intensity 1"
                   && pairedImages.frame.value().images()[1].descriptor.displayName == "Intensity 2"
                   && pairedImages.frame.value().images()[1].descriptor.id == "image.0:0.2",
               "Repeated intensity names must stay distinguishable.")) {
        return 1;
    }

    auto floatingIntensity = frame;
    floatingIntensity.parts.at(1).samples = std::vector<double>{1.0, 2.0, 3.0, 4.0};
    const auto floatingScene = convert(floatingIntensity);
    if (!check(floatingScene.frame && floatingScene.frame.value().images().empty()
                   && floatingScene.frame.value().ranges().front().payload.intensity.size() == 4U,
               "Floating intensity remains a range channel without an image.")) {
        return 1;
    }

    frame.scan3dGeometry->outputMode = "CalibratedC";
    const auto calibratedScene = convert(frame);
    const RangeFrame* calibratedRange = rangeOf(calibratedScene);
    if (!check(calibratedRange != nullptr
                   && calibratedRange->rangeField.domain == MeasurementValueDomain::Calibrated
                   && calibratedRange->xyCoordinateMode == RangeFrameXYCoordinateMode::PixelGrid
                   && !calibratedRange->hasPhysicalXY()
                   && !std::isfinite(calibratedRange->physicalXAt(0, 0, GraphicsLengthUnit::Millimeter)),
               "CalibratedC must keep pixel-grid X/Y without a stored pitch.")) {
        return 1;
    }

    frame.scan3dGeometry.reset();
    const auto rawScene = convert(frame);
    const RangeFrame* rawRange = rangeOf(rawScene);
    if (!check(rawRange != nullptr && rawRange->rangeField.domain == MeasurementValueDomain::Native
                   && rawRange->xyCoordinateMode == RangeFrameXYCoordinateMode::PixelGrid
                   && rawRange->canDeriveSurface() && !rawRange->canDerivePointCloud()
                   && rawRange->sensorType == "Heliotis H8 (raw range)",
               "Range data without Scan3d geometry must stay a native pixel-grid height map.")) {
        return 1;
    }

    frame.scan3dGeometry = heliotis::Scan3dGeometry{"RectifiedC", "unsupported-unit", 2.0, 3.0, 0.5,
                                                    100.0, 200.0, -10.0};
    const auto invalidScene = convert(frame);
    const RangeFrame* invalidRange = rangeOf(invalidScene);
    if (!check(invalidRange != nullptr
                   && invalidRange->rangeField.domain == MeasurementValueDomain::Native
                   && invalidRange->xyCoordinateMode == RangeFrameXYCoordinateMode::PixelGrid
                   && invalidRange->canDeriveSurface(),
               "Invalid Scan3d geometry must fall back to a pixel-grid height map.")) {
        return 1;
    }

    heliotis::Frame rawFrame;
    rawFrame.sequence = 8;
    rawFrame.parts = {{heliotis::FramePartKind::Unknown, {}, "Mono16", 2, 2, 16,
                       std::vector<std::uint16_t>{11U, 22U, 33U, 44U}}};
    const auto rawPreview = convert(rawFrame);
    const RangeFrame* rawPreviewRange = rangeOf(rawPreview);
    if (!check(rawPreviewRange != nullptr
                   && rawPreviewRange->rangeField.displayName == "Raw Part"
                   && rawPreviewRange->xyCoordinateMode == RangeFrameXYCoordinateMode::PixelGrid
                   && rawPreviewRange->canDeriveSurface() && rawPreviewRange->zValues.size() == 4U
                   && std::fabs(rawPreviewRange->zValues.at(2) - 33.0F) < 0.0001F,
               "A valid unclassified part must still produce a raw preview.")) {
        return 1;
    }

    rawFrame.parts.push_back({heliotis::FramePartKind::Intensity, "Intensity", "Mono16", 0, 0, 16,
                              std::vector<std::uint16_t>{}});
    if (!check(!rawFrame.isValid() && convert(rawFrame).frame,
               "An invalid auxiliary part must not hide a valid displayable part.")) {
        return 1;
    }

    {
        heliotis::Frame full;
        full.sequence = 9;
        full.frameId = "h8-9";
        full.nativeFrameId = 42U;
        full.timestampNs = 123456789ULL;
        const double nan = (std::numeric_limits<double>::quiet_NaN)();
        full.parts = {
            {heliotis::FramePartKind::Range, "Range", "Coord3D_ABC32f", 2, 2, 64,
             std::vector<double>{1.5, nan, 3.5, 4.5}},
            {heliotis::FramePartKind::Intensity, "Intensity", "Mono16", 2, 2, 16,
             std::vector<double>{5.0, nan, 15.0, 20.0}},
            {heliotis::FramePartKind::Confidence, "Confidence", "Confidence32f", 2, 2, 32,
             std::vector<std::uint16_t>{1U, 2U, 3U, 4U}},
        };
        full.scan3dGeometry = heliotis::Scan3dGeometry{"RectifiedC", "um", 2.0, 3.0, 0.5, 100.0, 200.0, -10.0};
        const auto converted = convert(full);
        const RangeFrame* convertedRange = rangeOf(converted);
        GraphicsFrameBuilder builder;
        const auto named = heliotis::convertFrame(full, builder, {"Heliotis", "H8", "SN-1234"});
        if (!check(named.frame && named.frame.value().ranges().size() == 1U, "the named frame must publish")) return 1;
        const GraphicsCamera& camera = named.frame.value().ranges().front().descriptor.capture.camera;
        if (!check(camera.vendor == "Heliotis" && camera.model == "H8" && camera.serialNumber == "SN-1234",
                   "the capture information must name the camera")) {
            return 1;
        }
        const GraphicsFrame& convertedFrame = converted.frame.value();
        const auto* chunkId = convertedFrame.ranges().front().descriptor.capture.attributes.find("ChunkFrameID");
        const auto* chunkTime =
            convertedFrame.ranges().front().descriptor.capture.attributes.find("ChunkTimestamp");
        if (!check(converted.frame && convertedRange != nullptr && convertedFrame.ranges().size() == 1U
                       && convertedFrame.images().empty()
                       && convertedFrame.ranges().front().descriptor.id == "range.0:0.0"
                       && convertedFrame.ranges().front().descriptor.displayName == "Range"
                       && convertedFrame.ranges().front().descriptor.groupId == "0:0"
                       && convertedFrame.metadata().frameId == "h8-9"
                       && convertedFrame.metadata().frameIndex == std::uint64_t{42}
                       && convertedFrame.metadata().cohortId.empty()
                       && convertedRange->width == 2 && convertedRange->height == 2
                       && convertedRange->lengthUnit == GraphicsLengthUnit::Micrometer
                       && convertedRange->xyCoordinateMode == RangeFrameXYCoordinateMode::UniformPhysical
                       && std::fabs(convertedRange->xScale - 2.0) < 0.0000001
                       && std::fabs(convertedRange->yScale - 3.0) < 0.0000001
                       && std::fabs(convertedRange->zScale - 0.5) < 0.0000001
                       && std::fabs(convertedRange->xOffset - 100.0) < 0.0000001
                       && std::fabs(convertedRange->yOffset - 200.0) < 0.0000001
                       && std::fabs(convertedRange->zOffset + 10.0) < 0.0000001
                       && convertedRange->sensorType == "Heliotis H8"
                       && convertedRange->frameId == "h8-9" && convertedRange->rangeBits == 64U
                       && convertedRange->intensityBits == 16U && convertedRange->confidenceBits == 32U
                       && convertedRange->rangeField.id == "heliotis.range"
                       && convertedRange->rangeField.displayName == "Range"
                       && convertedRange->rangeField.unitSymbol.empty()
                       && convertedRange->rangeField.domain == MeasurementValueDomain::Calibrated
                       && convertedRange->rangeField.sampleKind == MeasurementSampleKind::GridSample
                       && convertedRange->rangeField.bitsPerSample == 64U
                       && convertedRange->intensityField.id == "heliotis.intensity"
                       && convertedRange->intensityField.displayName == "Intensity"
                       && convertedRange->intensityField.domain == MeasurementValueDomain::Native
                       && convertedRange->confidenceField.id == "heliotis.confidence"
                       && convertedRange->confidenceField.bitsPerSample == 32U
                       && convertedRange->zValues.size() == 4U
                       && convertedRange->intensity.size() == 4U
                       && convertedRange->confidence.size() == 4U
                       && convertedRange->validMask.size() == 4U
                       && convertedRange->intensityValidMask.size() == 4U
                       && convertedRange->confidenceValidMask.empty()
                       && convertedRange->rangeRaw.size() == 0U
                       && convertedRange->intensityRaw.size() == 0U
                       && convertedRange->confidenceRaw.size() == 4U
                       && std::fabs(convertedRange->zValues.at(0) - 1.5F) < 0.0001F
                       && std::isnan(convertedRange->zValues.at(1))
                       && convertedRange->validMask.at(0) == 1U && convertedRange->validMask.at(1) == 0U
                       && convertedRange->validMask.at(2) == 1U && convertedRange->validMask.at(3) == 1U
                       && std::fabs(convertedRange->intensity.at(0) - 5.0F) < 0.0001F
                       && std::isnan(convertedRange->intensity.at(1))
                       && convertedRange->intensityValidMask.at(0) == 1U
                       && convertedRange->intensityValidMask.at(1) == 0U
                       && std::fabs(convertedRange->confidence.at(3) - 4.0F) < 0.0001F
                       && convertedRange->confidenceRaw.at(2) == 3U
                       && convertedFrame.ranges().front().descriptor.capture.time.ticks == 123456789ULL
                       && convertedFrame.ranges().front().descriptor.capture.time.ticksPerSecond
                           == 1000000000ULL
                       && convertedFrame.ranges().front().descriptor.capture.time.clock
                           == GraphicsClock::Device
                       && chunkId != nullptr && chunkId->integer == 42
                       && chunkTime != nullptr && chunkTime->integer == 123456789,
                   "Every converted field and chunk fact must survive.")) {
            return 1;
        }
    }

    {
        heliotis::Frame raw;
        raw.sequence = 10;
        raw.frameId = "h8-10";
        raw.parts = {
            {heliotis::FramePartKind::Range, "Range", "Mono16", 2, 2, 16,
             std::vector<std::uint16_t>{2U, 4U, 6U, 8U}},
            {heliotis::FramePartKind::Intensity, "Intensity", "Mono16", 2, 2, 16,
             std::vector<std::uint16_t>{10U, 20U, 30U, 40U}},
            {heliotis::FramePartKind::Confidence, "Confidence", "Mono16", 2, 2, 16,
             std::vector<std::uint16_t>{1U, 2U, 3U, 4U}},
        };
        raw.parts.at(0).sampleScale = 0.5;
        raw.parts.at(1).sampleScale = 0.5;
        const auto converted = convert(raw);
        const RangeFrame* convertedRange = rangeOf(converted);
        const std::array<std::uint16_t, 4> expectedRange{2U, 4U, 6U, 8U};
        const std::array<std::uint16_t, 4> expectedIntensity{10U, 20U, 30U, 40U};
        const std::array<std::uint16_t, 4> expectedConfidence{1U, 2U, 3U, 4U};
        if (!check(converted.frame && convertedRange != nullptr
                       && converted.frame.value().ranges().size() == 1U
                       && converted.frame.value().images().size() == 1U
                       && convertedRange->xyCoordinateMode == RangeFrameXYCoordinateMode::PixelGrid
                       && convertedRange->rangeRaw.size() == 4U
                       && convertedRange->intensityRaw.size() == 4U
                       && convertedRange->confidenceRaw.size() == 4U
                       && convertedRange->validMask.empty()
                       && convertedRange->intensityValidMask.empty()
                       && convertedRange->confidenceValidMask.empty()
                       && std::equal(expectedRange.begin(), expectedRange.end(),
                                     convertedRange->rangeRaw.cbegin())
                       && std::equal(expectedIntensity.begin(), expectedIntensity.end(),
                                     convertedRange->intensityRaw.cbegin())
                       && std::equal(expectedConfidence.begin(), expectedConfidence.end(),
                                     convertedRange->confidenceRaw.cbegin()),
                   "Integer raw channels must preserve their sensor codes.")) {
            return 1;
        }
    }

    heliotis::Frame input;
    input.sequence = 11;
    input.frameId = "h8-11";
    input.parts = {
        {heliotis::FramePartKind::Range, "Range", "Coord3D_ABC32f", 2, 2, 64,
         std::vector<double>{1.5, 2.5, 3.5, 4.5}},
        {heliotis::FramePartKind::Intensity, "Intensity", "Mono16", 2, 2, 16,
         std::vector<std::uint16_t>{10U, 20U, 30U, 40U}},
    };
    input.scan3dGeometry = heliotis::Scan3dGeometry{"RectifiedC", "um", 2.0, 3.0, 0.5, 100.0, 200.0, -10.0};

    auto shortRange = input;
    std::get<std::vector<double>>(shortRange.parts.front().samples).pop_back();
    const auto shortResult = convert(shortRange);
    const RangeFrame* shortRangeFrame = rangeOf(shortResult);
    if (!check(shortResult.frame && shortResult.frame.value().hasImage()
                   && shortResult.frame.value().hasRangeFrame()
                   && shortResult.frame.value().ranges().front().descriptor.id == "range.0:0.0"
                   && shortRangeFrame != nullptr && shortRangeFrame->zValues.size() == 4U
                   && std::fabs(shortRangeFrame->zValues.at(2) - 3.5F) < 0.0001F
                   && shortRangeFrame->zValues.at(3) == 0.0F,
               "A short typed range must publish at its declared size with a zero-filled tail.")
        // Every delivered sample is finite, so only the missing point can ask for the mask.
        || !check(shortRangeFrame->validMask.size() == 4U && shortRangeFrame->validMask.at(2) == 1U
                      && shortRangeFrame->validMask.at(3) == 0U
                      && shortRangeFrame->intensityValidMask.empty(),
                  "A missing range point must be invalid, and only the short channel needs a mask.")
        || !check(shortResult.anomalies.count == 1U && shortResult.anomalies.overflow == 0U
                      && shortResult.anomalies.entries[0].reason == Reason::TruncatedData
                      && shortResult.anomalies.entries[0].affectedPart == 0U
                      && shortResult.anomalies.entries[0].readableBytes == 24U
                      && shortResult.anomalies.entries[0].requiredBytes == 32U,
                  "Anomaly evidence must compare byte counts for the same part.")) {
        return 1;
    }

    auto auxiliaryFailure = input;
    auxiliaryFailure.parts.push_back({heliotis::FramePartKind::Confidence, "Confidence", "Mono16", 2, 2, 16,
                                      std::vector<std::uint16_t>{1U, 2U, 3U}});
    const auto retained = convert(auxiliaryFailure);
    const RangeFrame* retainedRange = rangeOf(retained);
    if (!check(retained.anomalies.count == 1U
                   && retained.anomalies.entries[0].reason == Reason::TruncatedData
                   && retained.anomalies.entries[0].affectedPart == 2U
                   && retained.anomalies.entries[0].readableBytes == 6U
                   && retained.anomalies.entries[0].requiredBytes == 8U
                   && retained.anomalies.entries[0].partCount == 3U
                   && retained.anomalies.entries[0].width == 2U
                   && retained.anomalies.entries[0].height == 2U
                   && retained.anomalies.entries[0].frameSequence == 11U,
               "Anomaly evidence must carry the fixed part ordinal and frame sequence.")
        || !check(retained.frame && retained.frame.value().ranges().size() == 1U
                      && retained.frame.value().images().size() == 1U && retainedRange != nullptr
                      && retainedRange->confidence.size() == 4U
                      && retainedRange->confidenceRaw.size() == 4U
                      && retainedRange->confidenceRaw.at(2) == 3U
                      && retainedRange->confidenceRaw.at(3) == 0U
                      && retainedRange->confidence.at(3) == 0.0F,
                  "A short auxiliary channel must publish zero-filled with every other part.")
        || !check(retainedRange->confidenceValidMask.size() == 4U
                      && retainedRange->confidenceValidMask.at(2) == 1U
                      && retainedRange->confidenceValidMask.at(3) == 0U
                      && retainedRange->validMask.empty(),
                  "A missing confidence point must be invalid and leave the complete range unmasked.")) {
        return 1;
    }

    heliotis::Frame base;
    base.sequence = 21;
    base.parts = {
        {heliotis::FramePartKind::Range, "Range", "Mono16", 2, 2, 16,
         std::vector<std::uint16_t>{2U, 4U, 6U, 8U}},
        {heliotis::FramePartKind::Intensity, "Intensity", "Mono16", 2, 2, 16,
         std::vector<std::uint16_t>{10U, 20U, 30U, 40U}},
    };

    {
        auto shortImageInput = base;
        std::get<std::vector<std::uint16_t>>(shortImageInput.parts.at(1).samples).resize(3);
        const auto shortImage = convert(shortImageInput);
        const std::array<std::uint8_t, 8> expected{10U, 0U, 20U, 0U, 30U, 0U, 0U, 0U};
        if (!check(shortImage.frame && shortImage.frame.value().images().size() == 1U
                       && shortImage.frame.value().images().front().payload.pixelFormat
                           == GraphicsImagePixelFormat::Mono16
                       && shortImage.frame.value().images().front().payload.stride == 4
                       && std::memcmp(shortImage.frame.value().images().front().payload.data(),
                                      expected.data(), expected.size())
                           == 0,
                   "A short Mono16 image must publish its bytes with a zero-filled tail.")
            || !check(shortImage.anomalies.count == 1U
                          && shortImage.anomalies.entries[0].reason == Reason::TruncatedData
                          && shortImage.anomalies.entries[0].affectedPart == 1U
                          && shortImage.anomalies.entries[0].readableBytes == 6U
                          && shortImage.anomalies.entries[0].requiredBytes == 8U,
                      "A short image part must be counted as TruncatedData.")) {
            return 1;
        }
    }

    {
        auto excessInput = base;
        std::get<std::vector<std::uint16_t>>(excessInput.parts.at(0).samples) =
            std::vector<std::uint16_t>{2U, 4U, 6U, 8U, 99U, 98U};
        const auto excess = convert(excessInput);
        const RangeFrame* excessRange = rangeOf(excess);
        if (!check(excessRange != nullptr && excessRange->width == 2 && excessRange->height == 2
                       && excessRange->zValues.size() == 4U && excessRange->rangeRaw.size() == 4U
                       && excessRange->rangeRaw.at(3) == 8U,
                   "A range with extra samples must publish at its declared shape.")
            || !check(excess.anomalies.count == 1U
                          && excess.anomalies.entries[0].reason == Reason::InvalidLayout
                          && excess.anomalies.entries[0].readableBytes == 12U
                          && excess.anomalies.entries[0].requiredBytes == 8U,
                      "Extra samples must be counted as InvalidLayout.")) {
            return 1;
        }
    }

    {
        auto shortRangeInput = base;
        std::get<std::vector<std::uint16_t>>(shortRangeInput.parts.at(0).samples).resize(2);
        shortRangeInput.parts.at(0).sampleScale = 0.5;
        const auto shortConverted = convert(shortRangeInput);
        const RangeFrame* shortConvertedRange = rangeOf(shortConverted);
        if (!check(shortConvertedRange != nullptr && shortConvertedRange->zValues.size() == 4U
                       && shortConvertedRange->rangeRaw.size() == 4U
                       && std::fabs(shortConvertedRange->zValues.at(1) - 2.0F) < 0.0001F
                       && shortConvertedRange->zValues.at(2) == 0.0F
                       && shortConvertedRange->zValues.at(3) == 0.0F
                       && shortConvertedRange->rangeRaw.at(1) == 4U
                       && shortConvertedRange->rangeRaw.at(2) == 0U
                       && shortConvertedRange->rangeRaw.at(3) == 0U
                       && shortConverted.frame.value().images().size() == 1U,
                   "A short integer range must zero-fill its converted and raw channels.")
            || !check(shortConvertedRange->validMask.size() == 4U
                          && shortConvertedRange->validMask.at(0) == 1U
                          && shortConvertedRange->validMask.at(1) == 1U
                          && shortConvertedRange->validMask.at(2) == 0U
                          && shortConvertedRange->validMask.at(3) == 0U,
                      "The missing tail of an integer range must be invalid.")) {
            return 1;
        }
    }

    {
        auto shortIntensityInput = base;
        std::get<std::vector<std::uint16_t>>(shortIntensityInput.parts.at(1).samples).resize(1);
        const auto shortIntensity = convert(shortIntensityInput);
        const RangeFrame* shortIntensityRange = rangeOf(shortIntensity);
        if (!check(shortIntensityRange != nullptr && shortIntensityRange->intensityValidMask.size() == 4U
                       && shortIntensityRange->intensityValidMask.at(0) == 1U
                       && shortIntensityRange->intensityValidMask.at(1) == 0U
                       && shortIntensityRange->intensityValidMask.at(3) == 0U,
                   "The missing tail of an intensity channel must be invalid.")) {
            return 1;
        }
    }

    {
        auto floatingInput = base;
        floatingInput.parts.at(1).samples = std::vector<double>{1.5, 2.5, 3.5, 4.5};
        floatingInput.parts.push_back({heliotis::FramePartKind::Unknown, "Blob", "Coord3D_ABC32f", 2, 2, 64,
                                       std::vector<double>{5.5, 6.5, 7.5, 8.5}});
        const auto floating = convert(floatingInput);
        std::array<std::uint8_t, 32> expected{};
        const std::array<double, 4> source{5.5, 6.5, 7.5, 8.5};
        std::memcpy(expected.data(), source.data(), expected.size());
        bool counted = false;
        for (std::size_t index = 0; index < floating.anomalies.count; ++index) {
            counted = counted || (floating.anomalies.entries[index].reason == Reason::UnsupportedFormat
                                  && floating.anomalies.entries[index].affectedPart == 2U);
        }
        if (!check(floating.frame && floating.frame.value().images().size() == 1U
                       && floating.frame.value().images().front().payload.pixelFormat
                           == GraphicsImagePixelFormat::Mono8
                       && floating.frame.value().images().front().payload.width == 16
                       && floating.frame.value().images().front().payload.height == 2
                       && std::memcmp(floating.frame.value().images().front().payload.data(),
                                      expected.data(), expected.size())
                           == 0,
                   "A floating part with nowhere else to go must publish as raw Mono8 bytes.")
            || !check(counted, "A format fitted as raw bytes must be counted as UnsupportedFormat.")) {
            return 1;
        }
    }

    {
        heliotis::Frame blobInput;
        blobInput.sequence = 22;
        blobInput.parts = {{heliotis::FramePartKind::Unknown, "Blob", "Mystery", 5, 1, 8,
                            std::vector<std::uint8_t>{1U, 2U, 3U, 4U, 5U}}};
        const auto blob = convert(blobInput);
        const RangeFrame* blobRange = rangeOf(blob);
        blobInput.parts.push_back({heliotis::FramePartKind::Unknown, "Blob2", "Mystery", 5, 1, 8,
                                   std::vector<std::uint8_t>{1U, 2U, 3U, 4U, 5U}});
        const auto blobImage = convert(blobInput);
        const std::array<std::uint8_t, 5> bytes{1U, 2U, 3U, 4U, 5U};
        if (!check(blobRange != nullptr && blobRange->width == 5 && blobRange->height == 1
                       && std::fabs(blobRange->zValues.at(4) - 5.0F) < 0.0001F
                       && blob.anomalies.count == 0U,
                   "A raw-byte part must publish as a raw preview without a deviation.")
            || !check(blobImage.frame && blobImage.frame.value().images().size() == 1U
                          && blobImage.frame.value().images().front().payload.pixelFormat
                              == GraphicsImagePixelFormat::Mono8
                          && std::memcmp(blobImage.frame.value().images().front().payload.data(),
                                         bytes.data(), bytes.size())
                              == 0,
                      "A raw-byte part must publish as a Mono8 image.")) {
            return 1;
        }
    }

    {
        auto mixedInput = base;
        mixedInput.parts.push_back({heliotis::FramePartKind::Confidence, "Confidence", "Mono16", 3, 1, 16,
                                    std::vector<std::uint16_t>{7U, 8U, 9U}});
        const auto mixed = convert(mixedInput);
        if (!check(mixed.frame && mixed.frame.value().ranges().size() == 1U
                       && mixed.frame.value().images().size() == 2U
                       && mixed.frame.value().images().back().descriptor.displayName == "Confidence"
                       && mixed.frame.value().images().back().payload.width == 3,
                   "A part with a mismatching shape must publish beside the range and image.")
            || !check(mixed.anomalies.count == 1U
                          && mixed.anomalies.entries[0].reason == Reason::InvalidLayout
                          && mixed.anomalies.entries[0].affectedPart == 2U
                          && mixed.anomalies.entries[0].partCount == 3U,
                      "A shape mismatch against the range grid must be counted.")) {
            return 1;
        }
    }

    {
        auto absentInput = base;
        absentInput.parts.at(1).samples = std::vector<std::uint16_t>{};
        const auto absent = convert(absentInput);
        if (!check(absent.frame && absent.frame.value().ranges().size() == 1U
                       && absent.frame.value().images().empty() && absent.anomalies.count == 1U
                       && absent.anomalies.entries[0].reason == Reason::MissingData
                       && absent.anomalies.entries[0].affectedPart == 1U,
                   "An empty part must be counted as MissingData without removing the range.")) {
            return 1;
        }
    }

    {
        heliotis::Frame crowded;
        crowded.sequence = 23;
        for (int part = 0; part < 12; ++part) {
            crowded.parts.push_back({heliotis::FramePartKind::Unknown, {}, "Mono16", 2, 2, 16,
                                     std::vector<std::uint16_t>{1U, 2U, 3U}});
        }
        crowded.anomalies.note(Reason::InvalidLayout, heliotis::HeliotisRangeRejection::noPart, 12U, 0U,
                               0U, 12U, 14U);
        const auto many = convert(crowded);
        if (!check(many.frame && many.frame.value().ranges().size() == 1U
                       && many.frame.value().images().size() == 11U
                       && many.anomalies.count == heliotis::HeliotisFrameAnomalies::capacity
                       && many.anomalies.total() == 13U && many.anomalies.overflow == 5U
                       && many.anomalies.overflowByReason[static_cast<std::size_t>(Reason::TruncatedData)]
                           == 5U
                       && many.anomalies.entries[0].reason == Reason::InvalidLayout
                       && many.anomalies.entries[0].frameSequence == 23U,
                   "A frame with more anomalies than the record holds must keep every count.")) {
            return 1;
        }
    }

    {
        heliotis::Frame missing;
        missing.sequence = 12;
        missing.parts = {{heliotis::FramePartKind::Range, "Range", "Mono16", 2, 2, 16,
                          std::vector<std::uint16_t>{}}};
        if (!check(!convert(missing).frame, "A frame without any usable part must not publish.")) return 1;
        if (!check(!convert(heliotis::Frame{}).frame, "An empty frame must not publish.")) return 1;
    }

    if (!check(heliotis::frameFitWarning(Reason::None) == nullptr
                   && heliotis::frameFitWarning(Reason::TruncatedData) != nullptr
                   && heliotis::frameFitWarning(Reason::InvalidLayout) != nullptr
                   && heliotis::frameFitWarning(Reason::MissingData) != nullptr
                   && heliotis::frameFitWarning(Reason::InvalidDimensions) != nullptr
                   && heliotis::frameFitWarning(Reason::UnsupportedFormat) != nullptr
                   && std::string(heliotis::frameFitWarning(Reason::TruncatedData))
                       != std::string(heliotis::frameFitWarning(Reason::InvalidLayout)),
               "Each fitted reason needs its own constant warning text.")) {
        return 1;
    }

    return 0;
}
