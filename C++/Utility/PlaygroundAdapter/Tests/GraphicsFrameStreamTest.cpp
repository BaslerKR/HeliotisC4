#include "HeliotisGraphicsFrameStream.h"
#include "HeliotisC4System.h"
#include "TrackedContextSource.h"

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using heliotis::test::TrackedContextSource;
heliotis::HeliotisC4Device::FrameCallback deviceCallback;
}

// Replace only the device transport; exercise the real adapter stream without hardware.
namespace heliotis {
HeliotisC4Device::HeliotisC4Device(HeliotisC4System* system) : _system(system) {}
HeliotisC4Device::~HeliotisC4Device() = default;
bool HeliotisC4Device::startAcquisition(AcquisitionMode, FrameCallback callback, std::string*)
{
    deviceCallback = std::move(callback);
    return true;
}
bool HeliotisC4Device::isAcquiring() const { return false; }
void HeliotisC4Device::requestStopAcquisition() noexcept {}
void HeliotisC4Device::stopAcquisition() {}
}

int main()
{
    heliotis::HeliotisC4Device device(nullptr);
    int receipts = 0;
    int deliveries = 0;
    int storageFailures = 0;
    bool throwOnReceipt = false;
    bool throwOnDelivery = false;
    bool receiptPrecedesDelivery = true;
    {
        heliotis::HeliotisGraphicsFrameStream stream(&device,
            [&](GraphicsFrame&& frame, unsigned int sourceIndex) {
                receiptPrecedesDelivery = receiptPrecedesDelivery
                    && receipts > deliveries && frame.hasRangeFrame() && sourceIndex == 0U;
                ++deliveries;
                if (throwOnDelivery) throw std::runtime_error("consumer failure");
            },
            [&]() {
                ++receipts;
                if (throwOnReceipt) throw std::runtime_error("receipt failure");
            });
        auto source = std::make_shared<TrackedContextSource>();
        std::vector<GraphicsFrameError> failureReasons;
        stream.setStorageFailureHandler([&](const GraphicsFrameError error) {
            ++storageFailures;
            failureReasons.push_back(error);
        });
        stream.setFrameContextSource(source);
        if (!stream.start(heliotis::HeliotisC4Device::AcquisitionMode::Continuous)) return 1;

        heliotis::Frame frame;
        frame.parts = {{heliotis::FramePartKind::Range, "Range", "Mono16", 1, 1, 16,
                        std::vector<std::uint16_t>{42U}}};
        deviceCallback(heliotis::Frame(frame));
        if (receipts != 1 || deliveries != 1 || !receiptPrecedesDelivery) return 2;
        if (stream.runtimeDiagnostics().delivered != 1 || stream.runtimeDiagnostics().failed != 0) return 7;

        // An unconvertible buffer still acknowledges receipt exactly once.
        deviceCallback(heliotis::Frame{});
        if (receipts != 2 || deliveries != 1) return 3;

        throwOnReceipt = true;
        deviceCallback(heliotis::Frame(frame));
        if (receipts != 3 || deliveries != 2) return 4;
        throwOnReceipt = false;
        throwOnDelivery = true;
        deviceCallback(heliotis::Frame(frame));
        if (receipts != 4 || deliveries != 3) return 5;
        if (stream.runtimeDiagnostics().delivered != 2 || stream.runtimeDiagnostics().failed != 2) return 8;
        throwOnDelivery = false;
        auto oldCallback = deviceCallback;
        source->nextError = GraphicsFrameError::NoReadyCredit;
        const auto reservedBefore = source->reserveCalls.load();
        deviceCallback(heliotis::Frame(frame));
        if (stream.droppedFrames() != 1 || source->reserveCalls != reservedBefore || deliveries != 3) return 11;
        source->nextError = GraphicsFrameError::Disconnected;
        deviceCallback(heliotis::Frame(frame));
        if (!stream.canStart() || stream.droppedFrames() != 1 || deliveries != 3) return 12;
        // A refused class or capacity drops and counts only that frame; the run is not refused
        // and the message is surfaced once per run.
        const auto failedBeforeRefusal = stream.runtimeDiagnostics().failed;
        source->nextError = GraphicsFrameError::ClassRefused;
        deviceCallback(heliotis::Frame(frame));
        source->nextError = GraphicsFrameError::Capacity;
        deviceCallback(heliotis::Frame(frame));
        if (!stream.canStart() || deliveries != 3) return 13;
        if (stream.runtimeDiagnostics().failed != failedBeforeRefusal + 2) return 17;
        // The handler receives the error of the frame that raised it, so a capacity drop is not
        // reported as a refusal.
        if (storageFailures != 1 || failureReasons.size() != 1U
            || failureReasons.front() != GraphicsFrameError::ClassRefused) return 18;
        source->nextError = GraphicsFrameError::None;
        deviceCallback(heliotis::Frame(frame));
        if (deliveries != 4 || stream.runtimeDiagnostics().delivered != 3) return 19;
        auto nextSource = std::make_shared<TrackedContextSource>();
        stream.setFrameContextSource(nextSource);
        if (!stream.start(heliotis::AcquisitionMode::Continuous)) return 14;
        oldCallback(heliotis::Frame(frame));
        if (deliveries != 4) return 15;
        nextSource->onAllocate = [&]() { stream.requestStop(); };
        deviceCallback(heliotis::Frame(frame));
        if (deliveries != 4 || nextSource->liveAllocations != 0 || nextSource->reserveCalls == 0) return 16;
        nextSource->onAllocate = {};
        // Waiting without a frame leaves diagnostics unchanged; starting a new run resets them.
        if (!stream.start(heliotis::AcquisitionMode::Continuous)) return 9;
        if (stream.runtimeDiagnostics().delivered != 0 || stream.runtimeDiagnostics().failed != 0) return 10;
    }
    {
        // Fitted deviations are published and reported, one record per anomaly; a frame with more
        // anomalies than the fixed record holds still reports every count.
        using Reason = heliotis::HeliotisRangeRejection::Reason;
        heliotis::HeliotisC4Device anomalyDevice(nullptr);
        std::vector<heliotis::HeliotisRangeRejection> reported;
        std::vector<GraphicsFrameError> outcomes;
        int anomalyDeliveries = 0;
        heliotis::HeliotisGraphicsFrameStream stream(&anomalyDevice,
            [&](GraphicsFrame&&, unsigned int) { ++anomalyDeliveries; }, {},
            [&](const heliotis::HeliotisRangeRejection& evidence) { reported.push_back(evidence); }, {});
        stream.setStorageOutcomeHandler([&](const GraphicsFrameError error) { outcomes.push_back(error); });
        auto source = std::make_shared<TrackedContextSource>();
        stream.setFrameContextSource(source);
        if (!stream.start(heliotis::AcquisitionMode::Continuous)) return 20;

        heliotis::Frame shortFrame;
        shortFrame.sequence = 5;
        shortFrame.parts = {{heliotis::FramePartKind::Range, "Range", "Mono16", 2, 2, 16,
                             std::vector<std::uint16_t>{1U, 2U, 3U}}};
        shortFrame.anomalies.note(Reason::InvalidLayout, heliotis::HeliotisRangeRejection::noPart,
                                  1U, 0U, 0U, 1U, 2U);
        deviceCallback(heliotis::Frame(shortFrame));
        if (anomalyDeliveries != 1 || reported.size() != 2U || !outcomes.empty()) return 21;
        if (reported[0].reason != Reason::InvalidLayout || reported[0].frameSequence != 5U
            || reported[0].readableBytes != 1U || reported[0].requiredBytes != 2U) return 22;
        if (reported[1].reason != Reason::TruncatedData || reported[1].affectedPart != 0U
            || reported[1].readableBytes != 6U || reported[1].requiredBytes != 8U
            || reported[1].frameSequence != 5U || !reported[1].rangeRetained) return 23;
        if (stream.runtimeDiagnostics().delivered != 1 || stream.runtimeDiagnostics().failed != 0) return 24;

        reported.clear();
        heliotis::Frame crowded;
        crowded.sequence = 6;
        for (int part = 0; part < 12; ++part) {
            crowded.parts.push_back({heliotis::FramePartKind::Unknown, {}, "Mono16", 2, 2, 16,
                                     std::vector<std::uint16_t>{1U, 2U, 3U}});
        }
        deviceCallback(heliotis::Frame(crowded));
        std::size_t truncated = 0;
        for (const auto& evidence : reported) truncated += evidence.reason == Reason::TruncatedData ? 1U : 0U;
        if (anomalyDeliveries != 2 || reported.size() != 12U || truncated != 12U) return 25;

        // Every dropped frame names its storage reason; the run keeps acquiring.
        source->nextError = GraphicsFrameError::ClassNotPrepared;
        deviceCallback(heliotis::Frame(shortFrame));
        if (outcomes.size() != 1U || outcomes.front() != GraphicsFrameError::ClassNotPrepared
            || anomalyDeliveries != 2) return 26;
        source->nextError = GraphicsFrameError::NoReadyCredit;
        deviceCallback(heliotis::Frame(shortFrame));
        if (outcomes.size() != 2U || outcomes.back() != GraphicsFrameError::NoReadyCredit) return 27;
    }
    // A callback retained by a dispatcher must be harmless after stream destruction.
    deviceCallback(heliotis::Frame{});
    if (deliveries != 4) return 6;
    std::cout << "Frame receipt, conversion failure, callback exceptions, and shutdown passed.\n";
}
