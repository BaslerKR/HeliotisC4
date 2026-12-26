# HeliotisC4

HeliotisC4 is a C++17 device-runtime module for Heliotis heliInspect H8 systems using the C4Utility `C4HdlC` API. It owns SDK discovery, device lifecycle, feature access, acquisition, and deep-owned multipart frames.

## Targets and Options

- `HeliotisC4::Core` provides SDK-neutral frame and feature contracts.
- `HELIOTISC4_ENABLE_SDK=ON` adds the Windows or Linux x64 C4Utility implementation.
- `HELIOTISC4_BUILD_TESTS=ON` builds the standalone contract and SDK-layout tests.
- The Playground device plugin (`HELIOTISC4_BUILD_PLAYGROUND_PLUGIN=ON`) is written completely against the Plugin SDK v1 (`<Playground/DevicePlugin.h>`) and built by one `playground_add_device_plugin()` call in `C++/CMakeLists.txt`. The current source SDK compiles its connection support into the plugin without requiring Qt; the plugin code and its CMake file do not depend on Qt. The standard device panel draws the declared status lines and actions; there is no plugin QML part.
- Frame conversion lives in `C++/HeliotisFrameConversion.cpp`: it retains the exact host arrays delivered by C4Hdl, including the reported vendor identity when available, and publishes the interpreted image/range resources with source provenance. That does not claim these arrays are the original physical transport encoding or imply a zero-copy vendor receive path.

No proprietary SDK binary is stored in this repository.

## Integration

```cmake
set(HELIOTISC4_ENABLE_SDK ON CACHE BOOL "" FORCE)
# Windows: C:/Program Files/C4Utility
# Linux x64: /opt/Heliotis/C4Utility
set(HELIOTISC4_C4UTILITY_ROOT "C:/Program Files/C4Utility" CACHE PATH "")
add_subdirectory(path/to/HeliotisC4 HeliotisC4-build)
target_link_libraries(consumer PRIVATE HeliotisC4::Core)
```

No Qt is built or shipped by this repository. Device discovery, acquisition, parameters, actions and status are declared by the plugin against the Plugin SDK v1; the host draws the standard panel from them.

The SDK-enabled implementation resolves the vendor package on Windows x64 (`c4hdl/win64-x64`) and Linux x64 (`c4hdl/linux64-x64`). Other operating systems are not established. The SDK-neutral frame contract and tests can build without the SDK.

## Assembly evidence

Playground never rejects device data for a validation reason. Whatever the SDK delivers is fitted into the GraphicsEngine format and published; a broken-looking image is shown as delivered and the user judges it. A short part keeps its declared shape and its missing tail is zero-filled (the range, intensity and confidence masks of a range mark those points invalid; an image has no mask), extra samples are ignored, a part whose shape differs from the range grid publishes as its own image, a pixel format that is not named is mapped to the nearest storage, and bytes that do not form whole samples (or floating samples with no integer image format) publish as raw Mono8 with the row length in bytes. A part that carries no bytes at all is absent, and one bad part never removes another.

Every such deviation is counted in a fixed-capacity per-frame record (`HeliotisFrameAnomalies`, eight entries plus per-reason overflow counts), so recording it allocates nothing. The copy step fills the record for count mismatches, absent parts, short or longer payloads, unusable dimensions and raw-byte fits; the conversion adds shape mismatches against the range grid and floating raw-byte images. The plugin logs one constant warning per deviation reason (for example data shorter than the declared size), so repeated frames combine into one log line; the structured per-reason records stay inside the module and are not published to the host. A frame the SDK does not admit is dropped and counted by the SDK; a Single ends with its one frame whatever became of it, and the SDK reports the storage reason when it drops the frame.

## Safety and Ownership

`HeliotisC4Device::open()` and the plugin's `open()` preserve the selected device preset: they do not load a user set, apply a capture profile, initialize motion, or move the stage. The explicit Init action calls `configureH8SurfaceExample()` and resets the complete C4Utility h8SurfSimple capture defaults: surface components, chunks, canonical Software/Stage triggers, `EncoderSelector=Camera`, `EncoderInverter=1`, `ScanPosition=-1.4`, `ScanRange=0.5`, `ScanSpeed=5.0`, `GeneralSpeed=10.0`, `ScanMode=Down`, processing, and illumination. `StageInit` runs only after all required encoder and motion defaults are verified. Required groups continue independently so that one failure does not hide the next; optional Scan3d geometry and illumination failures are warning-only. The separate `initializeMotion()` API remains an explicit consumer-owned motion operation; no connection path invokes it. The consumer must establish physical clearance before invoking Init or any direct motion operation; the declared `init` action carries the stage-move warning as its confirmation prompt, which the host asks before the action runs.

Every `heliotis::Frame` is copied before the C4 buffer is released. Consumers may retain it independently of the SDK lifetime. Frame delivery snapshots an immutable atomically replaced `FrameConsumer` slot at the delivery point, so clearing or replacing the consumer does not destroy captures retained by an invocation already in flight; only installation allocates. `ChunkPartType` and pixel-format metadata are classification hints: missing or unsupported values are recovered through an unambiguous typed data probe when possible, and an uncopyable part is isolated while other safely copied parts remain deliverable. Such parts remain `FramePartKind::Unknown` until a consumer can classify them. Feature writes and commands recheck live type and access information.

Acquisition callbacks run on a worker. Keep them bounded, stop acquisition before closing the device, and do not update GUI objects directly. One dedicated acquisition worker owns `C4Dev_startAcquisition`, every trigger and buffer operation, `C4Dev_stopAcquisition`, and post-stop restoration; the calling thread waits only for the worker's arm result. Single and Live both acquire through device `AcquisitionMode=Continuous`, matching the vendor H8 surface sequence. Single is a host-side completion policy that stops SDK acquisition after the first received frame; Live runs until stopped. A non-Continuous preset is restored after SDK stop. Neither action implicitly triggers a frame: all-Off trigger selectors free-run, and one `FrameStart=On/Software` request issues exactly one `TriggerSoftware` command before waiting for its frame, including when `RecordingStart=On/Stage`. The software surface path pins FrameStart before SDK start, performs no feature access after start and before an accepted request, then calls `TriggerSoftware` and immediately enters the installed C sample's uninterrupted ten-second `C4Dev_getBuffer()` wait. No feature access or log call separates those two SDK operations. A buffer timeout logs the acquisition, transfer and stage state and disarms so it cannot block the next arm. The vendor library has no call that ends that wait, so a stop during it takes up to ten seconds. Automatic and external paths use short polls for responsive cancellation. FrameStart `TriggerDivider` and `TriggerMultiplier` are preserved and not interpreted by the host; device behavior for non-unit values remains hardware-dependent. The prior trigger, acquisition-status, and device-mode cursors are restored after use.

## Lost devices, identity and the log

The C4Utility library has neither an event nor an error code for a removed device; a pulled cable only looks like silence. The module therefore reads the device's `Timestamp` register every two seconds, while the device is idle and while an automatic or external-trigger acquisition gets no image. Three reads in a row without an answer end a running capture and report the device as lost (`deviceLost()`), after about six seconds plus the SDK's own read time. A healthy device that waits for a trigger stays armed. A software-triggered request is not polled; a loss shows as its failure or, after it, through the idle check. A device whose `Timestamp` cannot be read right after opening or arming is not judged this way.

The search reads each serial number from the interface without opening the device; the plugin shows it in the device details and claims the camera with `cameraKey(serial)`. The plugin's log holds only what the user needs: the opened device, warnings about fitted data or refused settings, a software timeout with its state, and a long wait without images.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for lifecycle, runtime, and validation contracts.

## Capture metadata

Each converted `GraphicsFrame` carries the capture facts of its multipart capture: frame metadata `frameIndex` is `ChunkFrameID`, 0 included, and `frameId` the same as text; Playground names the frames after their source and numbers those without that chunk. On every resource, `capture().camera` holds the device's vendor, model and serial number, read once when the device is opened, `capture().time` holds `ChunkTimestamp` in device ticks at one tick per nanosecond (`GraphicsClock::Device`), and `capture().attributes` holds integer `ChunkFrameID` and `ChunkTimestamp` values under their GenICam SFNC chunk names. The device offers no exposure time, so none is recorded. Missing native facts are omitted; valid zero values are retained. No host timestamp or frame ID is synthesized.

## Installed consumer SDK plugin build

Build the plugin project using this repository, an extracted source Plugin SDK v1
that provides the Qt-free package configuration, and a compatible C4Utility
installation. The current source SDK requires CMake 3.24 or newer and a compatible
64-bit C++17-or-newer Release toolchain; it does not require a separate Qt kit.
No Playground source tree or renderer is needed. Follow the documentation shipped
with the selected SDK archive, since older SDK snapshots can have different build
prerequisites. The plugin switch also enables the C4Utility implementation in the
core (Windows x64 or Linux x64); on Linux, package staging requires `patchelf`.
The optional test switch builds the standalone contract, vendor runtime and
frame-conversion tests.

```sh
cmake -S . -B build/plugin -DCMAKE_PREFIX_PATH="<PluginSDK>" -DCMAKE_CONFIGURATION_TYPES=Release -DCMAKE_BUILD_TYPE=Release -DHELIOTISC4_BUILD_PLAYGROUND_PLUGIN=ON -DHELIOTISC4_BUILD_TESTS=ON
cmake --build build/plugin --config Release --parallel 4
ctest --test-dir build/plugin -C Release --output-on-failure
cmake --build build/plugin --config Release --target HeliotisC4PluginPackage
```

Supply the existing vendor SDK options when it is not in the documented default
location. The generated plugin package stages the curated C4Utility runtime,
including C4HdlC, its GenICam libraries and the Diaphus producer, from that
installation; these are vendor dependencies, not SDK or Qt binaries stored in
this repository. The generated package is `build/plugin/packages/Release/plugins/<id>/current`
on multi-configuration generators and retains the module-owned runtime layout.
It includes the manifest, icon and SDK identity. Staging reconciles only this
generated package. Use a fresh build directory or explicitly update
`PlaygroundPluginSDK_DIR` when selecting another SDK. This Release software
gate does not establish physical-device, Debug or cross-platform acceptance.
Set `CMAKE_BUILD_TYPE=Release` for a single-configuration generator.

## Application control

The plugin derives `DevicePlugin` and `Device` from the SDK v1 header. The
SDK owns the worker, the connection lifecycle, Single completion, busy
refusal, parameter paging and revisions; the plugin declares in `open()`:

- every typed feature as a parameter (scope `Device`, category group from the
  SDK category path, bounds, increment and enum entries from the one feature
  list fetched in `beforeReading()`), and every command feature as a command.
  `TriggerSoftware` queues through the armed acquisition while capturing and
  executes as a command otherwise. A write goes through `writeFeature()` and
  then reads the whole list back; floating values use locale-independent text.
- `init` (full H8 profile plus StageInit, confirmation, cancellable),
  `stage-init` (motion only, confirmation, unavailable with the reason when
  the device cannot perform it) and `light` (one required Boolean argument;
  it becomes the switch on the Boolean `light` status line).
- status lines for temperature, position, the stage/recording/transfer
  indicators and the light state, sampled every second while the device is
  idle and marked not current during capture.

The standard device panel draws these status lines and actions (telemetry for
the float lines, indicators for the Booleans, the light switch from its
Boolean action) with no plugin QML. Acquisition errors from the core worker
reach the user through `captureFailed()`; a failed SDK stop latches the
reconnect-required state until the device is closed and reopened.
See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#application-control-boundary).
