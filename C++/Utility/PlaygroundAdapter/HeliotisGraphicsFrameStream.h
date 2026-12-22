#pragma once

/**
 * @file HeliotisGraphicsFrameStream.h
 * @brief Owns Heliotis acquisition callbacks and publishes owned DeviceFrame values.
 */

#include "HeliotisC4.h"
#include "DeviceRuntime/Contract/DeviceFrame.h"
#include "engine/GraphicsFrameAdapter.h"
#include "engine/GraphicsImageWriter.h"

#include <functional>
#include <memory>
#include <string>

class GraphicsFrameContextSource;

namespace heliotis {

class HeliotisC4Device;
struct HeliotisRangeRejection;
struct HeliotisImageRejection;

/** Owns Heliotis SDK frame callback conversion and emits owned DeviceFrame values. */
class HeliotisGraphicsFrameStream final
{
public:
    /** Receives one converted capture with its checked metadata and matching dictionary. */
    using DeviceFrameCallback = std::function<void(DeviceFrame&&, unsigned int sourceIndex)>;
    /** Receives one acquisition-worker notification before any frame conversion. */
    using FrameReceiptCallback = std::function<void()>;
    /**
     * Receives the first failed range rule of a frame whose range was requested, then one record
     * for each deviation that was fitted and published instead of rejected.
     */
    using RejectedRange = std::function<void(const HeliotisRangeRejection&)>;
    /** Receives the first failed integer image writer rule of a requested image. */
    using RejectedImage = std::function<void(const HeliotisImageRejection&)>;
    /** Receives the storage error that dropped a frame, once per run (class refused or capacity). */
    using StorageFailure = std::function<void(GraphicsFrameError)>;
    /** Receives the storage error of every frame the host source did not admit. */
    using StorageOutcome = std::function<void(GraphicsFrameError)>;

    HeliotisGraphicsFrameStream(HeliotisC4Device* device, DeviceFrameCallback callback);
    /** Notifies receipt even when conversion fails; neither callback may destroy the stream. */
    HeliotisGraphicsFrameStream(
        HeliotisC4Device* device,
        DeviceFrameCallback callback,
        FrameReceiptCallback receiptCallback);
    /** Carries neutral assembly evidence to the runtime owner; callbacks may be empty. */
    HeliotisGraphicsFrameStream(
        HeliotisC4Device* device,
        DeviceFrameCallback callback,
        FrameReceiptCallback receiptCallback,
        RejectedRange rejectedRange,
        RejectedImage rejectedImage);
    ~HeliotisGraphicsFrameStream();

    /** Forwards the storage intensity images are written into; callable while acquiring. */
    void setFrameContextSource(std::shared_ptr<GraphicsFrameContextSource> source);
    void setStorageFailureHandler(StorageFailure handler);
    /** Reports why each frame was dropped (class refused, capacity, class not prepared, no credit) to its consumer. */
    void setStorageOutcomeHandler(StorageOutcome handler);
    [[nodiscard]] bool canStart(std::string* errorMessage = nullptr) const;
    [[nodiscard]] std::uint64_t droppedFrames() const noexcept;

    HeliotisGraphicsFrameStream(const HeliotisGraphicsFrameStream&) = delete;
    HeliotisGraphicsFrameStream& operator=(const HeliotisGraphicsFrameStream&) = delete;

    [[nodiscard]] bool start(
        AcquisitionMode mode,
        std::string* errorMessage = nullptr);
    void requestStop() noexcept;
    void stop();
    /** @brief Copies conversion and consumer failures without touching the SDK. */
    [[nodiscard]] RuntimeDiagnostics runtimeDiagnostics() const noexcept;

private:
    class Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace heliotis
