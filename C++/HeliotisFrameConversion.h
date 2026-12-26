#pragma once

#include "HeliotisC4.h"

#include <GraphicsEngine/GraphicsFrame.h>

namespace heliotis {

/** The published frame (or its first builder error) plus every fitted deviation. */
struct FrameConversion {
    FrameConversion()
        : frame(GraphicsFrameError::InvalidInput)
    {
    }

    GraphicsResult<GraphicsFrame> frame;
    HeliotisFrameAnomalies anomalies;
};

/**
 * Fits one copied C4 frame into the builder and publishes it.
 *
 * Device data is never rejected for looking wrong: a short part keeps its
 * declared shape with a zero-filled tail that the range masks mark invalid,
 * extra samples are ignored, a part
 * whose shape differs from the range grid publishes as its own image, and an
 * unknown format can produce a derived raw Mono8 preview. The source retains
 * the C4Hdl-returned host bytes and any reported format, not inferred transport
 * bytes. Only a frame without any usable part, or a builder error, produces no
 * frame. All add*() calls happen
 * before samples are touched, so the builder asks for memory exactly once.
 */
[[nodiscard]] FrameConversion convertFrame(const Frame& frame, GraphicsFrameBuilder& builder,
                                           const DeviceIdentity& camera = {});

/** Constant log text for one fitted deviation reason; null for Reason::None. */
[[nodiscard]] const char* frameFitWarning(HeliotisRangeRejection::Reason reason) noexcept;

} // namespace heliotis
