#pragma once

#include "DeviceRuntime/Contract/AbstractSourceController.h"
#include "DeviceRuntime/Contract/DeviceConnectionControl.h"
#include "DeviceRuntime/Contract/DeviceFrameFieldDictionary.h"
#include "DeviceRuntime/Contract/DeviceImageDiagnostics.h"
#include "DeviceRuntime/Contract/DeviceObservationControl.h"
#include "DeviceRuntime/Contract/DeviceParameterControl.h"
#include "DeviceRuntime/Contract/DeviceParameterQuery.h"
#include "DeviceRuntime/Contract/FrameContextClient.h"
#include "HeliotisC4System.h"
#include "Tools/ToolProvider.h"

#include <QFuture>
#include <QString>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace heliotis {
class HeliotisGraphicsFrameStream;
struct HeliotisRangeRejection;
struct HeliotisImageRejection;
}

/**
 * Session-owned lifecycle authority that device tools reuse.
 *
 * @note Every member runs on the controller thread. An operation returns
 *       false when it is not admitted; then it never calls its completion.
 *       An admitted operation calls its completion exactly once on the
 *       controller thread, with an empty message on success.
 */
class HeliotisC4ControlBackend {
public:
    using Completion = std::function<void(const QString& error)>;
    virtual ~HeliotisC4ControlBackend() = default;

    /** Reports GUI-owned SDK work that excludes another lifecycle or feature operation. */
    [[nodiscard]] virtual bool controlBusy() const = 0;
    /** Copies the current discovery snapshot. */
    [[nodiscard]] virtual std::vector<heliotis::DeviceDescriptor> targets() const = 0;
    /** Returns the discovery identity of the open device. */
    [[nodiscard]] virtual std::optional<heliotis::DeviceDescriptor> connectedTarget() const = 0;
    /** Refreshes the discovery snapshot while disconnected. */
    virtual bool discover(Completion completion) = 0;
    /** Opens one exact snapshot entry and refreshes features. */
    virtual bool connectTarget(std::size_t index, Completion completion) = 0;
    /** Stops acquisition when needed and closes the device. */
    virtual bool disconnect(Completion completion) = 0;
    /**
     * Arms acquisition through the same path as the Single and Live controls.
     *
     * @note Live completes when arming finishes. Single completes when the
     *       acquisition that it armed has stopped.
     */
    virtual bool arm(bool continuous, Completion completion) = 0;
    /** Requests a non-blocking stop and completes when acquisition has stopped. */
    virtual bool stop(Completion completion) = 0;
    /**
     * Applies the complete H8 reference profile and runs StageInit.
     *
     * @param completion Receives the terminal result or cancellation error.
     * @param cancelled Optional predicate for a cancellation requested before
     *        the worker enters the device profile; it must remain valid until
     *        completion.
     * @note This is the one path used by the declared `heliotis-c4.init` tool.
     *       The caller confirms physical stage clearance before invoking it.
     */
    virtual bool initialize(Completion completion, std::function<bool()> cancelled = {}) = 0;
    /**
     * Runs motion-only StageInit without applying the reference profile.
     *
     * @note The sole entry of the declared stage-init tool; admission mirrors
     *       the full-profile init so both exclusions stay identical except for
     *       the profile writes initializeMotion never performs.
     */
    virtual bool initializeMotion(Completion completion) = 0;
};

/** Adapts worker-owned Heliotis frames, status, tools and parameters into the host contracts. */
class HeliotisC4SourceController final
    : public AbstractSourceController, public IDeviceConnectionControl, public IDeviceParameterControl,
      public IDeviceParameterQuery, public IDeviceObservationControl, public IFrameContextClient,
      public IDeviceFrameFieldDictionary, public IToolProvider, public IToolExecution {
    Q_OBJECT
    Q_INTERFACES(IDeviceConnectionControl IDeviceParameterControl IDeviceParameterQuery IDeviceObservationControl IFrameContextClient IDeviceFrameFieldDictionary IToolProvider IToolExecution)

public:
    void setFrameContextSource(std::shared_ptr<GraphicsFrameContextSource> source) override;
    DeviceFrameFieldDictionary frameFieldDictionary() const override;
    using TargetsCompletion = IDeviceConnectionControl::TargetsCompletion;
    /** @brief Copies one discovered device list as the typed target catalog. */
    [[nodiscard]] static DeviceConnectionTargets catalogTargets(
        const std::vector<heliotis::DeviceDescriptor>& devices);
    /**
     * @brief Creates the controller with the runtime owner's optional rejection sinks.
     * @note The sinks are borrowed for the controller lifetime and must outlive it;
     *       the worker clears them before runtime shutdown.
     */
    explicit HeliotisC4SourceController(heliotis::HeliotisC4Device* device, QObject* parent = nullptr,
        DeviceRangeRejectionSink rangeRejectionSink = nullptr,
        DeviceImageRejectionSink imageRejectionSink = nullptr);
    ~HeliotisC4SourceController() override;

    /** @brief Copies per-run counters shared with the control panel. */
    std::optional<SourceRuntimeDiagnostics> sourceRuntimeDiagnostics(unsigned sourceIndex) const override;
    /** Arms continuous acquisition through the common controller contract. */
    void start() override;
    /** Arms continuous acquisition and reports whether the SDK accepted it. */
    [[nodiscard]] bool startLive();
    /** Requests non-blocking worker shutdown for interactive UI controls. */
    void requestStop();
    /** Stops and joins acquisition for session teardown. */
    void stop() override;
    [[nodiscard]] bool isGrabbing() const override;
    [[nodiscard]] bool grabOne();
    [[nodiscard]] std::uint64_t droppedFrames() const noexcept;
    void setFrameConsumer(FrameConsumer consumer) override;
    [[nodiscard]] bool supports3D() const override;

    /**
     * Installs the session lifecycle authority used by device tools.
     *
     * @note The session clears it before teardown; pending tool calls then
     *       complete with a failure.
     */
    void setControlBackend(HeliotisC4ControlBackend* backend);
    /** Reports accepted API work that excludes GUI lifecycle and feature operations (controller thread). */
    [[nodiscard]] bool externalBusy() const noexcept;
    /** Reports an accepted API parameter call that holds the SDK feature channel. */
    [[nodiscard]] bool parameterWorkActive() const noexcept { return _parameterBusy.load(); }
    /** Returns the current connection generation, empty while disconnected. */
    [[nodiscard]] QString connectionId() const;

    /** Declares every lifecycle operation while the session lifecycle authority is bound. */
    DeviceConnectionCapabilities connectionCapabilities() const override;
    /** Copies the exact C4Utility interface/device discovery snapshot. */
    DeviceConnectionResult requestConnectionTargets(TargetsCompletion completion) override;
    /** Observes the module-owned connection and delivered-frame count. */
    DeviceConnectionResult requestConnectionState(IDeviceConnectionControl::Completion completion) override;
    /** Refreshes C4Utility discovery while disconnected and idle. */
    DeviceConnectionResult requestDiscover(TargetsCompletion completion) override;
    /** Opens an exact discovered target; the device configuration is preserved and Init stays explicit. */
    DeviceConnectionResult requestConnect(std::string targetId, IDeviceConnectionControl::Completion completion) override;
    /** Stops acquisition when needed and closes the exact connection. */
    DeviceConnectionResult requestDisconnect(std::string connectionId, IDeviceConnectionControl::Completion completion) override;
    /** Arms Single acquisition and completes after it stops with a delivered frame. */
    DeviceConnectionResult requestSingle(std::string connectionId, IDeviceConnectionControl::Completion completion) override;
    /** Arms Live acquisition; completion is arm acknowledgement. */
    DeviceConnectionResult requestLiveStart(std::string connectionId, IDeviceConnectionControl::Completion completion) override;
    /** Stops acquisition and completes after it has stopped. */
    DeviceConnectionResult requestLiveStop(std::string connectionId, IDeviceConnectionControl::Completion completion) override;

    DeviceParameterResult requestParameters(InventoryCompletion completion) override;
    DeviceParameterResult requestReadParameter(DeviceParameterTarget target,
                                               IDeviceParameterControl::Completion completion) override;
    DeviceParameterResult requestWriteParameter(DeviceParameterTarget target, DeviceParameterValue value,
                                                std::optional<std::uint64_t> expectedRevision,
                                                IDeviceParameterControl::Completion completion) override;
    DeviceParameterResult requestExecuteParameter(DeviceParameterTarget target,
                                                  std::optional<std::uint64_t> expectedRevision,
                                                  IDeviceParameterControl::Completion completion) override;
    /** Subscribes to revision-stamped descriptor snapshots and deltas for one connection. */
    DeviceParameterResult requestParameterChanges(std::string connectionId,
        std::string subscriptionId, ChangeListener delivery) override;
    /** Stops one subscription and completes after its queued delivery is discarded. */
    DeviceParameterResult releaseParameterChanges(std::string connectionId,
        std::string subscriptionId, IDeviceParameterControl::Completion completion) override;
    /** Reads one bounded revision-bound page for an exact live connection and optional scope/name. */
    DeviceParameterResult requestParameterPage(DeviceParameterQueryFilter filter,
        std::optional<DeviceParameterQueryContinuation> continuation,
        IDeviceParameterQuery::PageCompletion completion) override;

    /** @brief Copies the last committed compact observation snapshot. */
    std::optional<DeviceObservationSnapshot> observationSnapshot() const override;
    /** @brief Installs the single copied-snapshot listener; empty stops delivery. */
    void subscribeObservations(Listener listener) override;
    /**
     * @brief Refreshes the observation cache with at most one task in flight.
     * @return True when a sample task was admitted for the current connection.
     * @note Coalesces ticks while a sample runs and marks cached data stale
     *       instead of starting SDK work during explicit operations or
     *       acquisition. Safe to call from the session owner thread.
     */
    bool refreshObservationsNow();
    /** @brief Marks cached observations stale without starting SDK work. */
    void markObservationsStale();

    /** Declares the module-init action alongside the host lifecycle tools. */
    QList<ToolDescriptor> toolDescriptors() const override;
    ApiResult<void> requestTool(const QString& name, int version, QJsonObject arguments,
                                IToolProvider::Completion completion) override;
    ApiResult<void> requestToolWithProgress(const QString& callId, const QString& name, int version,
                                            QJsonObject arguments, IToolExecution::Progress progress,
                                            IToolProvider::Completion completion) override;
    ApiResult<void> cancelTool(const QString& callId) override;

    /**
     * Publishes the observed feature tree after a connect, write, stop or refresh.
     *
     * @param features Complete SDK feature snapshot already read off the GUI thread.
     * @note Active subscriptions receive one bounded delta change; a delta that
     *       cannot fit or that overflows the bounded queue becomes an explicit
     *       resync snapshot instead of a silent gap.
     */
    void publishParameterSnapshot(const heliotis::HeliotisC4::FeatureList& features);
    /** Reports whether any parameter change subscription currently exists. */
    [[nodiscard]] bool parameterWatchesActive() const;

signals:
    /** Reports that one continuous SDK frame was received and the next software trigger may be queued. */
    void acquisitionFrameReceived();
    /** Reports worker arm/disarm state and whether FrameStart software control is available. */
    void acquisitionStateChanged(bool acquiring, bool continuous, bool softwareTriggerAvailable);
    /** Reports an acquisition failure that is safe to present to the operator. */
    void acquisitionError(const QString& message);
    /** Reports connection or API admission changes; consumer views refresh on their owning thread. */
    void controlChanged();
    /** Reports an applied API parameter change whose feature view is now stale. */
    void parametersApplied();

private:
    struct ToolCall;
    struct InitToolCall;
    struct StageInitToolCall;
    struct LightToolCall;
    struct ParameterWatch;
    /** Lightweight ordered query inventory identity and observation revision per descriptor. */
    struct InventoryEntry {
        std::string connectionId;
        std::string scope;
        std::string name;
        std::vector<DeviceParameterSelector> selectors;
        std::uint64_t revision = 0;

        bool operator==(const InventoryEntry& other) const
        {
            return connectionId == other.connectionId && scope == other.scope
                && name == other.name && selectors == other.selectors
                && revision == other.revision;
        }
    };
    friend struct HeliotisC4SourceControllerTestAccess;

    /** Applies one controller mode and reports synchronous arm acceptance. */
    [[nodiscard]] bool startAcquisition(heliotis::HeliotisC4Device::AcquisitionMode mode);
    /** Forwards one module-owned DeviceFrame to the session consumer. */
    void handleFrame(DeviceFrame&& frame, unsigned int sourceIndex);
    /** Publishes one observed range rejection with the fixed host enum and numeric fields. */
    void reportRangeRejection(const heliotis::HeliotisRangeRejection& rejection) noexcept;
    /** Publishes one observed integer image rejection with the fixed host enum and numeric fields. */
    void reportImageRejection(const heliotis::HeliotisImageRejection& rejection) noexcept;
    /** Clears per-acquisition counts and arms unthrottled Single reporting. */
    void resetRejectionCounters(bool single) noexcept;
    enum class Lifecycle { Targets, Connection, Discover, Connect, Disconnect, Single, LiveStart, LiveStop };
    /** Copies the connection and acquisition state on the controller thread. */
    [[nodiscard]] DeviceConnectionState connectionState() const;
    /** Applies the shared GUI/API admission rules and starts one lifecycle operation. */
    DeviceConnectionResult admitLifecycle(Lifecycle operation, const std::string& argument, std::shared_ptr<ToolCall> call);
    /** Completes the accepted lifecycle call on the controller thread. */
    void finishTool(const std::shared_ptr<ToolCall>& call, Lifecycle operation, const QString& error,
                    std::uint64_t framesBefore);
    /** Failure text of a Single whose frame was dropped; it names the storage reason. */
    [[nodiscard]] static std::string singleStorageFailure(GraphicsFrameError reason);
    /** Applies the shared GUI/API admission rules for parameter calls. */
    [[nodiscard]] DeviceParameterResult parameterAdmission(bool softwareTrigger);
    /** Runs one exact read, write or command on a module worker. */
    DeviceParameterResult requestParameter(DeviceParameterTarget target,
                                           std::optional<DeviceParameterValue> value,
                                           std::optional<std::uint64_t> expectedRevision, bool mutate,
                                           IDeviceParameterControl::Completion completion);
    /** Converts one feature snapshot entry and assigns its observation revision. */
    [[nodiscard]] std::optional<DeviceParameterDescriptor> observeParameter(
        const heliotis::FeatureDescriptor& feature, const std::string& connection);
    /** Observes one complete feature list and advances the coherent inventory revision on changes. */
    [[nodiscard]] bool observeInventory(const heliotis::HeliotisC4::FeatureList& features,
        const std::string& connection, std::vector<DeviceParameterDescriptor>* descriptors,
        std::uint64_t* revision, bool* revisionExhausted);
    /** Advances the coherent inventory revision without wrapping; the caller holds `_stateMutex`. */
    void advanceInventoryRevisionLocked() noexcept;
    /** Returns the admission code and reason when the module init action is unavailable. */
    [[nodiscard]] std::optional<std::pair<ApiErrorCode, QString>> initUnavailable() const;
    /** Builds the declared init descriptor with its current availability. */
    [[nodiscard]] ToolDescriptor initToolDescriptor() const;
    /** Completes one accepted init call exactly once from the session result. */
    void finishInitTool(const std::shared_ptr<InitToolCall>& call, const QString& error);
    /** Returns the admission code and reason when motion-only stage init is unavailable. */
    [[nodiscard]] std::optional<std::pair<ApiErrorCode, QString>> stageInitUnavailable() const;
    /** Builds the declared stage-init descriptor with its current availability. */
    [[nodiscard]] ToolDescriptor stageInitToolDescriptor() const;
    /** Completes one accepted stage-init call exactly once from the session result. */
    void finishStageInitTool(const std::shared_ptr<StageInitToolCall>& call, const QString& error);
    /** Returns the admission code and reason when the light action is unavailable. */
    [[nodiscard]] std::optional<std::pair<ApiErrorCode, QString>> lightUnavailable() const;
    /** Builds the declared light descriptor with its current availability. */
    [[nodiscard]] ToolDescriptor lightToolDescriptor() const;
    /** Completes one accepted light call exactly once from the readback result. */
    void finishLightTool(const std::shared_ptr<LightToolCall>& call, bool succeeded,
                         bool actualKnown, bool actual, const QString& error);
    /**
     * @brief Samples the device on the scheduler task without touching shared state.
     * @note The scheduler's owner-thread completion consumes the result (success or
     *       failure) behind the generation check; this helper only calls the device.
     */
    bool sampleObservation(const std::string& connection, heliotis::PanelObservation* sample,
                           bool* restoreFailed, std::string* error);
    /** Commits one device sample on the owner thread and notifies the listener. */
    void publishObservation(const heliotis::PanelObservation& sample, bool restoreFailed,
                            const std::string& expectedConnection, std::uint64_t generation);
    /**
     * @brief Applies the light transaction's authoritative readback on the owner thread.
     * @note The patch advances the snapshot sequence and updates only the light
     *       entry; it preserves the full sample's `observedUnixMs` so the host
     *       does not age-stamp every cached row as freshly sampled.
     */
    void publishLightState(bool known, bool on, const std::string& connection);
    /** @brief Advances the observation generation, fencing every in-flight sample. */
    void bumpObservationGeneration() { _observationGeneration.fetch_add(1, std::memory_order_relaxed); }
    /** Clears the copied cache and notifies the listener with the cleared snapshot. */
    void clearObservations();
    /** @brief Admits one stage-init call through the shared confirmation flow. */
    ApiResult<void> requestStageInitTool(const QString& callId, int version, QJsonObject arguments,
                                         IToolExecution::Progress progress,
                                         IToolProvider::Completion completion);
    /** @brief Admits one light call and runs its route transaction off-thread. */
    ApiResult<void> requestLightTool(const QString& callId, int version, QJsonObject arguments,
                                     IToolExecution::Progress progress,
                                     IToolProvider::Completion completion);
    /** @brief Returns the cached light entry when it is fresh and available. */
    [[nodiscard]] std::optional<DeviceObservationEntry> freshLightEntry() const;
    /** Queues one change for a watch and schedules the bounded drain. */
    void enqueueParameterChange(const std::shared_ptr<ParameterWatch>& watch,
                                DeviceParameterChange change, std::string overflowReason);
    /** Schedules one coalesced delivery pass on the controller thread. */
    void scheduleParameterDrain();
    /** Delivers queued changes; the listener may run on this thread only. */
    void drainParameterChanges();
    /** Ends every subscription with one terminal error and drops its queue. */
    void terminateParameterWatches(const QString& message);

    heliotis::HeliotisC4Device* _device = nullptr;
    /** @brief Immutable slot atomically snapshotted per frame so replacement never destroys an entered call. */
    std::shared_ptr<const FrameConsumer> _frameConsumer;
    std::atomic<bool> _isGrabbing{false};
    std::atomic<std::uint64_t> _diagnosticDelivered{0};
    std::atomic<bool> _isContinuous{false};
    std::atomic<bool> _softwareTriggerActive{false};
    std::atomic<std::uint64_t> _statusGeneration{0};
    std::atomic<std::uint64_t> _framesInCurrentAcquisition{0};
    std::atomic<std::uint64_t> _deliveredFrames{0};
    /** First `GraphicsFrameError` of the current run; None while every frame was admitted. */
    std::atomic<std::uint8_t> _storageErrorInRun{0};
    heliotis::HeliotisC4Device::CallbackId _statusCallbackId = 0;
    std::unique_ptr<heliotis::HeliotisGraphicsFrameStream> _graphicsStream;
    /** Borrowed runtime-owner sinks; null when the Host does not expose the capability. */
    const DeviceRangeRejectionSink _rangeRejectionSink;
    const DeviceImageRejectionSink _imageRejectionSink;
    std::array<std::atomic<std::uint64_t>,
        static_cast<std::size_t>(DeviceRangeRejection::StorageRefused) + 1> _rangeRejections{};
    std::array<std::atomic<std::uint64_t>,
        static_cast<std::size_t>(DeviceImageRejection::NoImage) + 1> _imageRejections{};
    /** Single reports every failure; Live reports the first and every 100th per reason. */
    std::atomic<bool> _singleInFlight{false};

    HeliotisC4ControlBackend* _backend = nullptr;
    std::shared_ptr<ToolCall> _toolCall;
    std::shared_ptr<InitToolCall> _initToolCall;
    std::shared_ptr<StageInitToolCall> _stageInitToolCall;
    std::shared_ptr<LightToolCall> _lightToolCall;
    mutable std::mutex _observationMutex;
    std::optional<DeviceObservationSnapshot> _observationCache;
    Listener _observationListener;
    std::uint64_t _observationSequence = 0;
    /** @brief Owner-thread-owned scheduler in-flight flag; only the completion clears it. */
    bool _observationInFlight = false;
    std::atomic<std::uint64_t> _observationGeneration{0};
    std::atomic<bool> _parameterBusy{false};
    QFuture<void> _parameterWork;
    QFuture<void> _observationWork;
    bool _observationRestoreFailedLogged = false;
    mutable std::mutex _stateMutex;
    QString _connectionId;
    std::map<std::string, DeviceParameterDescriptor> _observations;
    std::uint64_t _parameterRevision = 0;
    /** Coherent query inventory keys/revision and connection, guarded by `_stateMutex`. */
    std::vector<InventoryEntry> _inventory;
    std::string _inventoryConnection;
    std::uint64_t _inventoryRevision = 0;
    bool _inventoryRevisionExhausted = false;
    bool _inventoryInitialized = false;
    mutable std::mutex _watchMutex;
    std::map<std::string, std::shared_ptr<ParameterWatch>> _parameterWatches;
    bool _parameterDrainScheduled = false;
};
