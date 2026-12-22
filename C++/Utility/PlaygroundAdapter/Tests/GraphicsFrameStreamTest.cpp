#include "HeliotisFrameMetadata.h"
#include "HeliotisGraphicsFrameStream.h"
#include "HeliotisC4System.h"
#include "DeviceRuntime/Contract/DeviceFrameMetadata.h"
#include "TrackedContextSource.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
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
            [&](DeviceFrame&& frame, unsigned int sourceIndex) {
                receiptPrecedesDelivery = receiptPrecedesDelivery
                    && receipts > deliveries && frame.payload.hasRangeFrame() && sourceIndex == 0U;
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
        // Each delivered capture carries its own checked metadata, matching dictionary and
        // multipart payload. Absent native facts stay omitted; valid zero values are retained.
        heliotis::HeliotisC4Device metadataDevice(nullptr);
        std::vector<DeviceFrame> deliveredFrames;
        std::vector<unsigned int> deliveredSources;
        heliotis::HeliotisGraphicsFrameStream stream(&metadataDevice,
            [&](DeviceFrame&& frame, unsigned int sourceIndex) {
                deliveredSources.push_back(sourceIndex);
                deliveredFrames.push_back(std::move(frame));
            });
        auto source = std::make_shared<TrackedContextSource>();
        stream.setFrameContextSource(source);
        if (!stream.start(heliotis::HeliotisC4Device::AcquisitionMode::Continuous)) return 30;

        const auto& dictionary = heliotis::heliotisFrameFieldDictionary();
        std::string dictionaryError;
        const auto* frameIdField = dictionary.find("capture.frameId");
        const auto* timestampField = dictionary.find("capture.timestampTicks");
        const auto* sequenceField = dictionary.find("heliotis.acquisitionSequence");
        if (!deviceFrameFieldDictionaryValid(dictionary, &dictionaryError)
            || dictionary.revision() != heliotis::heliotisFrameFieldDictionaryRevision
            || dictionary.packageId() != heliotis::heliotisFrameFieldPackageId
            || !deviceFrameFieldDictionaryPackageMatches(dictionary, "heliotis-c4")
            || deviceFrameFieldDictionaryPackageMatches(dictionary, "another-package")
            || !frameIdField || frameIdField->id != deviceFrameFieldCaptureFrameId
            || frameIdField->type != DeviceFrameFieldType::UInt64 || !frameIdField->unit.empty()
            || !timestampField || timestampField->id != deviceFrameFieldCaptureTimestampTicks
            || timestampField->type != DeviceFrameFieldType::UInt64 || timestampField->unit != "tick"
            || !sequenceField
            || sequenceField->id != heliotis::heliotisFrameFieldAcquisitionSequence
            || sequenceField->type != DeviceFrameFieldType::UInt64 || !sequenceField->unit.empty()) {
            return 31;
        }
        const auto verifyMetadata = [](const DeviceFrame& frame, const bool hasFrameId,
                                       const std::uint64_t frameId, const bool hasTimestamp,
                                       const std::uint64_t timestamp, const std::uint64_t sequence) {
            if (frame.frameSeq != sequence
                || frame.frameFieldDictionary.revision()
                    != heliotis::heliotisFrameFieldDictionaryRevision
                || !frame.frameFieldDictionary.same(heliotis::heliotisFrameFieldDictionary())) {
                return false;
            }
            DeviceFrameMetadataReader reader;
            std::string error;
            if (!DeviceFrameMetadataReader::open(
                    frame.metadata, frame.frameFieldDictionary, &reader, &error)) {
                return false;
            }
            std::uint64_t value = 0;
            if (reader.contains(deviceFrameFieldCaptureFrameId) != hasFrameId) return false;
            if (hasFrameId && (!reader.readUInt64(deviceFrameFieldCaptureFrameId, &value)
                    || value != frameId)) return false;
            if (reader.contains(deviceFrameFieldCaptureTimestampTicks) != hasTimestamp) return false;
            if (hasTimestamp && (!reader.readUInt64(
                        deviceFrameFieldCaptureTimestampTicks, &value) || value != timestamp)) {
                return false;
            }
            if (!reader.contains(heliotis::heliotisFrameFieldAcquisitionSequence)
                || !reader.readUInt64(heliotis::heliotisFrameFieldAcquisitionSequence, &value)
                || value != sequence) {
                return false;
            }
            return reader.fieldCount() == 1U + (hasFrameId ? 1U : 0U)
                + (hasTimestamp ? 1U : 0U);
        };

        heliotis::Frame zeroFacts;
        zeroFacts.sequence = 17;
        zeroFacts.frameId = "0";
        zeroFacts.nativeFrameId = 0U;
        zeroFacts.timestampNs = 0U;
        zeroFacts.parts = {
            {heliotis::FramePartKind::Range, "Range", "Coord3D_ABC32f", 2, 2, 64,
             std::vector<double>{1.0, 2.0, 3.0, 4.0}},
            {heliotis::FramePartKind::Intensity, "Intensity", "Mono16", 2, 2, 16,
             std::vector<std::uint16_t>{10U, 20U, 30U, 40U}},
        };
        deviceCallback(heliotis::Frame(zeroFacts));
        if (deliveredFrames.size() != 1U || deliveredSources != std::vector<unsigned int>{0U}
            || !verifyMetadata(deliveredFrames.back(), true, 0U, true, 0U, 17U)
            || deliveredFrames.back().payload.metadata().frameIndex != 17U
            || deliveredFrames.back().payload.metadata().frameId != "0") {
            return 32;
        }
        const auto* zeroRange = deliveredFrames.back().payload.firstRange();
        if (!zeroRange || zeroRange->payload.zValues.size() != 4U
            || zeroRange->payload.zValues.front() != 1.0F
            || deliveredFrames.back().payload.images().size() != 1U) {
            return 33;
        }

        heliotis::Frame absentFacts;
        absentFacts.sequence = 0;
        absentFacts.parts = {
            {heliotis::FramePartKind::Range, "Range", "Coord3D_ABC32f", 1, 1, 64,
             std::vector<double>{9.0}},
        };
        deviceCallback(heliotis::Frame(absentFacts));
        if (deliveredFrames.size() != 2U || deliveredSources.back() != 0U
            || !verifyMetadata(deliveredFrames.back(), false, 0U, false, 0U, 0U)
            || deliveredFrames.back().payload.metadata().frameIndex != 0U
            || !deliveredFrames.back().payload.metadata().frameId.empty()) {
            return 34;
        }
        const auto* absentRange = deliveredFrames.back().payload.firstRange();
        if (!absentRange || absentRange->payload.zValues.size() != 1U
            || absentRange->payload.zValues.front() != 9.0F) {
            return 35;
        }

        heliotis::Frame presentFacts;
        presentFacts.sequence = 18;
        presentFacts.frameId = "42";
        presentFacts.nativeFrameId = 42U;
        presentFacts.timestampNs = 123456789U;
        presentFacts.parts = {
            {heliotis::FramePartKind::Range, "Range", "Coord3D_ABC32f", 1, 1, 64,
             std::vector<double>{5.0}},
        };
        deviceCallback(heliotis::Frame(presentFacts));
        if (deliveredFrames.size() != 3U || deliveredSources.back() != 0U
            || !verifyMetadata(deliveredFrames.back(), true, 42U, true, 123456789U, 18U)
            || deliveredFrames.back().payload.metadata().frameIndex != 18U
            || deliveredFrames.back().payload.metadata().frameId != "42") {
            return 36;
        }
        const auto* presentRange = deliveredFrames.back().payload.firstRange();
        if (!presentRange || presentRange->payload.zValues.size() != 1U
            || presentRange->payload.zValues.front() != 5.0F) {
            return 37;
        }

        heliotis::Frame textualFacts;
        textualFacts.sequence = 19;
        textualFacts.frameId = "23";
        textualFacts.parts = {
            {heliotis::FramePartKind::Range, "Range", "Coord3D_ABC32f", 1, 1, 64,
             std::vector<double>{6.0}},
        };
        deviceCallback(heliotis::Frame(textualFacts));
        if (deliveredFrames.size() != 4U || deliveredSources.back() != 0U
            || !verifyMetadata(deliveredFrames.back(), true, 23U, false, 0U, 19U)) {
            return 38;
        }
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
            [&](DeviceFrame&&, unsigned int) { ++anomalyDeliveries; }, {},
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
