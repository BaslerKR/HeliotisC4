#include "HeliotisC4SourceController.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QThread>

#include "Tools/ToolProvider.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace fake {
bool opened = false;
bool acquiring = false;
heliotis::HeliotisC4::FeatureList features;
std::vector<std::pair<std::string, std::string>> writes;
std::vector<std::string> commands;
std::atomic<int> triggers{0};
std::atomic<int> initializations{0};
std::atomic<bool> initSucceeds{true};
std::atomic<int> readFeaturesDelayMs{0};
std::atomic<bool> initCancelled{false};
std::atomic<int> motionInitializations{0};
std::atomic<bool> motionSucceeds{true};
std::atomic<int> panelReads{0};
std::atomic<int> panelDelayMs{0};
bool panelFails = false;
heliotis::PanelObservation panelObservation;
std::atomic<int> lightWrites{0};
bool lightState = false;
enum class LightMode { None, Unknown, Mismatch, WriteFail };
LightMode lightMode = LightMode::None;
std::map<std::string, heliotis::PanelFeatureInfo> panelFeatureInfoMap; // filled in main()
heliotis::HeliotisC4Device::StatusCallback status;
heliotis::HeliotisC4Device::FrameCallback frame;
} // namespace fake

// Replace only the SDK-owned device facade; exercise the real controller contracts.
namespace heliotis {
HeliotisC4Device::HeliotisC4Device(HeliotisC4System* system) : _system(system) {}
HeliotisC4Device::~HeliotisC4Device() = default;
bool HeliotisC4Device::isOpened() const { return fake::opened; }
bool HeliotisC4Device::isAcquiring() const { return fake::acquiring; }
HeliotisC4::FeatureList HeliotisC4Device::readFeatures(std::string* errorMessage) const
{
    if (const int delay = fake::readFeaturesDelayMs.load(); delay > 0)
        QThread::msleep(static_cast<unsigned long>(delay));
    if (fake::acquiring) {
        if (errorMessage) *errorMessage = "armed";
        return {};
    }
    return fake::features;
}
bool HeliotisC4Device::writeFeature(const std::string& name, const std::string& value, std::string*)
{
    fake::writes.emplace_back(name, value);
    for (auto& feature : fake::features) {
        if (feature.displayName == name) feature.valueText = value;
    }
    return true;
}
bool HeliotisC4Device::executeCommand(const std::string& name, std::string*)
{
    fake::commands.push_back(name);
    return true;
}
bool HeliotisC4Device::triggerSoftware(std::string*)
{
    ++fake::triggers;
    return true;
}
bool HeliotisC4Device::configureH8SurfaceExample(std::string* errorMessage,
    const std::function<bool()>& externallyCancelled)
{
    if (externallyCancelled && externallyCancelled()) {
        if (errorMessage) *errorMessage = "H8 reference-profile initialization was cancelled before it started.";
        return false;
    }
    ++fake::initializations;
    fake::initCancelled.store(false);
    for (int step = 0; step < 500 && !fake::initCancelled.load()
        && !(externallyCancelled && externallyCancelled()); ++step) QThread::msleep(1);
    if (fake::initCancelled.load() || (externallyCancelled && externallyCancelled())) {
        if (errorMessage) *errorMessage = "H8 reference-profile initialization was cancelled during the fixture run.";
        return false;
    }
    if (!fake::initSucceeds.load()) {
        if (errorMessage) *errorMessage = "The fixture H8 reference profile failed.";
        return false;
    }
    return true;
}
void HeliotisC4Device::requestCancelInitialization() noexcept { fake::initCancelled.store(true); }
bool HeliotisC4Device::initializeMotion(std::string* errorMessage)
{
    ++fake::motionInitializations;
    if (!fake::motionSucceeds.load()) {
        if (errorMessage) *errorMessage = "The fixture motion initialization failed.";
        return false;
    }
    return true;
}
bool HeliotisC4Device::readPanelObservation(PanelObservation* output, std::string* errorMessage) const
{
    const int delay = fake::panelDelayMs.load();
    if (delay > 0) QThread::msleep(static_cast<unsigned long>(delay));
    ++fake::panelReads;
    if (fake::panelFails) {
        if (errorMessage) *errorMessage = "Panel observation is suspended in the fixture.";
        return false;
    }
    if (output) {
        *output = fake::panelObservation;
        for (auto& entry : output->entries) {
            if (entry.id == "light") entry.value = fake::lightState;
        }
    }
    return true;
}
std::optional<PanelFeatureInfo> HeliotisC4Device::panelFeatureInfo(const std::string& name) const
{
    const auto found = fake::panelFeatureInfoMap.find(name);
    if (found == fake::panelFeatureInfoMap.end()) return std::nullopt;
    return found->second;
}
void HeliotisC4Device::invalidatePanelMetadata() const {}
bool HeliotisC4Device::setPanelLightOutput(const bool desired, bool* actual, bool* actualKnown,
                                           std::string* errorMessage, bool* selectorRestored) const
{
    ++fake::lightWrites;
    if (selectorRestored) *selectorRestored = true;
    if (fake::lightMode == fake::LightMode::Unknown) {
        if (actualKnown) *actualKnown = false;
        if (errorMessage) *errorMessage = "UserOutputValue could not be read in the fixture.";
        return false;
    }
    const bool readback = fake::lightMode == fake::LightMode::Mismatch ? !desired : desired;
    if (actual) *actual = readback;
    if (actualKnown) *actualKnown = true;
    if (fake::lightMode == fake::LightMode::Mismatch) {
        if (errorMessage) *errorMessage = "The fixture light readback mismatched.";
        return false;
    }
    if (fake::lightMode == fake::LightMode::WriteFail) {
        if (errorMessage) *errorMessage = "The fixture light write failed.";
        return false;
    }
    fake::lightState = desired;
    return true;
}
bool HeliotisC4Device::isSoftwareTriggeredAcquisition() const { return fake::acquiring; }
bool HeliotisC4Device::isSoftwareTriggerAvailable() const { return true; }
bool HeliotisC4Device::startAcquisition(AcquisitionMode, FrameCallback callback, std::string*) {
    fake::frame = std::move(callback);
    fake::acquiring = true;
    if (fake::status) fake::status(Status::Acquisition, true);
    return true;
}
void HeliotisC4Device::requestStopAcquisition() noexcept {}
void HeliotisC4Device::stopAcquisition() {}
bool HeliotisC4Device::requiresReconnect() const { return false; }
std::string HeliotisC4Device::lastAcquisitionError() const { return {}; }
HeliotisC4Device::CallbackId HeliotisC4Device::registerStatusCallback(StatusCallback callback)
{
    fake::status = std::move(callback);
    return 1;
}
bool HeliotisC4Device::deregisterStatusCallback(CallbackId)
{
    fake::status = {};
    return true;
}
} // namespace heliotis

/** Test-only access to the inventory revision boundary; not part of the production contract. */
struct HeliotisC4SourceControllerTestAccess {
    static void setInventoryRevision(HeliotisC4SourceController& controller,
        const std::uint64_t revision, const bool exhausted)
    {
        std::lock_guard<std::mutex> lock(controller._stateMutex);
        controller._inventoryRevision = revision;
        controller._inventoryRevisionExhausted = exhausted;
    }

    static std::uint64_t inventoryRevision(HeliotisC4SourceController& controller)
    {
        std::lock_guard<std::mutex> lock(controller._stateMutex);
        return controller._inventoryRevision;
    }
};

namespace {

std::vector<DeviceRangeRejectionObservation> observedRanges;

void rememberRange(const DeviceRangeRejectionObservation& observation) noexcept
{
    observedRanges.push_back(observation);
}

/** Host source that refuses every frame with one fixed storage error. */
class RefusingContextSource final : public GraphicsFrameContextSource
{
public:
    explicit RefusingContextSource(const GraphicsFrameError error) : _error(error) {}
    GraphicsResult<GraphicsFrameContext> beginFrame(std::size_t) noexcept override { return _error; }

private:
    GraphicsFrameError _error;
};

int failures = 0;

void require(const bool condition, const char* message)
{
    if (condition) return;
    ++failures;
    std::cerr << "FAILED: " << message << '\n';
}

/** Spins the controller thread until an asynchronous completion arrives. */
bool waitFor(const std::function<bool()>& condition)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    QCoreApplication::processEvents();
    return condition();
}

struct LifetimeSentinel {
    explicit LifetimeSentinel(std::atomic<int>* ended) noexcept : ended(ended) {}
    ~LifetimeSentinel() { ended->fetch_add(1, std::memory_order_relaxed); }
    std::atomic<int>* ended;
};

bool waitUntil(const std::function<bool()>& ready, const std::chrono::milliseconds limit)
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

/**
 * @brief Runs consumer lifetime probes through external references.
 * @note After a reentrant clear or an overlapping replacement, the baseline destroys the
 *       closure while it is still executing. The helper only accesses its own external state
 *       after that point, so the probe never reads a destroyed capture.
 */
class CallbackLifetimeProbe {
public:
    enum class OldAction { ClearReentrantly, BlockUntilReleased };

    void oldConsumer()
    {
        oldCalls.fetch_add(1, std::memory_order_relaxed);
        if (oldAction == OldAction::ClearReentrantly) {
            if (controller) controller->setFrameConsumer({});
            aliveAfterReentrantClear.store(!oldSentinel.expired(), std::memory_order_release);
            return;
        }
        std::unique_lock<std::mutex> lock(mutex);
        entered = true;
        condition.notify_all();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        if (!condition.wait_until(lock, deadline, [this] { return released; })) timedOut = true;
    }

    void newConsumer(const unsigned sourceIndex)
    {
        lastSourceIndex.store(sourceIndex, std::memory_order_relaxed);
        newCalls.fetch_add(1, std::memory_order_relaxed);
    }

    bool waitEntered(const std::chrono::milliseconds limit)
    {
        std::unique_lock<std::mutex> lock(mutex);
        return condition.wait_for(lock, limit, [this] { return entered; });
    }

    void release()
    {
        std::lock_guard<std::mutex> lock(mutex);
        released = true;
        condition.notify_all();
    }

    OldAction oldAction = OldAction::ClearReentrantly;
    HeliotisC4SourceController* controller = nullptr;
    std::weak_ptr<LifetimeSentinel> oldSentinel;
    std::atomic<int> oldLifetimeEnds{0};
    std::atomic<int> oldCalls{0};
    std::atomic<int> newCalls{0};
    std::atomic<unsigned> lastSourceIndex{0U};
    std::atomic<bool> aliveAfterReentrantClear{false};
    std::mutex mutex;
    std::condition_variable condition;
    bool entered = false;
    bool released = false;
    bool timedOut = false;
};

class FakeBackend final : public HeliotisC4ControlBackend {
public:
    bool controlBusy() const override { return busy; }
    std::vector<heliotis::DeviceDescriptor> targets() const override { return devices; }
    std::optional<heliotis::DeviceDescriptor> connectedTarget() const override { return connected; }
    bool discover(Completion completion) override { return store("discover", std::move(completion)); }
    bool connectTarget(const std::size_t index, Completion completion) override
    {
        connectIndex = index;
        return store("connect", std::move(completion));
    }
    bool disconnect(Completion completion) override
    {
        ++disconnectAttempts;
        return store("disconnect", std::move(completion));
    }
    bool arm(const bool continuous, Completion completion) override
    {
        return store(continuous ? "live" : "single", std::move(completion));
    }
    bool stop(Completion completion) override { return store("stop", std::move(completion)); }
    bool initialize(Completion completion, std::function<bool()> cancelled) override
    {
        ++initializations;
        cancelledPredicate = std::move(cancelled);
        return store("initialize", std::move(completion));
    }
    bool initializeMotion(Completion completion) override
    {
        ++motionInitializations;
        return store("stage-init-motion", std::move(completion));
    }

    bool store(const char* name, Completion completion)
    {
        last = name;
        pending = std::move(completion);
        return admit;
    }

    bool busy = false;
    bool admit = true;
    int initializations = 0;
    int motionInitializations = 0;
    int disconnectAttempts = 0;
    std::function<bool()> cancelledPredicate;
    std::vector<heliotis::DeviceDescriptor> devices;
    std::optional<heliotis::DeviceDescriptor> connected;
    std::size_t connectIndex = 0;
    std::string last;
    Completion pending;
};

heliotis::FeatureDescriptor feature(const char* name, const heliotis::FeatureType type, const char* value,
                                    const heliotis::FeatureAccess access = heliotis::FeatureAccess::ReadWrite)
{
    heliotis::FeatureDescriptor result;
    result.categoryPath = "Category";
    result.displayName = name;
    result.valueText = value;
    result.type = type;
    result.access = access;
    return result;
}

std::optional<DeviceParameterDescriptor> findParameter(const std::vector<DeviceParameterDescriptor>& parameters,
                                                       const std::string& name)
{
    for (const auto& parameter : parameters) {
        if (parameter.target.name == name) return parameter;
    }
    return std::nullopt;
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    using Error = DeviceParameterError;

    auto exposure = feature("ExposureTime", heliotis::FeatureType::Integer, "4");
    exposure.integerMinimum = 1;
    exposure.integerMaximum = 10;
    exposure.integerIncrement = 1;
    auto gain = feature("Gain", heliotis::FeatureType::Float, "1.5");
    gain.floatMinimum = 0.0;
    gain.floatMaximum = 4.0;
    auto mode = feature("TriggerMode", heliotis::FeatureType::Enumeration, "Off");
    mode.enumEntries = {"Off", "On"};
    fake::features = {exposure, gain, mode,
        feature("ReverseX", heliotis::FeatureType::Boolean, "0"),
        feature("DeviceUserID", heliotis::FeatureType::String, "h8"),
        feature("StageInit", heliotis::FeatureType::Command, "Execute"),
        feature("TriggerSoftware", heliotis::FeatureType::Command, "Execute"),
        feature("Opaque", heliotis::FeatureType::Unknown, "")};

    {
        heliotis::PanelFeatureInfo stageInit;
        stageInit.type = heliotis::FeatureType::Command;
        stageInit.access = heliotis::FeatureAccess::ReadWrite;
        heliotis::PanelFeatureInfo stageInitialized;
        stageInitialized.type = heliotis::FeatureType::Integer;
        stageInitialized.access = heliotis::FeatureAccess::ReadOnly;
        fake::panelFeatureInfoMap = {{"StageInit", stageInit}, {"StageInitialized", stageInitialized}};
    }

    heliotis::HeliotisC4Device device(nullptr);
    {
        HeliotisC4SourceController controller(&device);
        auto* lifecycle = qobject_cast<IDeviceConnectionControl*>(&controller);
        auto* parameters = qobject_cast<IDeviceParameterControl*>(&controller);
        auto* query = qobject_cast<IDeviceParameterQuery*>(&controller);
        auto* moduleTools = qobject_cast<IToolProvider*>(&controller);
        auto* execution = qobject_cast<IToolExecution*>(&controller);
        require(lifecycle && parameters && query,
                "The controller must declare its connection, parameter and query interfaces.");
        require(moduleTools && execution, "The controller must declare its module tools and execution contract.");
        const auto tools = moduleTools->toolDescriptors();
        require(tools.size() == 3 && tools.front().name == "heliotis-c4.init"
                    && tools.front().effect == ToolEffect::Device
                    && tools.front().egress == ToolEgress::Metadata
                    && tools.front().presentation.actionId == "heliotis-c4.init"
                    && tools.front().presentation.iconId == "setting"
                    && tools.front().presentation.group == "device"
                    && tools.front().cancellable
                    && tools.front().inputSchema.value("properties").toObject().contains("confirmed"),
                "The module must declare heliotis-c4.init as a cancellable device action with a confirm prompt.");
        const auto stageTool = std::find_if(tools.cbegin(), tools.cend(), [](const ToolDescriptor& tool) {
            return tool.name == "heliotis-c4.stage-init";
        });
        const auto lightToolFound = std::find_if(tools.cbegin(), tools.cend(), [](const ToolDescriptor& tool) {
            return tool.name == "heliotis-c4.light";
        });
        require(stageTool != tools.cend() && !stageTool->cancellable
                    && stageTool->presentation.actionId == "stage-init"
                    && stageTool->presentation.iconId == "stage-init"
                    && stageTool->presentation.group == "toolbar"
                    && !stageTool->presentation.panelOmitted
                    && stageTool->inputSchema.value("properties").toObject().contains("confirmed"),
                "Stage Init must be a distinct non-cancellable toolbar action with a confirm prompt.");
        require(lightToolFound != tools.cend() && !lightToolFound->cancellable
                    && lightToolFound->presentation.actionId == "light"
                    && lightToolFound->presentation.iconId == "light"
                    && lightToolFound->presentation.group == "toolbar"
                    && lightToolFound->inputSchema.value("required").toArray().contains(QJsonValue(QStringLiteral("on"))),
                "Light must be a toolbar switch action keyed by its action id.");

        const auto unbound = controller.connectionCapabilities();
        require(!unbound.connect.available && !unbound.connect.reason.empty(),
                "Lifecycle operations without a session must be declared unavailable.");
        FakeBackend backend;
        backend.devices = {{0, 0, "H8 Interface", "H8-0001"}, {0, 1, "H8 Interface", "H8-0002"}};
        controller.setControlBackend(&backend);
        const auto bound = controller.connectionCapabilities();
        require(bound.targets.available && bound.connect.available && bound.single.available && bound.live.available,
                "A bound session must enable every lifecycle operation.");

        using Lifecycle = DeviceConnectionError;
        std::optional<DeviceConnectionResult> toolResult;
        std::optional<DeviceConnectionTargets> targetsResult;
        const auto onState = [&toolResult](DeviceConnectionResult result) { toolResult = std::move(result); };
        const auto onTargets = [&targetsResult](DeviceConnectionTargets result) { targetsResult = std::move(result); };
        const auto tool = [&](const std::string& name, const std::string& argument = {}) {
            toolResult.reset();
            targetsResult.reset();
            if (name == "targets") return lifecycle->requestConnectionTargets(onTargets);
            if (name == "discover") return lifecycle->requestDiscover(onTargets);
            if (name == "connect") return lifecycle->requestConnect(argument, onState);
            if (name == "disconnect") return lifecycle->requestDisconnect(argument, onState);
            if (name == "single") return lifecycle->requestSingle(argument, onState);
            if (name == "live-start") return lifecycle->requestLiveStart(argument, onState);
            if (name == "live-stop") return lifecycle->requestLiveStop(argument, onState);
            return lifecycle->requestConnectionState(onState);
        };

        // Discovery snapshot and exact target admission.
        require(tool("targets").error == Lifecycle::None && targetsResult && targetsResult->result.error == Lifecycle::None
                    && targetsResult->targets.size() == 2 && targetsResult->targets[1].displayName == "H8-0002",
                "Targets must copy the discovery snapshot.");
        const std::string secondTarget = targetsResult->targets[1].targetId;
        require(tool("connect", "missing").error == Lifecycle::NotFound,
                "An unknown target must be refused before any session work.");
        require(tool("single", "x").error == Lifecycle::Disconnected,
                "Acquisition requires a connection.");

        require(tool("connect", secondTarget).error == Lifecycle::None && backend.last == "connect"
                    && backend.connectIndex == 1 && !toolResult,
                "Connect must route the exact target through the session.");
        require(controller.externalBusy(), "A pending lifecycle call must hold external admission.");
        require(tool("discover").error == Lifecycle::Busy, "Lifecycle calls are serialized.");
        fake::opened = true;
        fake::status(heliotis::HeliotisC4Device::Status::Connection, true);
        backend.connected = backend.devices[1];
        backend.pending({});
        require(toolResult && toolResult->error == Lifecycle::None && toolResult->state
                    && toolResult->state->connected && toolResult->state->targetId == secondTarget,
                "Connect must complete with the new connection state.");
        QString connection = controller.connectionId();
        require(!connection.isEmpty() && !controller.externalBusy(), "A connection must mint a generation.");
        require(toolResult->state->connectionId == connection.toStdString(), "The state must carry the connection id.");
        require(tool("single", "stale").error == Lifecycle::Conflict,
                "A stale connection id must conflict.");

        require(tool("single", connection.toStdString()).error == Lifecycle::Unavailable,
                "Connected Single without a context source must be refused.");
        require(tool("live-start", connection.toStdString()).error == Lifecycle::Unavailable,
                "Connected Live without a context source must be refused.");
        controller.setFrameContextSource(std::make_shared<GraphicsLocalFrameContextSource>());

        // Optional scoped parameter queries: exact connection/scope/name, stable bounded pages,
        // coherent inventory revision invalidation and no fallback to full-inventory queries.
        const std::string queryGeneration = connection.toStdString();
        const auto queryPage = [&](DeviceParameterQueryFilter filter,
                                   std::optional<DeviceParameterQueryContinuation> continuation,
                                   DeviceParameterResult& admission) {
            std::optional<DeviceParameterQueryPage> page;
            if (!query) {
                admission = {Error::Unsupported, "missing query capability",
                             DeviceParameterEffect::None, std::nullopt};
                return page;
            }
            admission = query->requestParameterPage(std::move(filter), std::move(continuation),
                [&](DeviceParameterQueryPage value) { page = std::move(value); });
            if (admission.error == Error::None) {
                require(waitFor([&] { return page.has_value(); }),
                    "An admitted parameter query must complete.");
            }
            return page;
        };
        {
            DeviceParameterResult admission;
            if (query) {
                require(query->requestParameterPage({queryGeneration, "Device", ""}, std::nullopt, {}).error
                            == Error::InvalidArgument,
                    "A query requires a completion callback.");
                require(query->requestParameterPage({queryGeneration, "", "ExposureTime"}, std::nullopt,
                            [](DeviceParameterQueryPage) {}).error == Error::InvalidArgument,
                    "A query name requires an exact scope.");
                const std::string tooLongName(deviceParameterQueryNameLimit + 1, 'x');
                require(query->requestParameterPage({queryGeneration, "Device", tooLongName}, std::nullopt,
                            [](DeviceParameterQueryPage) {}).error == Error::InvalidArgument,
                    "A query filter name must stay bounded.");
                require(query->requestParameterPage({"previous", "Device", ""}, std::nullopt,
                            [](DeviceParameterQueryPage) {}).error == Error::Conflict,
                    "A previous connection generation must be refused at query admission.");
            }
            auto page = queryPage({queryGeneration, "Device", ""}, std::nullopt, admission);
            require(admission.error == Error::None && page && page->result.error == Error::None
                        && page->connectionId == queryGeneration && page->revision != 0
                        && page->offset == 0 && page->parameters.size() == 7 && !page->continuation,
                "A scoped query must copy one bounded starting page for the live connection.");
            const std::vector<std::string> expectedOrder = {"ExposureTime", "Gain", "TriggerMode",
                "ReverseX", "DeviceUserID", "StageInit", "TriggerSoftware"};
            if (page) {
                std::vector<std::string> names;
                for (const auto& descriptor : page->parameters) {
                    names.push_back(descriptor.target.name);
                    require(descriptor.target.connectionId == queryGeneration
                                && descriptor.target.scope == "Device"
                                && descriptor.target.selectors.empty()
                                && descriptor.revision != 0,
                        "A query page must preserve exact targets, selector context and revisions.");
                }
                require(names == expectedOrder,
                    "A query page must keep stable owner order and omit untyped features.");
                const auto exact = findParameter(page->parameters, "ExposureTime");
                require(exact && exact->kind == DeviceParameterKind::Integer
                            && exact->value == DeviceParameterValue{std::int64_t{4}}
                            && exact->integerMaximum == std::optional<std::int64_t>{10}
                            && exact->unit.empty()
                            && exact->categoryPath == std::vector<std::string>{"Category"},
                        "A query page must preserve access, bounds, typed values and units.");
                const auto command = findParameter(page->parameters, "StageInit");
                require(command && command->kind == DeviceParameterKind::Command
                            && !command->readable && command->writable,
                    "A query page must preserve command access semantics.");
            }
            const std::uint64_t baseRevision = page ? page->revision : 0;
            auto exactFilter = queryPage({queryGeneration, "Device", "ExposureTime"}, std::nullopt, admission);
            std::optional<DeviceParameterDescriptor> exactDescriptor;
            if (page) exactDescriptor = findParameter(page->parameters, "ExposureTime");
            require(admission.error == Error::None && exactFilter && exactFilter->result.error == Error::None
                        && exactFilter->parameters.size() == 1 && exactFilter->revision == baseRevision
                        && !exactFilter->continuation && exactDescriptor
                        && exactFilter->parameters.front().target.connectionId == exactDescriptor->target.connectionId
                        && exactFilter->parameters.front().target.scope == exactDescriptor->target.scope
                        && exactFilter->parameters.front().target.name == exactDescriptor->target.name
                        && exactFilter->parameters.front().value == exactDescriptor->value
                        && exactFilter->parameters.front().revision == exactDescriptor->revision
                        && exactFilter->parameters.front().unit == exactDescriptor->unit,
                    "An exact scope/name query must return only that cached observation.");
            for (const char* scope : {"device", "Dev", "Device/Child"}) {
                auto empty = queryPage({queryGeneration, scope, ""}, std::nullopt, admission);
                require(admission.error == Error::None && empty && empty->result.error == Error::None
                            && empty->parameters.empty() && empty->revision != 0 && !empty->continuation,
                    "Scope filtering must be exact and case-sensitive.");
            }
            for (const char* name : {"exposuretime", "Exposure*", "*", "Opaque"}) {
                auto empty = queryPage({queryGeneration, "Device", name}, std::nullopt, admission);
                require(admission.error == Error::None && empty && empty->result.error == Error::None
                            && empty->parameters.empty() && !empty->continuation,
                    "Name filtering must be exact, case-sensitive and literal for wildcards.");
            }
            auto all = queryPage({queryGeneration, "", ""}, std::nullopt, admission);
            require(admission.error == Error::None && all && all->result.error == Error::None
                        && all->parameters.size() == 7 && all->revision == baseRevision,
                "An omitted scope filter must match every exact Device-scope descriptor.");

            const auto savedFeatures = fake::features;
            for (int index = 0; index < 135; ++index) {
                const std::string name = "Page" + std::to_string(index);
                const std::string value = std::to_string(index);
                fake::features.push_back(feature(name.c_str(), heliotis::FeatureType::Integer, value.c_str()));
            }
            const DeviceParameterQueryFilter pageFilter{queryGeneration, "Device", ""};
            auto first = queryPage(pageFilter, std::nullopt, admission);
            require(admission.error == Error::None && first && first->result.error == Error::None
                        && first->parameters.size() == deviceParameterQueryPageLimit
                        && first->offset == 0 && first->revision != 0
                        && first->continuation && first->continuation->filter == pageFilter
                        && first->continuation->revision == first->revision
                        && first->continuation->nextOffset == first->parameters.size(),
                "A query must bound pages and continue at the exact next offset and revision.");
            if (first) {
                std::string pageError;
                require(deviceParameterQueryPageValid(pageFilter, std::nullopt, *first, &pageError),
                    "A module query page must satisfy the installed page validator.");
                std::vector<std::string> pagedNames;
                for (const auto& descriptor : first->parameters)
                    pagedNames.push_back(descriptor.target.name);
                std::vector<std::string> expected;
                expected.insert(expected.end(), expectedOrder.begin(), expectedOrder.end());
                for (int index = 0; index < 121; ++index) expected.push_back("Page" + std::to_string(index));
                require(pagedNames == expected,
                    "The first bounded page must preserve the full owner order.");
            }
            if (first && first->continuation) {
                const auto continuation = *first->continuation;
                auto second = queryPage(pageFilter, continuation, admission);
                require(admission.error == Error::None && second && second->result.error == Error::None
                            && second->offset == 128 && second->parameters.size() == 14
                            && second->revision == first->revision && !second->continuation,
                    "The continuation must copy only the remaining stable page.");
                if (second) {
                    std::string pageError;
                    require(deviceParameterQueryPageValid(pageFilter, continuation, *second, &pageError),
                        "A continuation query page must satisfy the installed validator.");
                    require(second->parameters.front().target.name == "Page121"
                                && second->parameters.back().target.name == "Page134",
                            "The final page must keep owner order without duplicates.");
                }
                if (query) {
                    auto forged = continuation;
                    forged.revision += 1;
                    require(query->requestParameterPage(pageFilter, forged, [](DeviceParameterQueryPage) {})
                                .error == Error::Conflict,
                        "A continuation with a changed revision must be refused.");
                    forged = continuation;
                    forged.filter.name = "ExposureTime";
                    require(query->requestParameterPage(pageFilter, forged, [](DeviceParameterQueryPage) {})
                                .error == Error::InvalidArgument,
                        "A continuation bound to another filter must be refused.");
                    forged = continuation;
                    forged.nextOffset = 142;
                    std::optional<DeviceParameterQueryPage> exactEndPage;
                    require(query->requestParameterPage(pageFilter, forged,
                                [&](DeviceParameterQueryPage page) { exactEndPage = std::move(page); })
                                .error == Error::Conflict && !exactEndPage,
                        "A continuation at the exact match count must be refused at admission.");
                    forged = continuation;
                    forged.nextOffset = 143;
                    require(query->requestParameterPage(pageFilter, forged, [](DeviceParameterQueryPage) {})
                                .error == Error::Conflict,
                        "A continuation offset outside the inventory must be refused.");
                }
                // A write between pages changes only that descriptor's revision:
                // the continuation stays valid and the next page follows.
                const auto exposureBefore = findParameter(first->parameters, "ExposureTime");
                require(exposureBefore && parameters,
                        "The write fixture must expose ExposureTime and parameter control.");
                std::optional<DeviceParameterResult> written;
                require(parameters->requestWriteParameter(exposureBefore->target, std::int64_t{5},
                                exposureBefore->revision,
                                [&](DeviceParameterResult value) { written = std::move(value); }).error
                            == Error::None
                        && waitFor([&] { return written.has_value(); }),
                    "A write between pages must complete.");
                require(written->error == Error::None
                            && written->effect == DeviceParameterEffect::Applied && written->descriptor
                            && written->descriptor->revision > exposureBefore->revision
                            && written->descriptor->value == DeviceParameterValue{std::int64_t{5}},
                    "A write must report only a new descriptor revision.");
                fake::writes.clear();
                auto afterWrite = queryPage(pageFilter, continuation, admission);
                require(admission.error == Error::None && afterWrite
                            && afterWrite->result.error == Error::None && afterWrite->offset == 128
                            && afterWrite->parameters.size() == 14
                            && afterWrite->revision == first->revision && !afterWrite->continuation,
                    "A continuation must stay valid when a write changed a leaf value.");
                auto writtenPage = queryPage({queryGeneration, "Device", "ExposureTime"},
                    std::nullopt, admission);
                require(admission.error == Error::None && writtenPage
                            && writtenPage->result.error == Error::None
                            && writtenPage->revision == first->revision
                            && writtenPage->parameters.size() == 1
                            && writtenPage->parameters.front().value
                                == DeviceParameterValue{std::int64_t{5}}
                            && writtenPage->parameters.front().revision
                                == written->descriptor->revision,
                    "The written leaf must show its new descriptor revision at the same inventory revision.");

                for (auto& candidate : fake::features)
                    if (candidate.displayName == "ReverseX") candidate.valueText = "1";
                auto continued = queryPage(pageFilter, continuation, admission);
                require(admission.error == Error::None && continued
                            && continued->result.error == Error::None && continued->offset == 128
                            && continued->parameters.size() == 14
                            && continued->revision == first->revision && !continued->continuation,
                    "A continuation must stay valid when only a leaf value changed on its own.");
                if (continued) {
                    std::string pageError;
                    require(deviceParameterQueryPageValid(pageFilter, continuation, *continued, &pageError),
                        "A continuation after a value-only change must satisfy the installed validator.");
                }
                auto fresh = queryPage(pageFilter, std::nullopt, admission);
                require(admission.error == Error::None && fresh && fresh->result.error == Error::None
                            && fresh->revision == first->revision
                            && fresh->continuation.has_value(),
                    "A descriptor-only change must keep the coherent inventory revision.");
                if (fresh && fresh->continuation) {
                    for (auto& candidate : fake::features)
                        if (candidate.displayName == "ExposureTime") candidate.valueText = "44";
                    controller.publishParameterSnapshot(fake::features);
                    auto high = queryPage(pageFilter, std::nullopt, admission);
                    require(admission.error == Error::None && high && high->continuation.has_value()
                                && high->revision == first->revision,
                        "The high-revision fixture must return a continuation page at the same inventory revision.");
                    if (high && high->continuation) {
                        for (auto& candidate : fake::features)
                            if (candidate.displayName == "ReverseX") candidate.valueText = "0";
                        auto continuedLeaf = queryPage(pageFilter, high->continuation, admission);
                        require(admission.error == Error::None && continuedLeaf
                                    && continuedLeaf->result.error == Error::None
                                    && continuedLeaf->revision == high->revision
                                    && continuedLeaf->offset == 128
                                    && continuedLeaf->parameters.size() == 14,
                            "A changed leaf below the maximum per-feature revision must keep the continuation valid.");
                        auto highFresh = queryPage(pageFilter, std::nullopt, admission);
                        require(admission.error == Error::None && highFresh
                                    && highFresh->continuation.has_value(),
                            "The order fixture must return a continuation page.");
                        if (highFresh && highFresh->continuation) {
                            std::swap(fake::features[1], fake::features[2]);
                            auto reordered = queryPage(pageFilter, highFresh->continuation, admission);
                            require(admission.error == Error::None && reordered
                                        && reordered->result.error == Error::Conflict
                                        && reordered->parameters.empty() && !reordered->continuation,
                                "A reordered inventory must invalidate continuation without max-revision heuristics.");
                        }
                    }
                }
            }
            fake::features = savedFeatures;
            controller.publishParameterSnapshot(fake::features);
        }

        // Parameter inventory, typed values, bounds and stable revisions.
        std::optional<DeviceParameterInventory> inventory;
        require(parameters->requestParameters([&](DeviceParameterInventory value) { inventory = std::move(value); })
                    .error == Error::None, "Connected inventory must be admitted.");
        require(waitFor([&] { return inventory.has_value(); }) && inventory->result.error == Error::None
                    && inventory->parameters.size() == 7, "Inventory must contain every typed feature.");
        const auto exposureParameter = findParameter(inventory->parameters, "ExposureTime");
        require(exposureParameter && exposureParameter->kind == DeviceParameterKind::Integer
                    && exposureParameter->target.scope == "Device"
                    && exposureParameter->target.connectionId == connection.toStdString()
                    && exposureParameter->value == DeviceParameterValue{std::int64_t{4}}
                    && exposureParameter->integerMaximum == std::optional<std::int64_t>{10}
                    && exposureParameter->revision != 0,
                "Integer parameters must carry typed values and SDK bounds.");
        const auto reverse = findParameter(inventory->parameters, "ReverseX");
        const auto stage = findParameter(inventory->parameters, "StageInit");
        require(reverse && reverse->value == DeviceParameterValue{false}, "Booleans must be typed.");
        require(stage && stage->kind == DeviceParameterKind::Command && !stage->readable && stage->writable,
                "Commands are writable and not readable.");
        require(exposureParameter->categoryPath == std::vector<std::string>{"Category"}
                    && exposureParameter->visibility == DeviceParameterVisibility::Primary
                    && exposureParameter->representation == DeviceParameterRepresentation::Number
                    && reverse->representation == DeviceParameterRepresentation::Toggle
                    && findParameter(inventory->parameters, "TriggerMode")->representation
                        == DeviceParameterRepresentation::Choice,
                "Descriptors must carry the tree path, visibility and preferred editor.");
        std::optional<DeviceParameterInventory> repeated;
        require(parameters->requestParameters([&](DeviceParameterInventory value) { repeated = std::move(value); })
                    .error == Error::None && waitFor([&] { return repeated.has_value(); })
                    && findParameter(repeated->parameters, "ExposureTime")->revision == exposureParameter->revision,
                "An unchanged observation must keep its revision.");

        std::optional<DeviceParameterResult> result;
        const auto completion = [&](DeviceParameterResult value) { result = std::move(value); };
        auto target = exposureParameter->target;
        require(parameters->requestWriteParameter(target, std::int64_t{11}, std::nullopt, completion).error == Error::None
                    && waitFor([&] { return result.has_value(); }) && result->error != Error::None
                    && result->effect == DeviceParameterEffect::None && fake::writes.empty(),
                "An out-of-range write must be refused before the SDK write.");

        int applied = 0;
        QObject::connect(&controller, &HeliotisC4SourceController::parametersApplied, [&applied] { ++applied; });
        result.reset();
        require(parameters->requestWriteParameter(target, std::int64_t{8}, exposureParameter->revision, completion)
                    .error == Error::None && waitFor([&] { return result.has_value(); }),
                "A valid write must complete.");
        require(result->error == Error::None && result->effect == DeviceParameterEffect::Applied
                    && fake::writes.size() == 1 && fake::writes.back().second == "8"
                    && result->descriptor && result->descriptor->value == DeviceParameterValue{std::int64_t{8}}
                    && result->descriptor->revision != exposureParameter->revision,
                "A write must report its readback with a new revision.");
        require(waitFor([&] { return applied == 1; }), "An applied write must mark the feature view stale.");

        result.reset();
        require(parameters->requestWriteParameter(target, std::int64_t{5}, exposureParameter->revision, completion)
                    .error == Error::None && waitFor([&] { return result.has_value(); })
                    && result->error == Error::Conflict && fake::writes.size() == 1,
                "A stale expected revision must conflict without writing.");

        auto stale = target;
        stale.connectionId = "previous";
        require(parameters->requestReadParameter(stale, completion).error == Error::Conflict,
                "A previous connection generation must conflict at admission.");
        auto user = findParameter(inventory->parameters, "DeviceUserID")->target;
        require(parameters->requestWriteParameter(user, std::string(" padded"), std::nullopt, completion).error
                    == Error::InvalidArgument, "Padded strings cannot round-trip through C4Utility.");

        result.reset();
        require(parameters->requestExecuteParameter(stage->target, std::nullopt, completion).error == Error::None
                    && waitFor([&] { return result.has_value(); })
                    && result->effect == DeviceParameterEffect::Applied
                    && fake::commands == std::vector<std::string>{"StageInit"},
                "Commands must execute through the feature channel.");

        // Bounded change notifications: initial snapshot, write delta, overflow resync.
        std::mutex changeMutex;
        std::vector<DeviceParameterChange> changes;
        const auto collect = [&](DeviceParameterChange change) {
            std::lock_guard<std::mutex> lock(changeMutex);
            changes.push_back(std::move(change));
        };
        require(parameters->requestParameterChanges(connection.toStdString(), "watch-1", collect)
                    .error == Error::None && controller.parameterWatchesActive(),
                "A connected controller must admit a bounded change subscription.");
        require(waitFor([&] {
                    std::lock_guard<std::mutex> lock(changeMutex);
                    return !changes.empty() && !controller.externalBusy();
                }),
                "A subscription must deliver its initial snapshot.");
        {
            std::lock_guard<std::mutex> lock(changeMutex);
            require(changes.size() == 1 && changes.front().kind == DeviceParameterChangeKind::Snapshot
                        && changes.front().sequence == 1
                        && !changes.front().descriptors.empty()
                        && changes.front().descriptors.front().categoryPath
                            == std::vector<std::string>{"Category"},
                    "The initial snapshot must carry the complete tree descriptors.");
            changes.clear();
        }
        result.reset();
        require(parameters->requestWriteParameter(target, std::int64_t{9}, std::nullopt, completion)
                    .error == Error::None && waitFor([&] { return result.has_value(); }),
                "A subscribed parameter write must complete.");
        require(waitFor([&] {
                    std::lock_guard<std::mutex> lock(changeMutex);
                    return !changes.empty() && !controller.externalBusy();
                }),
                "An applied write must publish one delta.");
        {
            std::lock_guard<std::mutex> lock(changeMutex);
            require(changes.size() == 1 && changes.front().kind == DeviceParameterChangeKind::Delta
                        && changes.front().sequence == 2
                        && !changes.front().descriptors.empty(),
                    "A write delta must be revision-stamped and sequenced.");
            changes.clear();
        }
        // A name may disappear from the typed inventory even if the SDK still reports it.
        const auto generation = connection.toStdString();
        require(parameters->requestParameterChanges(generation, "watch-2", collect).error == Error::None
                    && waitFor([&] {
                        std::lock_guard<std::mutex> lock(changeMutex);
                        return !changes.empty() && !controller.externalBusy();
                    }), "A second watch must get its own snapshot.");
        std::uint64_t currentRevision = 0;
        {
            std::lock_guard<std::mutex> lock(changeMutex);
            require(changes.size() == 1 && changes.front().subscriptionId == "watch-2"
                        && changes.front().kind == DeviceParameterChangeKind::Snapshot
                        && changes.front().sequence == 1,
                    "A new watch must not reset the first watch.");
            if (!changes.empty()) currentRevision = changes.front().revision;
            changes.clear();
        }
        auto reduced = fake::features;
        reduced.erase(reduced.begin() + 1); // Gain removed
        reduced[1].type = heliotis::FeatureType::Unknown; // TriggerMode no longer typed
        auto restored = fake::features;
        std::swap(restored[1], restored[2]);
        controller.publishParameterSnapshot(reduced);
        controller.publishParameterSnapshot(reduced);
        controller.publishParameterSnapshot(restored);
        QCoreApplication::processEvents();
        {
            std::lock_guard<std::mutex> lock(changeMutex);
            require(changes.size() == 4, "An unchanged inventory must not emit a delta.");
            const auto checkWatch = [&](const std::string& id, std::uint64_t first) {
                const auto matches = [&](const auto& item) { return item.subscriptionId == id; };
                const auto removed = std::find_if(changes.begin(), changes.end(), matches);
                require(removed != changes.end() && removed->kind == DeviceParameterChangeKind::Delta
                            && removed->sequence == first && removed->connectionId == generation
                            && removed->revision == currentRevision && removed->descriptors.empty()
                            && removed->invalidated.size() == 2 && removed->invalidated[0].name == "Gain"
                            && removed->invalidated[1].name == "TriggerMode",
                        "Invalidate only removed or no-longer-typed features in name order.");
                if (removed == changes.end()) return;
                const auto added = std::find_if(removed + 1, changes.end(), matches);
                require(added != changes.end() && added->kind == DeviceParameterChangeKind::Delta
                            && added->sequence == first + 1 && added->connectionId == generation
                            && added->revision == currentRevision && added->invalidated.empty()
                            && added->descriptors.size() == 2 && added->descriptors[0].target.name == "TriggerMode"
                            && added->descriptors[1].target.name == "Gain",
                        "Reappearing features must be delivered in observation order.");
            };
            checkWatch("watch-1", 3);
            checkWatch("watch-2", 2);
            changes.clear();
        }
        require(parameters->releaseParameterChanges(generation, "watch-2", [](DeviceParameterResult) {})
                    .error == Error::None && controller.parameterWatchesActive(),
                "Releasing one watch must leave the other active.");

        // A bounded queue never loses changes silently: twenty observations
        // without an event loop turn must produce one explicit resync snapshot.
        for (int step = 0; step < 20; ++step) {
            for (auto& feature : fake::features) {
                if (feature.displayName == "ExposureTime")
                    feature.valueText = std::to_string(40 + step);
            }
            controller.publishParameterSnapshot(fake::features);
        }
        QCoreApplication::processEvents();
        require(waitFor([&] {
                    std::lock_guard<std::mutex> lock(changeMutex);
                    return !changes.empty();
                }),
                "The bounded queue must drain after overflow.");
        {
            std::lock_guard<std::mutex> lock(changeMutex);
            bool sawResync = false;
            std::uint64_t previousSequence = 4;
            for (const auto& change : changes) {
                require(change.subscriptionId == "watch-1" && change.sequence > previousSequence,
                    "Delivered change sequences must keep increasing.");
                previousSequence = change.sequence;
                if (!change.resync) continue;
                sawResync = true;
                require(change.kind == DeviceParameterChangeKind::Snapshot
                            && !change.overflowReason.empty(),
                    "An overflow must deliver one explicit resync snapshot.");
            }
            require(sawResync, "The bounded change queue must report its overflow as a resync.");
            changes.clear();
        }
        bool released = false;
        require(parameters->releaseParameterChanges(connection.toStdString(), "watch-1",
                    [&](DeviceParameterResult) { released = true; })
                    .error == Error::None && released && !controller.parameterWatchesActive(),
                "Release must stop the subscription and complete.");

        // While armed only the FrameStart command is admitted, without feature reads.
        fake::acquiring = true;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, true);
        require(parameters->requestReadParameter(target, completion).error == Error::Busy,
                "Feature reads are refused while acquisition is armed.");
        const auto trigger = findParameter(inventory->parameters, "TriggerSoftware")->target;
        result.reset();
        require(parameters->requestExecuteParameter(trigger, std::nullopt, completion).error == Error::None
                    && waitFor([&] { return result.has_value(); })
                    && result->effect == DeviceParameterEffect::Applied && fake::triggers == 1,
                "TriggerSoftware must reach the armed acquisition.");

        require(tool("live-start", connection.toStdString()).error == Lifecycle::Busy,
                "Live cannot start while another acquisition is armed.");
        require(tool("live-stop", connection.toStdString()).error == Lifecycle::None && backend.last == "stop",
                "Live stop must use the session stop path.");
        fake::acquiring = false;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
        backend.pending({});
        require(toolResult && toolResult->error == Lifecycle::None && !toolResult->state->live,
                "Live stop must complete after acquisition stops.");

        require(tool("single", connection.toStdString()).error == Lifecycle::None && backend.last == "single",
                "Single must use the session Single path.");
        backend.pending({});
        require(toolResult && toolResult->error != Lifecycle::None,
                "Single must fail when no frame was converted.");

        // A Single whose one frame the host source did not admit completes at once with the reason;
        // it neither waits for a deadline nor for the user to end it.
        {
            struct Case { GraphicsFrameError error; const char* text; };
            const Case cases[] = {
                {GraphicsFrameError::ClassRefused, "not granted within the admission timeout"},
                {GraphicsFrameError::Capacity, "exceeds the host capacity"},
                {GraphicsFrameError::ClassNotPrepared, "no prepared storage class"},
            };
            heliotis::Frame refusedFrame;
            refusedFrame.parts = {{heliotis::FramePartKind::Range, "Range", "Mono16", 1, 1, 16,
                                   std::vector<std::uint16_t>{42U}}};
            for (const Case& refusal : cases) {
                controller.setFrameContextSource(std::make_shared<RefusingContextSource>(refusal.error));
                require(tool("single", connection.toStdString()).error == Lifecycle::None,
                        "A Single must be admitted before its frame is refused.");
                require(controller.grabOne() && fake::acquiring, "The Single run must arm the device.");
                fake::frame(heliotis::Frame(refusedFrame));
                // The device ends a Single after its one frame, whatever became of that frame.
                fake::acquiring = false;
                fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
                backend.pending({});
                require(toolResult && toolResult->error == Lifecycle::BackendFailure
                            && toolResult->message.find(refusal.text) != std::string::npos,
                        "A Single dropped by the host source must complete with the refusal reason.");
            }
            controller.setFrameContextSource(std::make_shared<GraphicsLocalFrameContextSource>());
        }

        // Declared Init: typed confirm, shared session path, completion and error.
        std::optional<ApiResult<QJsonValue>> initResult;
        int initProgress = 0;
        const auto finishInit = [&initResult](ApiResult<QJsonValue> result) {
            initResult = std::move(result);
        };
        const auto progress = [&initProgress](const ApiProgress& report) {
            ++initProgress;
            require(report.cancellable, "Init progress must report that cancellation is available.");
        };
        const auto invokeInit = [&](const std::string& callId, const bool confirmed) {
            QJsonObject arguments;
            if (confirmed) arguments.insert(QStringLiteral("confirmed"), true);
            return execution->requestToolWithProgress(QString::fromStdString(callId),
                QStringLiteral("heliotis-c4.init"), 1, arguments, progress, finishInit);
        };

        initResult.reset();
        require(invokeInit("init-confirm", false).succeeded() && initResult
                    && !initResult->succeeded()
                    && initResult->error()->code == ApiErrorCode::ArgumentRequired
                    && backend.initializations == 0,
                "Init without confirmation must complete with a typed confirm prompt and no effect.");
        initResult.reset();
        initProgress = 0;
        require(invokeInit("init-error", true).succeeded() && backend.initializations == 1
                    && initProgress == 1 && !initResult,
                "A confirmed Init must be admitted through the session path with one progress report.");
        const auto duplicate = invokeInit("init-error", true);
        require(!duplicate.succeeded() && duplicate.error()
                    && duplicate.error()->code == ApiErrorCode::Conflict,
                "A retry with the accepted call identity must conflict.");
        backend.pending(QStringLiteral("The fixture H8 profile failed."));
        require(initResult && !initResult->succeeded()
                    && initResult->error()->details.value("effect") == QLatin1String("unknown"),
                "An Init failure must complete with an explicit unknown effect.");
        initResult.reset();
        initProgress = 0;
        require(invokeInit("init-ok", true).succeeded() && backend.initializations == 2,
                "A repeated Init after failure must be admitted.");
        backend.pending({});
        require(initResult && initResult->succeeded()
                    && initResult->value().toObject().value("initialized").toBool(),
                "A completed Init must report its terminal result.");
        initResult.reset();
        fake::initCancelled.store(false);
        require(invokeInit("init-cancel", true).succeeded() && backend.initializations == 3,
                "A cancellable Init must be admitted with its call identity.");
        require(execution->cancelTool(QStringLiteral("init-cancel")).succeeded()
                    && fake::initCancelled.load()
                    && backend.cancelledPredicate && backend.cancelledPredicate(),
                "Cancellation must reach the device and the pre-start predicate.");
        backend.pending(QStringLiteral(
            "H8 reference-profile initialization was cancelled during the fixture run."));
        require(initResult && !initResult->succeeded()
                    && initResult->error()->code == ApiErrorCode::Cancelled,
                "A cancelled Init must complete as cancelled.");

        fake::acquiring = true;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, true);
        initResult.reset();
        require(invokeInit("init-armed", true).succeeded() == false && !initResult,
                "Init must be refused while acquisition is armed.");
        require(invokeInit("init-armed-no-confirm", false).succeeded() == false && !initResult,
                "An armed device must be refused before any confirmation prompt.");
        fake::acquiring = false;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
        QCoreApplication::processEvents();

        // Compact observations: one coalesced sample, stale suspension, light and stage tools.
        {
            heliotis::PanelObservationEntry temperature;
            temperature.id = "temperature";
            temperature.label = "Temperature (Mainboard)";
            temperature.sourceFeature = "DeviceTemperature";
            temperature.unit = "C";
            temperature.kind = heliotis::PanelObservationKind::Float;
            temperature.placement = heliotis::PanelObservationPlacement::Telemetry;
            temperature.supported = true;
            temperature.available = true;
            temperature.value = 36.2;
            heliotis::PanelObservationEntry light;
            light.id = "light";
            light.label = "Light";
            light.sourceFeature = "UserOutputValue";
            light.kind = heliotis::PanelObservationKind::Boolean;
            light.tone = heliotis::PanelObservationTone::Neutral;
            light.supported = true;
            light.available = true;
            light.value = false;
            fake::panelObservation.entries = {temperature, light};
            fake::panelFails = false;
            fake::panelReads.store(0);

            const auto lightDescriptor = [&] {
                for (const auto& descriptor : moduleTools->toolDescriptors())
                    if (descriptor.name == "heliotis-c4.light") return descriptor;
                return ToolDescriptor{};
            };
            require(!lightDescriptor().available,
                    "Light must stay unavailable before a fresh output observation.");

            std::mutex observationMutex;
            std::vector<DeviceObservationSnapshot> observations;
            controller.subscribeObservations([&](DeviceObservationSnapshot snapshot) {
                std::lock_guard<std::mutex> lock(observationMutex);
                observations.push_back(std::move(snapshot));
            });
            const auto sawObservation = [&](const std::function<bool(const DeviceObservationSnapshot&)>& check) {
                std::lock_guard<std::mutex> lock(observationMutex);
                return std::any_of(observations.cbegin(), observations.cend(),
                    [&](const DeviceObservationSnapshot& snapshot) { return check(snapshot); });
            };
            require(controller.refreshObservationsNow(), "A connected refresh must be admitted.");
            require(waitFor([&] {
                        return sawObservation([](const DeviceObservationSnapshot& snapshot) {
                            return !snapshot.entries.empty()
                                && snapshot.entries.front().available;
                        });
                    }),
                    "A sample must publish its fresh entries to the listener.");
            const auto cached = controller.observationSnapshot();
            require(cached && cached->connectionId == connection.toStdString()
                        && cached->entries.size() == 2 && cached->sequence >= 1,
                    "The copied snapshot must carry the active connection and its sequence.");
            require(lightDescriptor().available,
                    "Light must become available after a fresh output observation.");

            fake::panelDelayMs.store(250);
            const int readsBefore = fake::panelReads.load();
            require(controller.refreshObservationsNow(), "The first tick during a sample must be admitted.");
            require(!controller.refreshObservationsNow(),
                    "A second tick must coalesce while a sample is in flight.");
            // The worker counts the read before the controller publishes its result.
            require(waitFor([&] {
                        const auto sample = controller.observationSnapshot();
                        return cached && sample && sample->sequence > cached->sequence
                            && fake::panelReads.load() == readsBefore + 1;
                    }),
                    "Coalesced ticks must produce exactly one device sample.");
            fake::panelDelayMs.store(0);

            fake::acquiring = true;
            fake::status(heliotis::HeliotisC4Device::Status::Acquisition, true);
            require(!controller.refreshObservationsNow(),
                    "Sampling must be suppressed while acquisition is armed.");
            require(waitFor([&] {
                        return sawObservation([](const DeviceObservationSnapshot& snapshot) {
                            return !snapshot.entries.empty()
                                && snapshot.entries.front().quality == DeviceObservationQuality::Stale;
                        });
                    }),
                    "Suspended sampling must mark cached entries stale, not fresh.");
            fake::acquiring = false;
            fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
            QCoreApplication::processEvents();
            std::size_t resumeMarker = 0;
            {
                std::lock_guard<std::mutex> lock(observationMutex);
                resumeMarker = observations.size();
            }
            require(controller.refreshObservationsNow(), "Sampling must resume after disarm.");
            require(waitFor([&] {
                        std::lock_guard<std::mutex> lock(observationMutex);
                        return observations.size() > resumeMarker && !observations.back().entries.empty()
                            && observations.back().entries.front().quality == DeviceObservationQuality::Fresh;
                    }),
                    "Sampling must publish fresh entries again after disarm.");

            // Regression (PR #907 Dot P1): a light-only patch must preserve the
            // full sample's observedUnixMs. The host applies that timestamp to
            // every row, so restamping it would make aged temperature/position
            // look freshly sampled although only the light readback changed.
            {
                heliotis::PanelObservationEntry position;
                position.id = "position";
                position.label = "Position";
                position.sourceFeature = "Position";
                position.unit = "mm";
                position.kind = heliotis::PanelObservationKind::Float;
                position.placement = heliotis::PanelObservationPlacement::Telemetry;
                position.supported = true;
                position.available = true;
                position.value = 12.5;
                fake::panelObservation.entries.push_back(position);
                fake::lightState = false;
                fake::panelFails = false;
                fake::panelDelayMs.store(0);

                const auto findEntry = [](const DeviceObservationSnapshot& snapshot, const char* id)
                    -> std::optional<DeviceObservationEntry> {
                    for (const auto& entry : snapshot.entries) {
                        if (entry.id == id) return std::optional<DeviceObservationEntry>{entry};
                    }
                    return std::nullopt;
                };
                const auto snapshotWithSequence = [&](const std::uint64_t sequence)
                    -> std::optional<DeviceObservationSnapshot> {
                    std::lock_guard<std::mutex> lock(observationMutex);
                    for (const auto& snapshot : observations) {
                        if (snapshot.sequence == sequence)
                            return std::optional<DeviceObservationSnapshot>{snapshot};
                    }
                    return std::nullopt;
                };
                const auto waitForSequence = [&](const std::uint64_t sequence) {
                    return waitFor([&] { return snapshotWithSequence(sequence).has_value(); });
                };
                const auto freshFullSample = [&](const char* message) {
                    std::size_t marker = 0;
                    {
                        std::lock_guard<std::mutex> lock(observationMutex);
                        marker = observations.size();
                    }
                    require(controller.refreshObservationsNow(), message);
                    require(waitFor([&] {
                                std::lock_guard<std::mutex> lock(observationMutex);
                                return observations.size() > marker && !observations.back().entries.empty()
                                    && observations.back().entries.front().quality
                                        == DeviceObservationQuality::Fresh;
                            }),
                            message);
                    return controller.observationSnapshot();
                };
                // Poll until the wall clock is strictly past the sample time so
                // a restamp is observable by exact timestamp comparison.
                const auto waitPast = [&](const std::int64_t time) {
                    return waitFor([time] { return QDateTime::currentMSecsSinceEpoch() > time + 2; });
                };

                std::optional<ApiResult<QJsonValue>> patchResult;
                const auto invokePatch = [&](const QString& callId, const bool on) {
                    patchResult.reset();
                    return execution->requestToolWithProgress(callId, QStringLiteral("heliotis-c4.light"), 1,
                        QJsonObject{{QStringLiteral("connectionId"), connection},
                                    {QStringLiteral("on"), on}},
                        {}, [&patchResult](ApiResult<QJsonValue> result) { patchResult = std::move(result); });
                };

                // Known readback patch over an aged full sample, then a delayed sample.
                const auto oldSample = freshFullSample("A full sample must seed the light-patch regression.");
                require(oldSample && oldSample->entries.size() == 3 && oldSample->observedUnixMs > 0,
                        "The seeded full sample must carry temperature, light and position.");
                const std::int64_t oldTime = oldSample->observedUnixMs;
                const std::uint64_t oldSequence = oldSample->sequence;
                const auto oldTemperature = findEntry(*oldSample, "temperature");
                const auto oldPosition = findEntry(*oldSample, "position");
                require(oldTemperature && oldTemperature->value == DeviceParameterValue{36.2}
                            && oldPosition && oldPosition->value == DeviceParameterValue{12.5},
                        "The seeded sample must carry the aged temperature and position values.");
                require(waitPast(oldTime), "The wall clock must advance past the seeded sample time.");

                fake::panelDelayMs.store(400);
                fake::lightMode = fake::LightMode::None;
                require(invokePatch(QStringLiteral("light-patch-known"), true).succeeded()
                            && waitFor([&] { return patchResult.has_value(); })
                            && patchResult->succeeded()
                            && patchResult->value().toObject().value("on").toBool(),
                        "The known light patch must complete with its confirmed readback.");
                // publishLightState notifies before the tool completes, so the
                // patch snapshot is already in history ahead of the delayed sample.
                const auto knownPatch = snapshotWithSequence(oldSequence + 1);
                require(knownPatch.has_value(), "The known light patch must publish the next sequence.");
                if (knownPatch) {
                    const auto patchTemperature = findEntry(*knownPatch, "temperature");
                    const auto patchPosition = findEntry(*knownPatch, "position");
                    const auto patchLight = findEntry(*knownPatch, "light");
                    require(knownPatch->observedUnixMs == oldTime,
                            "A known light-only patch must preserve the full sample timestamp, "
                            "not restamp every row.");
                    require(knownPatch->sequence == oldSequence + 1,
                            "A known light-only patch must advance the snapshot sequence.");
                    require(patchTemperature && patchTemperature->value == DeviceParameterValue{36.2}
                                && patchPosition && patchPosition->value == DeviceParameterValue{12.5},
                            "A known light-only patch must leave aged temperature and position untouched.");
                    require(patchLight && patchLight->available
                                && patchLight->quality == DeviceObservationQuality::Fresh
                                && patchLight->value == DeviceParameterValue{true},
                            "A known light-only patch must publish the immediate switch readback.");
                }
                require(waitForSequence(oldSequence + 2),
                        "The delayed full sample after the known patch must land.");
                const auto delayedSample = snapshotWithSequence(oldSequence + 2);
                require(delayedSample && delayedSample->observedUnixMs > oldTime,
                        "The next successful full sample must stamp a new sampling time.");

                // Unknown readback patch over the delayed sample, then a failed
                // sample marks the cache stale, then sampling recovers.
                const std::int64_t secondTime = delayedSample->observedUnixMs;
                const std::uint64_t secondSequence = delayedSample->sequence;
                require(waitPast(secondTime), "The wall clock must advance past the delayed sample time.");
                fake::panelDelayMs.store(400);
                fake::panelFails = true;
                fake::lightMode = fake::LightMode::Unknown;
                require(invokePatch(QStringLiteral("light-patch-unknown"), false).succeeded()
                            && waitFor([&] { return patchResult.has_value(); })
                            && !patchResult->succeeded()
                            && patchResult->error()->details.value("effect") == QLatin1String("unknown")
                            && patchResult->error()->details.value("on").isUndefined(),
                        "The unknown light patch must fail as unknown without a false state.");
                const auto unknownPatch = snapshotWithSequence(secondSequence + 1);
                require(unknownPatch.has_value(), "The unknown light patch must publish the next sequence.");
                if (unknownPatch) {
                    const auto patchTemperature = findEntry(*unknownPatch, "temperature");
                    const auto patchPosition = findEntry(*unknownPatch, "position");
                    const auto patchLight = findEntry(*unknownPatch, "light");
                    require(unknownPatch->observedUnixMs == secondTime,
                            "An unknown light-only patch must preserve the full sample timestamp, "
                            "not restamp every row.");
                    require(unknownPatch->sequence == secondSequence + 1,
                            "An unknown light-only patch must advance the snapshot sequence.");
                    require(patchTemperature && patchTemperature->value == DeviceParameterValue{36.2}
                                && patchPosition && patchPosition->value == DeviceParameterValue{12.5},
                            "An unknown light-only patch must leave aged temperature and position untouched.");
                    require(patchLight && !patchLight->available
                                && patchLight->quality == DeviceObservationQuality::Unknown
                                && !patchLight->value
                                && patchLight->unavailableReason == "The light output could not be confirmed.",
                            "An unknown light-only patch must invalidate only the switch entry.");
                }
                require(waitForSequence(secondSequence + 2),
                        "The failed delayed sample must mark the cached entries stale.");
                const auto staleAfterFailure = snapshotWithSequence(secondSequence + 2);
                require(staleAfterFailure && staleAfterFailure->observedUnixMs == secondTime
                            && !staleAfterFailure->entries.empty()
                            && staleAfterFailure->entries.front().quality
                                == DeviceObservationQuality::Stale,
                        "A stale transition after the unknown patch must keep the sample timestamp.");
                fake::panelFails = false;
                fake::lightMode = fake::LightMode::None;
                fake::panelDelayMs.store(0);
                const auto recovered = freshFullSample("Sampling must recover after the failed sample.");
                require(recovered && recovered->sequence > secondSequence + 2
                            && recovered->observedUnixMs > secondTime,
                        "The next successful full sample after a failed one must stamp a new time.");
                const auto recoveredLight = recovered ? findEntry(*recovered, "light") : std::nullopt;
                require(recoveredLight && recoveredLight->available
                            && recoveredLight->value == DeviceParameterValue{true},
                        "The recovered full sample must re-observe the light output.");
            }

            // Light tool: confirmed readback, unknown refusal, and connection fencing.
            std::optional<ApiResult<QJsonValue>> lightResult;
            int lightCompletions = 0;
            std::uint64_t lightPatchSequence = 0;
            // A completion follows the Light-only patch, not the async full sample.
            const auto waitForLightRefresh = [&] {
                return waitFor([&] {
                    const auto sample = controller.observationSnapshot();
                    return sample && sample->sequence > lightPatchSequence && lightDescriptor().available;
                });
            };
            const auto invokeLight = [&](const QString& callId, const QString& connectionId, const bool on) {
                lightResult.reset();
                return execution->requestToolWithProgress(callId, QStringLiteral("heliotis-c4.light"), 1,
                    QJsonObject{{QStringLiteral("connectionId"), connectionId},
                                {QStringLiteral("on"), on}},
                    {}, [&lightResult, &lightCompletions, &lightPatchSequence, &controller](ApiResult<QJsonValue> result) {
                        const auto patch = controller.observationSnapshot();
                        lightPatchSequence = patch ? patch->sequence : 0;
                        ++lightCompletions;
                        lightResult = std::move(result);
                    });
            };
            fake::lightMode = fake::LightMode::None;
            const int writesBefore = fake::lightWrites.load();
            require(invokeLight(QStringLiteral("light-on"), connection, true).succeeded()
                        && waitFor([&] { return lightResult.has_value(); })
                        && lightResult->succeeded()
                        && lightResult->value().toObject().value("on").toBool()
                        && fake::lightWrites.load() == writesBefore + 1 && fake::lightState,
                    "A light call must complete with its confirmed readback.");
            require(waitForLightRefresh(), "The successful Light call must refresh before another write.");
            require(!invokeLight(QStringLiteral("light-stale"), QStringLiteral("previous"), true).succeeded()
                        && fake::lightWrites.load() == writesBefore + 1,
                    "A light call for a superseded connection must be refused before any write.");
            fake::lightMode = fake::LightMode::Unknown;
            require(invokeLight(QStringLiteral("light-unknown"), connection, false).succeeded()
                        && waitFor([&] { return lightResult.has_value(); })
                        && !lightResult->succeeded()
                        && lightResult->error()->details.value("effect") == QLatin1String("unknown")
                        && lightResult->error()->details.value("on").isUndefined(),
                    "An unreadable light output must fail as unknown without a false state.");

            // Both writes request off. A mismatch reads back on; a failed write may still read off.
            const auto checkLightFailure = [&](fake::LightMode mode, const QString& id, bool readback) {
                if (!waitForLightRefresh()) return false;
                fake::lightMode = mode;
                const int writes = fake::lightWrites.load();
                const int completions = lightCompletions;
                return invokeLight(id, connection, false).succeeded()
                    && waitFor([&] { return lightResult.has_value(); })
                    && lightCompletions == completions + 1 && fake::lightWrites.load() == writes + 1
                    && lightResult->error() && lightResult->error()->code == ApiErrorCode::Internal
                    && lightResult->error()->details.value("effect") == QLatin1String("unknown")
                    && lightResult->error()->details.value("on") == QJsonValue(readback);
            };
            require(checkLightFailure(fake::LightMode::Mismatch, QStringLiteral("light-mismatch"), true),
                    "A mismatched readback must report the actual state, not the requested state.");
            require(checkLightFailure(fake::LightMode::WriteFail, QStringLiteral("light-write-fail"), false),
                    "A matching readback must not turn a failed write into success.");
            fake::lightMode = fake::LightMode::None;

            require(waitForLightRefresh(), "The final failed Light write must also recover its observation.");

            // Stage Init: typed confirm without effect, then the shared session path.
            std::optional<ApiResult<QJsonValue>> stageResult;
            int stageProgress = 0;
            bool stageProgressCancellable = true;
            const auto invokeStage = [&](const QString& callId, const QString& connectionId,
                                         const bool confirmed) {
                stageResult.reset();
                QJsonObject arguments{{QStringLiteral("connectionId"), connectionId}};
                if (confirmed) arguments.insert(QStringLiteral("confirmed"), true);
                return execution->requestToolWithProgress(callId,
                    QStringLiteral("heliotis-c4.stage-init"), 1, arguments,
                    [&](const ApiProgress& report) {
                        ++stageProgress;
                        stageProgressCancellable = report.cancellable;
                    },
                    [&stageResult](ApiResult<QJsonValue> result) { stageResult = std::move(result); });
            };
            require(invokeStage(QStringLiteral("stage-confirm"), connection, false).succeeded()
                        && stageResult && !stageResult->succeeded()
                        && stageResult->error()->code == ApiErrorCode::ArgumentRequired
                        && backend.motionInitializations == 0,
                    "Stage Init without confirmation must prompt without any side effect.");
            require(!invokeStage(QStringLiteral("stage-stale"), QStringLiteral("previous"), true).succeeded()
                        && backend.motionInitializations == 0,
                    "Stage Init for a superseded connection must be refused before the prompt path runs.");
            stageProgress = 0;
            require(invokeStage(QStringLiteral("stage-ok"), connection, true).succeeded()
                        && backend.motionInitializations == 1 && backend.last == "stage-init-motion"
                        && stageProgress == 1 && !stageProgressCancellable && !stageResult,
                    "A confirmed Stage Init must use the motion-only session path with honest progress.");
            const auto stageCancel = execution->cancelTool(QStringLiteral("stage-ok"));
            require(!stageCancel.succeeded()
                        && stageCancel.error()->code == ApiErrorCode::Unsupported,
                    "Stage Init must not advertise cancellation it cannot honor.");
            backend.pending({});
            require(stageResult && stageResult->succeeded()
                        && stageResult->value().toObject().value("initialized").toBool(),
                    "A completed Stage Init must report its terminal result.");
            require(invokeStage(QStringLiteral("stage-fail"), connection, true).succeeded(),
                    "A repeated Stage Init after success must be admitted.");
            backend.pending(QStringLiteral("The fixture motion failed."));
            require(stageResult && !stageResult->succeeded()
                        && stageResult->error()->details.value("effect") == QLatin1String("unknown"),
                    "A Stage Init failure must complete with an explicit unknown effect.");
            fake::acquiring = true;
            fake::status(heliotis::HeliotisC4Device::Status::Acquisition, true);
            require(!invokeStage(QStringLiteral("stage-armed"), connection, true).succeeded(),
                    "Stage Init must be refused while acquisition is armed.");
            require(!invokeLight(QStringLiteral("light-armed"), connection, true).succeeded(),
                    "Light must be refused while acquisition is armed.");
            fake::acquiring = false;
            fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
            QCoreApplication::processEvents();

            // Stage capability comes from live metadata, not mere connection state.
            {
                const auto stageDescriptor = [&] {
                    for (const auto& descriptor : moduleTools->toolDescriptors())
                        if (descriptor.name == "heliotis-c4.stage-init") return descriptor;
                    return ToolDescriptor{};
                };
                require(stageDescriptor().available,
                        "A writable StageInit command with readable completion must enable Stage Init.");
                fake::panelFeatureInfoMap.erase("StageInit");
                require(!stageDescriptor().available,
                        "A missing StageInit command must disable Stage Init while connected.");
                require(!invokeStage(QStringLiteral("stage-missing"), connection, true).succeeded()
                            && !stageResult,
                        "Stage Init without the command must be refused before any prompt or backend call.");
                heliotis::PanelFeatureInfo stageInit;
                stageInit.type = heliotis::FeatureType::Command;
                stageInit.access = heliotis::FeatureAccess::ReadOnly;
                fake::panelFeatureInfoMap["StageInit"] = stageInit;
                require(!stageDescriptor().available,
                        "A read-only StageInit access mode must disable Stage Init.");
                stageInit.access = heliotis::FeatureAccess::ReadWrite;
                fake::panelFeatureInfoMap["StageInit"] = stageInit;
                require(stageDescriptor().available,
                        "Restoring the writable access mode must re-enable Stage Init.");
            }

            // A sample admitted before arming must not publish fresh values over stale.
            fake::panelDelayMs.store(300);
            const int armReads = fake::panelReads.load();
            require(controller.refreshObservationsNow(), "The pre-arm sample must be admitted.");
            QThread::msleep(50);
            fake::acquiring = true;
            fake::status(heliotis::HeliotisC4Device::Status::Acquisition, true);
            require(waitFor([&] { return fake::panelReads.load() == armReads + 1; }),
                    "The pre-arm sample must reach the device exactly once.");
            require(waitFor([&] {
                        const auto snapshotNow = controller.observationSnapshot();
                        return snapshotNow && !snapshotNow->entries.empty()
                            && snapshotNow->entries.front().quality == DeviceObservationQuality::Stale;
                    }),
                    "A sample finished after arming must be fenced to stale, never fresh.");
            fake::acquiring = false;
            fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
            QCoreApplication::processEvents();
            fake::panelDelayMs.store(0);
            std::size_t armResumeMarker = 0;
            {
                std::lock_guard<std::mutex> lock(observationMutex);
                armResumeMarker = observations.size();
            }
            require(controller.refreshObservationsNow(), "Sampling must resume after the arm fence.");
            require(waitFor([&] {
                        std::lock_guard<std::mutex> lock(observationMutex);
                        return observations.size() > armResumeMarker
                            && !observations.back().entries.empty()
                            && observations.back().entries.front().quality == DeviceObservationQuality::Fresh;
                    }),
                    "A post-disarm sample must publish fresh values again.");

            // A late sample for a superseded connection must never publish.
            fake::panelDelayMs.store(300);
            const int lateReads = fake::panelReads.load();
            require(controller.refreshObservationsNow(), "The delayed sample must be admitted.");
            QThread::msleep(50);
            fake::opened = false;
            fake::status(heliotis::HeliotisC4Device::Status::Connection, false);
            fake::opened = true;
            fake::status(heliotis::HeliotisC4Device::Status::Connection, true);
            const QString newConnection = controller.connectionId();
            require(waitFor([&] { return fake::panelReads.load() == lateReads + 1; }),
                    "The delayed sample must reach the device exactly once.");
            QCoreApplication::processEvents();
            const auto afterLate = controller.observationSnapshot();
            require(afterLate && afterLate->connectionId != connection.toStdString()
                        && afterLate->entries.empty(),
                    "A late sample for the old connection must not publish over the new one.");
            fake::panelDelayMs.store(0);
            controller.subscribeObservations({});
            // Restore the minted connection generation for the disconnect section below.
            connection = newConnection;
        }

        require(parameters->requestParameterChanges(connection.toStdString(), "watch-terminal", collect)
                    .error == Error::None && waitFor([&] {
                        std::lock_guard<std::mutex> lock(changeMutex);
                        return !changes.empty();
                    }),
                "A terminal-change subscription must snapshot before disconnect.");
        // The snapshot notification can be delivered before the parameter
        // worker releases its separate control admission.
        require(waitFor([&] { return !controller.externalBusy(); }),
                "The terminal snapshot must eventually release parameter admission.");
        {
            std::lock_guard<std::mutex> lock(changeMutex);
            changes.clear();
        }

        const int attemptsBeforeRefusal = backend.disconnectAttempts;
        backend.admit = false;
        const auto refusedDisconnect = tool("disconnect", connection.toStdString());
        require(backend.disconnectAttempts == attemptsBeforeRefusal + 1,
                "The refused disconnect must reach the session backend.");
        require(refusedDisconnect.error == Lifecycle::Busy && !controller.externalBusy(),
                "A session refusal must release lifecycle admission.");
        backend.admit = true;
        require(tool("disconnect", connection.toStdString()).error == Lifecycle::None, "Disconnect is admitted.");
        controller.setControlBackend(nullptr);
        require(toolResult && toolResult->error == Lifecycle::Unavailable
                    && toolResult->effect == DeviceConnectionEffect::Unknown,
                "Unbinding the session must complete a pending lifecycle call.");
        fake::opened = false;
        fake::status(heliotis::HeliotisC4Device::Status::Connection, false);
        require(waitFor([&] {
                    std::lock_guard<std::mutex> lock(changeMutex);
                    for (const auto& change : changes)
                        if (change.error == DeviceParameterError::Disconnected) return true;
                    return false;
                }),
                "A disconnect must end every parameter subscription explicitly.");
        require(!controller.parameterWatchesActive(),
                "A terminal change must remove the parameter subscription.");
    }
    {
        // A reconnect replaces the connection generation and coherent inventory revision.
        const auto savedFeatures = fake::features;
        heliotis::HeliotisC4::FeatureList manyFeatures;
        for (int index = 0; index < 130; ++index) {
            const std::string name = "Reconnect" + std::to_string(index);
            const std::string value = std::to_string(index);
            manyFeatures.push_back(feature(name.c_str(), heliotis::FeatureType::Integer, value.c_str()));
        }
        heliotis::HeliotisC4Device device(nullptr);
        HeliotisC4SourceController controller(&device);
        auto* query = qobject_cast<IDeviceParameterQuery*>(&controller);
        require(query != nullptr, "The reconnect fixture must cast IDeviceParameterQuery.");
        fake::features = manyFeatures;
        fake::opened = true;
        fake::status(heliotis::HeliotisC4Device::Status::Connection, true);
        const QString firstConnection = controller.connectionId();
        require(!firstConnection.isEmpty(), "The reconnect fixture must mint a first connection.");
        const DeviceParameterQueryFilter firstFilter{firstConnection.toStdString(), "Device", ""};
        std::optional<DeviceParameterQueryPage> firstPage;
        if (query) {
            const auto admission = query->requestParameterPage(firstFilter, std::nullopt,
                [&](DeviceParameterQueryPage page) { firstPage = std::move(page); });
            require(admission.error == Error::None && waitFor([&] { return firstPage.has_value(); })
                        && firstPage->result.error == Error::None && firstPage->continuation.has_value(),
                "The reconnect fixture must return a continuation page.");
        }
        fake::opened = false;
        fake::status(heliotis::HeliotisC4Device::Status::Connection, false);
        fake::opened = true;
        fake::status(heliotis::HeliotisC4Device::Status::Connection, true);
        const QString secondConnection = controller.connectionId();
        require(!secondConnection.isEmpty() && secondConnection != firstConnection,
                "Reconnect must mint a different connection generation.");
        if (query && firstPage && firstPage->continuation) {
            const auto oldRevision = firstPage->revision;
            const auto oldContinuation = *firstPage->continuation;
            std::optional<DeviceParameterQueryPage> refusedPage;
            auto admission = query->requestParameterPage(firstFilter, oldContinuation,
                [&](DeviceParameterQueryPage page) { refusedPage = std::move(page); });
            require(admission.error == Error::Conflict && !refusedPage,
                "An old-connection filter and continuation must be refused after reconnect.");
            const DeviceParameterQueryFilter secondFilter{secondConnection.toStdString(), "Device", ""};
            auto stale = oldContinuation;
            stale.filter = secondFilter;
            admission = query->requestParameterPage(secondFilter, stale,
                [&](DeviceParameterQueryPage page) { refusedPage = std::move(page); });
            require(admission.error == Error::Conflict && !refusedPage,
                "A reconnected filter carrying the old revision must be refused.");
            std::optional<DeviceParameterQueryPage> fresh;
            admission = query->requestParameterPage(secondFilter, std::nullopt,
                [&](DeviceParameterQueryPage page) { fresh = std::move(page); });
            require(admission.error == Error::None && waitFor([&] { return fresh.has_value(); })
                        && fresh->result.error == Error::None && fresh->revision != 0
                        && fresh->connectionId == secondFilter.connectionId
                        && fresh->revision != oldRevision && fresh->continuation.has_value(),
                "A fresh query after reconnect must publish a new coherent inventory revision.");
        }
        fake::opened = false;
        fake::status(heliotis::HeliotisC4Device::Status::Connection, false);
        if (query) {
            std::optional<DeviceParameterQueryPage> refusedPage;
            const auto admission = query->requestParameterPage(
                {secondConnection.toStdString(), "Device", ""}, std::nullopt,
                [&](DeviceParameterQueryPage page) { refusedPage = std::move(page); });
            require(admission.error == Error::Disconnected && !refusedPage,
                "A query on a disconnected source must be refused at admission.");
        }
        fake::features = savedFeatures;
        fake::acquiring = false;
    }
    {
        // An accepted query completes once before controller destruction finishes.
        const auto savedFeatures = fake::features;
        std::atomic<int> completions{0};
        std::atomic<bool> delivered{false};
        {
            heliotis::HeliotisC4Device device(nullptr);
            HeliotisC4SourceController controller(&device);
            auto* query = qobject_cast<IDeviceParameterQuery*>(&controller);
            heliotis::FeatureDescriptor single = feature("TeardownParam", heliotis::FeatureType::Integer, "1");
            fake::features = {single};
            fake::readFeaturesDelayMs.store(200);
            fake::opened = true;
            fake::status(heliotis::HeliotisC4Device::Status::Connection, true);
            const std::string connection = controller.connectionId().toStdString();
            if (query) {
                const auto admission = query->requestParameterPage({connection, "Device", ""},
                    std::nullopt, [&](DeviceParameterQueryPage page) {
                        delivered.store(page.result.error == DeviceParameterError::None
                            && page.parameters.size() == 1U);
                        completions.fetch_add(1);
                    });
                require(admission.error == Error::None,
                    "A query must be admitted before controller teardown.");
            }
        }
        require(completions.load() == 1 && delivered.load(),
            "An accepted query must complete once with its copied page before destruction finishes.");
        fake::readFeaturesDelayMs.store(0);
        fake::features = savedFeatures;
        fake::opened = false;
        fake::acquiring = false;
    }
    {
        // A saturated inventory revision must fail closed without wrapping or resetting.
        const auto savedFeatures = fake::features;
        heliotis::HeliotisC4Device device(nullptr);
        HeliotisC4SourceController controller(&device);
        auto* query = qobject_cast<IDeviceParameterQuery*>(&controller);
        heliotis::FeatureDescriptor single = feature("WrapParam", heliotis::FeatureType::Integer, "1");
        fake::features = {single};
        fake::opened = true;
        fake::status(heliotis::HeliotisC4Device::Status::Connection, true);
        const std::string connection = controller.connectionId().toStdString();
        const DeviceParameterQueryFilter filter{connection, "Device", ""};
        std::optional<DeviceParameterQueryPage> empty;
        if (query) {
            const auto admission = query->requestParameterPage({connection, "Device", "Missing"},
                std::nullopt, [&](DeviceParameterQueryPage page) { empty = std::move(page); });
            require(admission.error == Error::None && waitFor([&] { return empty.has_value(); })
                        && empty->result.error == Error::None && empty->parameters.empty()
                        && empty->revision != 0 && !empty->continuation,
                "An initial empty query must still succeed.");
        }
        HeliotisC4SourceControllerTestAccess::setInventoryRevision(controller,
            std::numeric_limits<std::uint64_t>::max() - 1, false);
        for (auto& candidate : fake::features)
            if (candidate.displayName == "WrapParam") candidate.valueText = "2";
        // A value-only change needs no new inventory revision, so it succeeds at
        // the boundary revision with only the leaf revision advancing.
        std::optional<DeviceParameterQueryPage> valueOnlyPage;
        if (query) {
            const auto admission = query->requestParameterPage(filter, std::nullopt,
                [&](DeviceParameterQueryPage page) { valueOnlyPage = std::move(page); });
            require(admission.error == Error::None && waitFor([&] { return valueOnlyPage.has_value(); })
                        && valueOnlyPage->result.error == Error::None
                        && valueOnlyPage->revision == std::numeric_limits<std::uint64_t>::max() - 1
                        && valueOnlyPage->parameters.size() == 1,
                "A value-only change at the revision boundary must keep the inventory revision.");
            const auto wrapParam = findParameter(valueOnlyPage->parameters, "WrapParam");
            require(wrapParam && wrapParam->value == DeviceParameterValue{std::int64_t{2}},
                "The boundary page must carry the changed leaf value.");
        }
        // Adding a target needs a new inventory revision, which exhausts the counter.
        fake::features.push_back(feature("WrapParam2", heliotis::FeatureType::Integer, "1"));
        std::optional<DeviceParameterQueryPage> exhaustedPage;
        if (query) {
            const auto admission = query->requestParameterPage(filter, std::nullopt,
                [&](DeviceParameterQueryPage page) { exhaustedPage = std::move(page); });
            require(admission.error == Error::None && waitFor([&] { return exhaustedPage.has_value(); })
                        && exhaustedPage->result.error == Error::BackendFailure
                        && exhaustedPage->parameters.empty() && !exhaustedPage->continuation,
                "An inventory revision overflow must fail closed with BackendFailure.");
        }
        require(HeliotisC4SourceControllerTestAccess::inventoryRevision(controller)
                    == std::numeric_limits<std::uint64_t>::max(),
            "The exhausted inventory revision must not wrap to one.");
        if (query) {
            bool called = false;
            require(query->requestParameterPage(filter, std::nullopt,
                        [&](DeviceParameterQueryPage) { called = true; }).error
                        == Error::BackendFailure && !called,
                "Repeated queries after revision exhaustion must fail closed at admission.");
            fake::opened = false;
            fake::status(heliotis::HeliotisC4Device::Status::Connection, false);
            fake::opened = true;
            fake::status(heliotis::HeliotisC4Device::Status::Connection, true);
            const std::string reconnected = controller.connectionId().toStdString();
            require(query->requestParameterPage({reconnected, "Device", ""}, std::nullopt,
                        [&](DeviceParameterQueryPage) { called = true; }).error
                        == Error::BackendFailure && !called,
                "Reconnect must not reset or reuse an exhausted inventory revision.");
            require(HeliotisC4SourceControllerTestAccess::inventoryRevision(controller)
                        == std::numeric_limits<std::uint64_t>::max(),
                "Reconnect must preserve the exhausted inventory revision.");
            HeliotisC4SourceControllerTestAccess::setInventoryRevision(controller,
                std::numeric_limits<std::uint64_t>::max(), false);
            require(query->requestParameterPage({reconnected, "Device", ""}, std::nullopt,
                        [&](DeviceParameterQueryPage) { called = true; }).error
                        == Error::BackendFailure && !called,
                "A maximum revision must fail closed at query admission.");
        }
        fake::opened = false;
        fake::status(heliotis::HeliotisC4Device::Status::Connection, false);
        fake::features = savedFeatures;
        fake::acquiring = false;
    }
    {
        heliotis::HeliotisC4Device device(nullptr);
        HeliotisC4SourceController controller(&device);
        controller.setFrameContextSource(std::make_shared<GraphicsLocalFrameContextSource>());
        AbstractSourceController& callable = controller;
        controller.start();
        require(callable.sourceRuntimeDiagnostics(0)->grabbing, "An armed source reports grabbing without a widget.");
        require(callable.sourceRuntimeDiagnostics(0)->failed == 0, "Trigger waits do not add failed frames.");
        fake::frame(heliotis::Frame{});
        require(callable.sourceRuntimeDiagnostics(0)->failed == 1, "A conversion failure reaches the source query.");
        heliotis::Frame frame;
        frame.parts = {{heliotis::FramePartKind::Range, "Range", "Mono16", 1, 1, 16,
                        std::vector<std::uint16_t>{42U}}};
        fake::frame(heliotis::Frame(frame));
        require(callable.sourceRuntimeDiagnostics(0)->delivered == 0, "No consumer means no source delivery.");
        controller.setFrameConsumer([](DeviceFrame&&, unsigned) {});
        fake::frame(heliotis::Frame(frame));
        require(callable.sourceRuntimeDiagnostics(0)->delivered == 1, "A successful consumer reaches the source query.");
        controller.setFrameConsumer([](DeviceFrame&&, unsigned) { throw std::runtime_error("consumer failure"); });
        fake::frame(heliotis::Frame(frame));
        const auto failed = callable.sourceRuntimeDiagnostics(0);
        require(failed->delivered == 1 && failed->failed == 2, "A failed consumer increments only failures.");
        fake::acquiring = false;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
        const auto stopped = callable.sourceRuntimeDiagnostics(0);
        require(!stopped->grabbing && stopped->delivered == 1 && stopped->failed == 2,
                "Stopped counters remain observable.");
        auto oldRun = fake::frame;
        controller.start();
        oldRun(heliotis::Frame(frame));
        require(callable.sourceRuntimeDiagnostics(0)->delivered == 0 && callable.sourceRuntimeDiagnostics(0)->failed == 0,
                "A new run resets diagnostics.");
        require(!callable.sourceRuntimeDiagnostics(9), "Unknown source indices are unsupported.");
        fake::acquiring = false;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
    }
    {
        // A reentrant clear must keep the entered consumer's captures alive until it returns.
        CallbackLifetimeProbe probe;
        heliotis::HeliotisC4Device device(nullptr);
        HeliotisC4SourceController controller(&device);
        controller.setFrameContextSource(std::make_shared<GraphicsLocalFrameContextSource>());
        heliotis::Frame frame;
        frame.parts = {{heliotis::FramePartKind::Range, "Range", "Mono16", 1, 1, 16,
                        std::vector<std::uint16_t>{42U}}};
        probe.oldAction = CallbackLifetimeProbe::OldAction::ClearReentrantly;
        probe.controller = &controller;
        auto sentinel = std::make_shared<LifetimeSentinel>(&probe.oldLifetimeEnds);
        probe.oldSentinel = sentinel;
        controller.setFrameConsumer([&probe, sentinel](DeviceFrame&&, unsigned) {
            (void)sentinel;
            probe.oldConsumer();
        });
        sentinel.reset();
        require(!probe.oldSentinel.expired(), "The controller must retain an installed frame consumer.");
        controller.start();
        const bool armed = controller.isGrabbing();
        require(armed, "The consumer lifetime fixture must arm a Live run.");
        if (armed) {
            fake::frame(heliotis::Frame(frame));
            require(probe.oldCalls.load() == 1, "The installed consumer must receive the first frame.");
            require(probe.aliveAfterReentrantClear.load(),
                    "A reentrant clear destroyed the entered consumer's captures before it returned.");
            require(probe.oldSentinel.expired() && probe.oldLifetimeEnds.load() == 1,
                    "The cleared consumer must be released after the invocation returns.");

            fake::frame(heliotis::Frame(frame));
            require(probe.oldCalls.load() == 1 && probe.newCalls.load() == 0,
                    "A cleared frame consumer slot must deliver nothing.");

            controller.setFrameConsumer([&probe](DeviceFrame&&, unsigned sourceIndex) {
                probe.newConsumer(sourceIndex);
            });
            fake::frame(heliotis::Frame(frame));
            require(probe.newCalls.load() == 1 && probe.lastSourceIndex.load() == 0U
                        && probe.oldCalls.load() == 1,
                    "A replacement consumer must receive subsequent frames with source index zero.");

            controller.stop();
            fake::frame(heliotis::Frame(frame));
            require(probe.newCalls.load() == 1 && !controller.isGrabbing(),
                    "Stopping the run must end frame delivery without invoking the cleared slot.");
        }
        fake::acquiring = false;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
    }
    {
        // Replacing a consumer while an invocation is retained must neither destroy that
        // invocation's captures nor wait for it, and the replacement owns later frames.
        CallbackLifetimeProbe probe;
        heliotis::HeliotisC4Device device(nullptr);
        HeliotisC4SourceController controller(&device);
        controller.setFrameContextSource(std::make_shared<GraphicsLocalFrameContextSource>());
        heliotis::Frame frame;
        frame.parts = {{heliotis::FramePartKind::Range, "Range", "Mono16", 1, 1, 16,
                        std::vector<std::uint16_t>{42U}}};
        probe.oldAction = CallbackLifetimeProbe::OldAction::BlockUntilReleased;
        auto sentinel = std::make_shared<LifetimeSentinel>(&probe.oldLifetimeEnds);
        probe.oldSentinel = sentinel;
        controller.setFrameConsumer([&probe, sentinel](DeviceFrame&&, unsigned) {
            (void)sentinel;
            probe.oldConsumer();
        });
        sentinel.reset();
        controller.start();
        const bool armed = controller.isGrabbing();
        require(armed, "The overlapping consumer fixture must arm a Live run.");
        bool entered = false;
        std::atomic<bool> setterDone{false};
        std::thread inFlight;
        std::thread setter;
        bool setterReturned = false;
        bool aliveBeforeRelease = false;
        if (armed) {
            inFlight = std::thread([&frame] { fake::frame(heliotis::Frame(frame)); });
            entered = probe.waitEntered(std::chrono::milliseconds(5000));
            if (entered) {
                setter = std::thread([&controller, &probe, &setterDone] {
                    controller.setFrameConsumer([&probe](DeviceFrame&&, unsigned sourceIndex) {
                        probe.newConsumer(sourceIndex);
                    });
                    setterDone.store(true, std::memory_order_release);
                });
                setterReturned = waitUntil([&setterDone] {
                    return setterDone.load(std::memory_order_acquire);
                }, std::chrono::milliseconds(2000));
                aliveBeforeRelease = !probe.oldSentinel.expired();
            }
        }
        probe.release();
        if (setter.joinable()) setter.join();
        if (inFlight.joinable()) inFlight.join();
        require(entered, "The scripted frame never entered the installed consumer.");
        require(setterReturned, "Replacing the frame consumer waited for an in-flight invocation.");
        require(aliveBeforeRelease,
                "Replacing the frame consumer destroyed the in-flight invocation's captures.");
        require(!probe.timedOut, "The blocked consumer did not resume before its deadline.");
        require(probe.oldCalls.load() == 1 && probe.newCalls.load() == 0,
                "The retained consumer and the replacement must not both receive the in-flight frame.");
        require(probe.oldSentinel.expired() && probe.oldLifetimeEnds.load() == 1,
                "The replaced consumer must be released once its invocation returns.");
        if (armed) {
            fake::frame(heliotis::Frame(frame));
            require(probe.newCalls.load() == 1 && probe.lastSourceIndex.load() == 0U
                        && probe.oldCalls.load() == 1,
                    "The replacement consumer must receive frames after the retained invocation returns.");
        }
        fake::acquiring = false;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
    }
    {
        // The owner sink is detail-independent: Single reports every observed
        // failure, while Live keeps the first and every 100th per acquisition.
        heliotis::HeliotisC4Device device(nullptr);
        observedRanges.clear();
        HeliotisC4SourceController controller(&device, nullptr, rememberRange, nullptr);
        controller.setFrameContextSource(std::make_shared<GraphicsLocalFrameContextSource>());
        controller.start();
        heliotis::Frame rejected;
        rejected.sequence = 1;
        rejected.parts = {{heliotis::FramePartKind::Range, "Range", "Mono16", 2, 2, 16,
                           std::vector<std::uint16_t>{}}};
        fake::frame(heliotis::Frame(rejected));
        require(observedRanges.size() == 1U
                    && observedRanges.front().reason == DeviceRangeRejection::MissingRange
                    && observedRanges.front().frameSequence == 1U
                    && !observedRanges.front().rangeRetained
                    && !observedRanges.front().imageRetained,
                "A Live run must report the first range rejection with fixed evidence.");
        for (unsigned frame = 2; frame < 100; ++frame) {
            rejected.sequence = frame;
            fake::frame(heliotis::Frame(rejected));
        }
        require(observedRanges.size() == 1U,
                "A Live run must coalesce intermediate failures of the same reason.");
        rejected.sequence = 100;
        fake::frame(heliotis::Frame(rejected));
        require(observedRanges.size() == 2U && observedRanges.back().frameSequence == 100U,
                "A Live run must report every 100th failure of a reason.");
        fake::acquiring = false;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);

        // A new acquisition resets the per-reason counts.
        controller.start();
        rejected.sequence = 101;
        fake::frame(heliotis::Frame(rejected));
        require(observedRanges.size() == 3U && observedRanges.back().frameSequence == 101U,
                "A new Live acquisition must report its first failure again.");
        fake::acquiring = false;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);

        // Single reports every failure without coalescing.
        require(controller.grabOne(), "A Single run must be admitted.");
        for (unsigned frame = 102; frame < 105; ++frame) {
            rejected.sequence = frame;
            fake::frame(heliotis::Frame(rejected));
        }
        require(observedRanges.size() == 6U && observedRanges.back().frameSequence == 104U,
                "A Single run must report every observed failure.");
        fake::acquiring = false;
        fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
    }
    {
        // A Live frame dropped by the host source reports its own reason once per run: a capacity
        // drop is a capacity failure, not a refusal.
        struct Case { GraphicsFrameError error; const char* text; const char* other; };
        const Case cases[] = {
            {GraphicsFrameError::Capacity, "exceeds the host capacity", "class refused"},
            {GraphicsFrameError::ClassRefused, "class refused by host", "exceeds the host capacity"},
        };
        heliotis::Frame liveFrame;
        liveFrame.parts = {{heliotis::FramePartKind::Range, "Range", "Mono16", 1, 1, 16,
                            std::vector<std::uint16_t>{42U}}};
        for (const Case& drop : cases) {
            heliotis::HeliotisC4Device device(nullptr);
            HeliotisC4SourceController controller(&device, nullptr);
            std::vector<QString> errors;
            QObject::connect(&controller, &HeliotisC4SourceController::acquisitionError, &controller,
                [&errors](const QString& message) { errors.push_back(message); });
            controller.setFrameContextSource(std::make_shared<RefusingContextSource>(drop.error));
            controller.start();
            for (int frame = 0; frame < 3; ++frame) fake::frame(heliotis::Frame(liveFrame));
            require(waitFor([&] { return !errors.empty(); }),
                    "A Live frame dropped by the host source must surface a failure.");
            require(errors.size() == 1U && errors.front().contains(QString::fromLatin1(drop.text))
                        && !errors.front().contains(QString::fromLatin1(drop.other)),
                    "A Live drop must name its own storage reason once per run.");
            fake::acquiring = false;
            fake::status(heliotis::HeliotisC4Device::Status::Acquisition, false);
        }
    }
    if (failures == 0) std::cout << "Heliotis device lifecycle and parameter contracts passed.\n";
    return failures == 0 ? 0 : 1;
}
