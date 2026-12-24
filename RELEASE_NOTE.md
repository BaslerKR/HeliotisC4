# HeliotisC4 Release Note

## Unreleased

- Give each frame the number of the device (`ChunkFrameID`) instead of a number counted by Playground.

- Report a device that stops answering as lost, also while a Live waits for an external trigger. The vendor library has no such notice, so the device's timestamp register is read every two seconds.

- Invalidate the points that are missing from a truncated part. Range, intensity and confidence of a short frame get their mask; before, the zero-filled points counted as measured heights.

- Show the serial number of a found device and claim the camera by it, so that Playground does not let a second plugin open it. Frames name the camera vendor, model and serial number.

- Write the module's messages to the Playground log and drop the trace output that never reached the user.

- Mark a height map as a pixel grid unless its output is rectified. It also carried X/Y scales that are not a number, which a `GraphicsFrame` refuses.

- Port the plugin to the Playground Plugin SDK v1. The device panel now uses the standard presentation, captured frames carry their device frame number and timestamp, and the package declares its C4Utility subtitle and runtime location.

- Implement `IDeviceParameterQuery/1.0` with exact live-connection, case-sensitive scope and optional exact name filtering, stable bounded pages, lightweight ordered inventory exact-target keys that invalidate on exact-target, selector, order or reconnect changes (descriptor-only changes advance only the leaf revision) without a second descriptor inventory, exact-end continuation refusal, and fail-closed `BackendFailure` when the nonzero revision is exhausted without wrapping or reuse.

- Publish checked immutable capture metadata and the matching revision-2 package-scoped frame field dictionary on each DeviceFrame: preserve native ChunkFrameID, ChunkTimestamp and the acquisition sequence with the correct multipart capture, omit absent native facts, retain valid zero, and keep existing frameSeq and sourceIndex semantics.

- Deliver the frame payload and producer sequence through DeviceFrame in the device adapter. Retain an active frame callback until it returns when the consumer is cleared or replaced.

- Remove the retired feature widget's unused settings-path storage while keeping the optional settings receiver.

- Remove the retired widget's unused feature-mutation task and watcher. Parameter writes and commands still use the typed source controller.

- Avoid copying the queued panel sample and the previous snapshot when publishing observations.

- Share the sample age calculation between the visible label and its accessible description, and derive the fill and border of each indicator together.

- Test that failed Light calls report known readbacks without claiming a successful write.

- Share the graphics allocation fixture between adapter and stream tests and check actual allocator calls on successful and refused frame requests.

- Compose the full device panel from the Host `Playground.DevicePanel` `SinglePanel` instead of the package-local V3 panel copy: delete the local editor/glyph control copies and unused glyph assets, read theme from `Playground.UI` instead of the bridge `theme` copy, and keep only the outlined observation section as package-owned panel content. Stage Init and the Light switch render through the generic declared-actions row with the package glyphs supplied by the Host; panel behavior and the pending physical H8 acceptance are unchanged.

- Add the motion-only `heliotis-c4.stage-init` toolbar action (explicit confirm, no profile reset, not cancellable) beside the unchanged full-profile `heliotis-c4.init`, and the `heliotis-c4.light` switch action that flips `UserOutputValue` only inside a validated `LightController0`/`UserOutput0` route transaction with readback. Requires Core with `IDeviceObservationControl/1.0` for the panel switch state.
- Publish one bounded 1 s compact observation (stage state, position, currently selected `DeviceTemperature` sensor, selector statuses and light) through `IDeviceObservationControl/1.0`, serialized on the existing device locks, suspended and marked stale while acquisition or explicit work runs, and cleared on disconnect. Units come only from live feature descriptions; unsupported sensors/features are hidden. Physical H8 acceptance of the new panel state is still pending.
- Implement `IDeviceRuntime::requestDeviceTargets` from the retained device discovery, so reading the device catalog no longer creates a C4 device handle. Requires Core with the session-free catalog read in `IDeviceRuntime/8.0`.

- Discover and load the C4Utility runtime on Linux x64 (`c4hdl/linux64-x64`, `libC4HdlC.so` and the `gcc48` GenICam libraries), including plugin runtime staging and `PLAYGROUND_PLUGIN_MODULE_LINUX`, while keeping the Windows package layout unchanged.

- Convert C4Utility filesystem paths to QString through UTF-16 so a non-ASCII Windows runtime root keeps a usable Diaphus producer path.

- Fit frame data into the GraphicsEngine format instead of rejecting it: a short part keeps its declared shape with a zero-filled tail, extra samples are ignored, mismatching or unnamed-format parts publish as their own image or raw Mono8 bytes, and one bad part no longer removes another. Every deviation is counted in a fixed-capacity per-frame record forwarded through `IDeviceRangeDiagnostics/1.0`, and a Single whose frame the host source dropped completes at once with a failure naming the storage reason.
- Drop a frame refused by the frame context (ClassRefused or Capacity) without latching a refusal so the run continues and the next frame asks again, and skip only the image or range whose size overflows the frame total while recording it.
- Admit each Heliotis frame through an injected whole-frame context, with acquisition fencing and explicit credit drop and refusal handling.

- Drop the removed `GraphicsRangeFrameWriterFailure::MisalignedStorage` case and the unreachable `StorageMisaligned` range rejection in `HeliotisC4GraphicsFrameAdapter` and adopt `DevicePluginSessionCapability::GraphicsViewer`.

- Publish immutable GraphicsFrame handles and write image and range spans directly into planned host storage with `frameStoragePlanContext` and the P1 frame builder.

- Plan the H8 range and every integer intensity image of a frame as one frame-storage request through the Playground `IFrameStorageProvider::acquireFrame()` contract, so the whole frame is written once into one worker slot, published in place, and admitted once. A refused storage plan drops the whole frame once instead of retrying the range and each image separately. Requires the Playground frame-storage interface version 2.0.

- Reset range and intensity rejection outputs for each conversion so reused outputs cannot carry a previous frame's evidence.

- Publish the first observed range and integer intensity assembly rejection through the optional `IDeviceRangeDiagnostics/1.0` and `IDeviceImageDiagnostics/1.0` sinks with fixed numeric fields and part/sequence identity. A non-empty typed range reports a sample-count mismatch while keeping any usable raw preview or intensity image. Optional omissions, missing calibration alone, floating intensity and unrequested components stay silent. Single reports every failure and Live the first plus every 100th per reason per acquisition, independent of device details.

- Declare device panel presentation in package session metadata.

- Declare the Init action as omitted from the device panel's action row, since the flow starts from its own confirmation prompt; the tool, its availability and its confirmation are unchanged.
- Ship the package icon from this repository (`C++/Utility/PlaygroundAdapter/Package/icon.png`) instead of the SDK-installed Resources brand asset. Include `DeviceRuntime/Contract/DevicePluginSession.h` from the contract include root; the SDK no longer installs a `PlaygroundWidget` header path or vendor icons.

- Migrate to the widget-free device runtime ABI: the plugin retains its discovery result and `createSession` no longer takes an opaque `QVariantMap`, and the session drops its `createDockWidgets` override.

- Ship a widget-free package. Delete `QHeliotisC4Widget`, `HeliotisC4ControlUi`, `HeliotisC4FeatureTree`, `HeliotisC4Presentation`, the widget test and the `Utility/Qt` tree. `HeliotisC4Plugin` derives from `QObject` and `IDeviceRuntime` instead of the widget template, and its session creates no dock. The package target links `Playground::DeviceRuntimeContract`, the adapter and Qt Core/Concurrent only; it links no Qt Widgets, Resources widget/dialog library or OpenGL.

- Build against the widget-free device runtime SDK: the contract target is `Playground::DeviceRuntimeContract`, headers live under `DeviceRuntime/Contract`, and the interface is `IDeviceRuntime`.

- Drop favourites saved by the retired widget: panel item identity changed from the SDK feature name to `scope/name`, so those entries cannot match. The Host panel applies its package-level default `Plugins/heliotis-c4/Favorites`; there is no migration or legacy-key declaration.

- Keep the widget's non-presentation behavior in the session: acquisition errors always route through the session (including the during-disconnect and after-disconnect cases), a reconnect-required error latches acquisition as unavailable until a new connection, and a session-owned timer keeps sampling runtime diagnostics and logging periodic totals.

- Declare `heliotis-c4.init` as a module action with a semantic presentation, a typed confirm prompt carrying the stage-move warning, one progress step, cooperative cancellation through the device initialization request (including a request accepted before the worker starts), and an explicit refusal while acquisition is armed or no device is connected. The tool call uses the same session path.

- Publish the parameter category tree, visibility and preferred editor in every descriptor, and implement bounded snapshot-plus-delta change subscriptions with an explicit resync snapshot on overflow and a terminal change on disconnect. Post-stop re-observation publishes the device's current writability instead of a cached locked state.

- Issue the device software trigger inside `requestSingle` when the armed route needs one, so the API Single action completes after a delivered frame without a separate trigger call.

- Host the package in Playground's device worker. Discovery, connect, Single/Live arm, stop and disconnect complete on the session without a Qt widget; the Host device panel presents the same flows.

- Publish the observed inactive acquisition state when an arm is refused, so a worker Host replaces its optimistic `source.start` with the module's observation.

- Deliver H8 range data through the GraphicsEngine range writer into Playground shared frame storage. Z, X/Y, masks, intensity, confidence and raw channels are written once into provided storage; an empty result drops the range.

- Cover the headless session lifecycle with a link-time device fake and check every converted range, intensity and confidence field with exactly one provided-storage acquire per converted payload.

## v0.4.0 (2026-11-14)

- Require Playground 0.7.0 or later; this package uses the frame storage interface introduced in that release.

- Deliver intensity images directly into Playground's shared frame storage, so image consumers can reuse each frame without an extra copy. An image is skipped when Playground cannot provide storage; range data is unchanged.

## v0.3.0 (2026-11-13)

- Require Playground 0.6.6 or later; this package uses the device plugin interface introduced in that release.

- Keep acquisition-start and producer-diagnostics API documentation attached to their respective declarations.

- Add per-run conversion/delivery failure diagnostics and Live-only FPS/failure bubbles, with the same counters available through the source diagnostics query. Trigger waits do not count as failures.

- Connect, disconnect, discover and acquire through Playground's standard device connection tools, which use the same arguments and results for every device: connect takes a target id and returns a connection id that later calls use. Device and interface names are listed as descriptive target attributes. Builds against Plugin SDK 0.2 and requires a Playground release with the standard device connection interface.
- Declare what kind of data each automation tool returns, so Playground can limit what connected assistants receive. Requires a Playground release with the updated automation interface; earlier releases do not list this package's automation tools.
- Take the binary display name from the package definition.

## v0.2.2 (2026-10-29)

- Show the next Live grab command with cameras/stop artwork in all pointer and focus states, and keep its tooltip and accessible name synchronized with acquisition state.

- Connect icons name the current state (`disconnected`/`connect`); a consumer theme can preview the other state on hover.

- Declare semantic layout, device-panel and action-density scopes through Qt properties; preserve independent plain-Qt builds without a theme dependency.

- Share the SDK-independent Qt control composition between the runtime widget and isolated presentation consumers.

- Publish each integer intensity-class part as a Mono8/Mono16 image in the same `0:0` cohort as the range, so image consumers such as the script `get().image()` input and the 2D viewer receive frames. Resource ids follow the GenTL adapter scheme (`range.0:0.<part>`, `image.0:0.<part>`); floating intensity parts remain range channels.

- Own the feature browser as `HeliotisC4FeatureTree` on the shared `SearchableTreeWidget`, so the host no longer attaches a second, deferred geometry controller to the tree and one owner computes its scroll range synchronously, as for OneGen. Favorites are keyed by SDK feature name, stored in the host INI under `Plugins/HeliotisC4/Favorites/Features` through `IDevicePluginSettings`, and survive rebuilds, category changes and other devices.

- Read SDK integer and float bounds and increments into feature descriptors; numeric editors validate syntax, describe the bounds, and keep an in-progress edit across value refreshes. Editors destroyed during a rebuild no longer emit a write.

- Declare `IToolProvider` and `IDeviceParameterControl` on `HeliotisC4SourceController`. Device tools (`device.targets`, `device.connection`, `device.discover`, `device.connect`, `device.disconnect`, `device.single`, `device.live-start`, `device.live-stop`) reuse the session's GUI flows, and typed parameter inventory, read, write and execute use the module feature channel with connection generations, revisions, bounds validation and readback. While armed, only `TriggerSoftware` is admitted, without presenting it as a feature change in the panel.

- Require Core 0.6.0, which first provides `IToolProvider/1.0` and `IDeviceParameterControl/1.0`.

- Favorites saved under the previous host-attached browser key are not migrated.

## v0.2.1 (2026-10-20)

- Match the initialization control to the shared neutral settings icon.

- Use the neutral Heliotis artwork for the package icon.

- Use the shared connect and disconnect artwork for connection controls.

- Use the shared refresh, single-grab, live, and stop glyphs on the device toolbar.

- Publish the independently built device package with installed SDK validation.

- Document explicit Release-only installed SDK configuration.
- Build the standalone device plugin against an installed consumer SDK and stage its module-owned runtime package.

## v0.2.0 (2026-10-08)

- Report acquisition lifecycle to consumers and retain opt-in stopped-device feature snapshots at the current selector state; expose parameter requests and operation outcomes through diagnostics without changing capture policy.

- Show an organized H8 range as a PixelGrid height map when Scan3d XY calibration is absent, so Surface3D is available without inventing a pitch.

- Declare the C4Utility subtitle and heliInspect H8 acquisition summary in package metadata.

- Publish range output through the identified GraphicsFrame resource collection contract.

## v0.1.4

- Stop writing a 1 µm preview pitch into CalibratedC PixelGrid `xScale`; keep physical Z and unused non-finite X/Y scales.
- Limit the control statusbar to Idle, Connected, and Live; route operation messages to application logs.

- Publish the Heliotis controls through the generic host-managed plugin dock contract.

- Link `HeliotisC4Plugin` only through `HeliotisC4::QtWidget` and `HeliotisC4::PlaygroundAdapter` so the core static library is not passed twice to the linker.

- Require ABI / Qt IID 5.0 and recompilation; older packages are rejected. Declare immutable GraphicsEngine + Script Editor capabilities directly on the session.

- Fix the hardware-free stream regression test's device and stream includes.
- Link `Playground::DeviceRuntimeContract` for the `IDeviceRuntime` MODULE.
- Own package identity in `C++/Utility/PlaygroundAdapter/Package/Package.cmake`; the host emits `plugin.json` from `DeviceRuntime.h`.
- Keep the session source controller in `C++/Utility/PlaygroundAdapter/Source` as `HeliotisC4SourceController`.
- Declare the Playground plugin runtime payload from this module; the host copies it into the package.
- Move the GraphicsFrame stream/adapter into `Utility/PlaygroundAdapter` as `HeliotisC4::PlaygroundAdapter`.
- Keep `HeliotisGraphicsFrameStream.h` on the SDK-neutral frame contract; C4Utility headers stay in the stream translation unit.
- Publish GraphicsFrame through `HeliotisGraphicsFrameStream`; the converter header stays in the adapter translation unit.

- Notify consumers of raw frame receipt before conversion, including frames that cannot be converted.
- Drain in-flight GraphicsFrame adapter callbacks before stream destruction and keep teardown non-throwing.
- Move SDK acquisition callback conversion into the module adapter stream; the parent receives only owned GraphicsFrame values.
- Keep the GraphicsFrame adapter target independent of Qt GUI.
- Align the adapter regression test with the public `convertFrame` entry point.
- Route Heliotis 3D handoff through the host-owned `GraphicsFrame` payload contract.
- Keep the feature-tree viewport in place across post-write snapshot refreshes: update existing editors when identity, types, and enum lists are unchanged, and restore expansion, selection, and the top-visible anchor when selector writes add or remove nodes.
- Preserve every structurally valid multipart buffer even when `ChunkPartType` is missing or unknown, and show the first unclassified part as a raw preview until semantic mapping is available.
- Treat pixel-format metadata as a type hint: probe the SDK's typed data getters when it is missing or unsupported, keep only an unambiguous storage type, and isolate an uncopyable part without discarding other copied parts.
- Use the actual positive, sample-aligned byte count returned by a successful data copy; metadata geometry remains a warning-level shape hint when the copied sample count differs.
- Fall back from invalid Scan3d geometry, non-finite Range scaling, oversized dimensions, or an unusable typed Range part to the first displayable raw part while keeping the single `RangeFrame` host contract.
- Treat unusable part dimensions as a warning: recover the data sample count through the C API size probe and show it as a one-row raw preview when possible.
- Preserve multipart payload names such as Range, Reflectance, Amplitude, and Intensity as semantic field metadata, and keep finite validity independent for auxiliary channels.
- Keep expected stage/external-gated acquisition trigger diagnostics at informational log level while preserving the condition and guidance.
- Present all feature metadata in one connected-device tree instead of separate Device and Motion tabs.
- Remove the heuristic Device/Motion classification from the SDK-neutral feature contract.
- Add a connected-device root to the feature trees, expand only that root initially, and keep category parents collapsed while preserving tree state across refreshes.
- Keep the complete C4Utility acquisition lifecycle on one dedicated worker thread: worker-owned SDK start, software trigger, buffer receive/release, stop, and feature restoration now match the vendor sample's thread ownership while callers wait only for the arm handshake.
- Match the vendor H8 acquisition order by issuing exactly one `FrameStart` software command per request, including the `RecordingStart=On/Stage` route, before waiting for its buffer.
- Match the working vendor H8 C sample's software receive sequence: pin `TriggerSelector=FrameStart` before SDK start, perform no feature access after start and before an accepted request, and follow each `TriggerSoftware` immediately with one uninterrupted ten-second `C4Dev_getBuffer()`. This removes both the extra per-command selector write and the post-start `FrameTriggerWait` polling that are absent from the sample while preserving post-timeout diagnostics and cursor restoration.
- Preserve the device's `AcquisitionStart` trigger state instead of normalizing it during Init or StageInit.
- Terminate and disarm a software-trigger arm after its one buffer timeout so stale requests cannot block later Single or Live captures; preserve and report non-unit trigger divider/multiplier presets without host-side interpretation, and log device identity, calculated recording/motion values, exact command/buffer codes, post-wait acquisition/transfer/stage state, and a derived stall-stage diagnosis without treating a terminal FrameTriggerWait snapshot as proof that the earlier command was not consumed.
- Restore Single and Live controls after a successful feature write completes its nested feature-tree refresh and cover the ordering with a widget regression test.
- Treat disconnect as an acquisition UI session boundary: clear the Single stop icon, Live toggle, software-trigger pending state, and stale mode flags before reconnect, and ignore late worker state after the device is disconnected.
- Keep the integrated connection open-only: preserve the existing capture preset and do not initialize motion or execute StageInit during connect. The explicit Init action remains the path that applies the default H8 capture profile and initializes the stage.
- Expand the explicit Init action to apply the C4Utility H8 capture profile, including canonical `RecordingStart=On/Stage` and `FrameStart=On/Software` routing, before refreshing feature state.
- Reset explicit Init to the complete C4Utility h8SurfSimple defaults, including encoder and scan-motion values, log their final readback, and skip StageInit when those required writes are incomplete.
- Continue independent required profile groups after local failures and report one aggregate error; log the final configuration readback and keep optional Scan3d geometry, light-controller, and user-output failures warning-only.
- Run both Single and Live through device `AcquisitionMode=Continuous` to match the vendor H8 surface sequence; implement Single as host-side stop after the first copied buffer and restore a non-Continuous preset after shutdown.
- Centralize the three-selector acquisition policy, preserve enabled `AcquisitionStart` routes as device-owned gates, drive software commands only through `FrameStart=On/Software`, report and restore every selector, accept `TriggerMode=Off` when firmware hides its irrelevant source, and reject unresolved enabled sources or unsupported RecordingStart software control with actionable errors.
- Specify Single as one received buffer and Live as Continuous until stop without generating an implicit host trigger; identify all-Off free-run, canonical Software/Stage, and external/stage-gated behavior explicitly.
- Add serialized connection, initialization, arm, and synchronous-stop ownership; close now cancels and waits for active initialization before handles can be reopened. Also add ordered active/inactive status delivery, non-blocking stop requests, bounded buffer polls without misclassifying copy failures as timeouts, clean-stop recovery gating, stale discovery-identity checks, source pixel bit depth, and raw unknown-part delivery.
- Continue arming when `ChunkModeActive` is off or unavailable, use the C API part count when `ChunkPartCount` is absent or conflicts, and report missing semantic `ChunkPartType` only from the received payload.
- Keep frame diagnostics lightweight while logging untouched open configuration, Stage Init progress, arm IDs, acquisition-mode restoration, SDK timing, callback timing, trigger state, motion state, multipart metadata, and stop results; do not add a second full-sample scan after the required ownership copy.
- Log the SDK-reported C4Hdl and Diaphus versions together with the resolved producer after opening the selected runtime.
- Preserve feature-editor locking across refreshes and stop completion, keep TriggerSoftware disabled from queue acceptance through Live frame arrival or Single disarm, reject the transient second-trigger window after a Single frame, and cover initialization, asynchronous arm/refresh, rapid Single completion, trigger-in-flight, failed arm, stop, and acquisition-state transitions in tests.
- Prevent a rejected concurrent initialization request from clearing cancellation owned by the active profile or motion operation.
- Split the opt-in `HeliotisC4::QtWidget` static target from `HeliotisC4::Core`; Qt integration is now disabled by default and fails configuration explicitly when requested without Qt 6.
- Updated the optional scene adapter and its tests to consume only the neutral scene-contract target without inheriting downstream visualization implementation; frame conversion output is unchanged.
- Replace non-standalone documentation with module-local lifecycle, safety, runtime, and performance contracts.
- Clarify that opening a device does not initialize or move the stage; profile and motion initialization remain separate consumer-owned operations with explicit safety preconditions.

## v0.1.2

- Preserve native Scan3d distance units and calibrated scale/offset metadata in the organized scene adapter.
- Add adapter coverage for micrometer geometry and explicit unit conversion.

## v0.1.1

- Validate the vendor-required trailing-separator `C4UTILITY_ROOT` before opening C4HdlC.
- Verify that C4HdlC resolves the requested package-local Diaphus producer.
- Include the dynamically loaded GenICam logging backend in runtime completeness checks.
- Close a newly opened C4 handler if constructor validation or logging fails.
- Resolve the configured Qt runtime deterministically in the Windows widget test.
