#pragma once

#include "HeliotisC4.h"

#include "DeviceRuntime/Contract/DeviceFrameMetadata.h"

#include <cstdint>
#include <string>

namespace heliotis {

/** @brief Revision of the package-scoped Heliotis C4 frame field dictionary. */
inline constexpr std::uint32_t heliotisFrameFieldDictionaryRevision = 2U;
/** @brief Package id scoping the Heliotis C4 vendor frame fields. */
inline constexpr char heliotisFrameFieldPackageId[] = "heliotis-c4";
/** @brief Vendor field carrying the module's per-capture acquisition sequence. */
inline constexpr std::uint16_t heliotisFrameFieldAcquisitionSequence = deviceFrameFieldVendorIdFirst;
inline constexpr char heliotisFrameFieldAcquisitionSequenceName[] = "heliotis.acquisitionSequence";

/**
 * @brief Returns the immutable revision-2 Heliotis C4 frame field dictionary.
 *
 * Standard fields cover the native C4Utility ChunkFrameID and ChunkTimestamp
 * (recorded as capture.timestampTicks with one tick per nanosecond). The
 * package-scoped vendor field records the acquisition sequence assigned to the
 * received multipart capture.
 */
const DeviceFrameFieldDictionary& heliotisFrameFieldDictionary();

/**
 * @brief Builds checked immutable capture metadata for one multipart frame.
 *
 * Missing native facts are omitted and valid zero values are retained. The
 * acquisition sequence is always recorded, including zero. The output is
 * unchanged on failure.
 */
bool buildHeliotisFrameMetadata(
    const Frame& frame,
    DeviceFrameMetadata* metadata,
    std::string* error = nullptr);

} // namespace heliotis
