# Smax Loop Root — Architecture Foundation

Status: Active foundation for the clean rebuild  
Branch: `smax-loop-root`  
Repository: `Smaxboss/Smax-Loop-2`

## 1. Purpose

Build Smax Loop from a clean, modular foundation. Existing Android and desktop implementations remain in the repository for reference only; the new implementation must not depend on their code or build configuration.

The product direction is a simple, low-latency, PC-first music workstation combining an approachable live-looping workflow with the useful arrangement and editing ideas of a traditional DAW.

## 2. Approved technology baseline

- Language: C++20
- Framework: JUCE 8
- Build system: CMake
- Automated tests: CTest
- Initial target: Windows desktop
- Initial compiler baseline: Visual Studio 2022 / MSVC

Pin exact dependency versions and compiler requirements in the build configuration before the first executable milestone. Do not silently upgrade dependencies.

## 3. Root-first development rules

1. Define responsibilities and boundaries before implementing modules.
2. Build and test the smallest useful foundation before adding product features.
3. A module may depend only on documented interfaces of lower-level modules.
4. Keep real-time audio processing isolated from UI work, file I/O, blocking locks, and dynamic allocation.
5. Every visible control must have real behavior; unfinished controls stay hidden or disabled with a clear reason.
6. Integrate one verified module at a time. A passing build is necessary but not sufficient; module behavior also needs tests.
7. Preserve the legacy implementation. Do not modify or delete it as part of this rebuild.

## 4. Proposed architectural layers

### Layer 0 — Platform and runtime
Owns application startup, platform integration, device discovery, logging, and process lifecycle.

### Layer 1 — Audio foundation
Owns audio device configuration, input/output streams, real-time callback boundaries, preallocated buffers, sample-rate handling, and safe communication between real-time and non-real-time threads.

### Layer 2 — Core domain
Owns project state, channel identity, clips, timing, tempo, transport state, and validated domain operations. It must not depend on UI widgets.

### Layer 3 — Audio services
Owns recording sessions, playback scheduling, clip rendering, metering, and routing through explicit interfaces built on the audio foundation.

### Layer 4 — Product modules
Owns Arrangement, Sampler, Piano Roll, Mixer/FX, and Export. Each module has a clear responsibility and communicates through documented core/audio interfaces.

### Layer 5 — Application UI
Owns navigation, presentation, user input, and view state. UI actions call application/domain services; audio callbacks never call UI code.

## 5. Module boundaries

- **Audio Engine:** device I/O and real-time processing only.
- **Transport:** tempo, play state, position, loop range, and timing conversion.
- **Project Model:** channels, clips, instruments, and persistent project data.
- **Arrangement:** timeline presentation and editing of clips/lanes.
- **Sampler:** sample loading, pad configuration, triggering, and playback requests.
- **Piano Roll:** MIDI note editing and pattern presentation.
- **Mixer & FX:** channel gain, mute, routing, inserts, and master processing.
- **Export:** offline render and file encoding; never runs file I/O on the real-time callback.

## 6. Integration contracts

- UI communicates with application/domain services, not directly with audio callback internals.
- Product modules use stable interfaces and identifiers rather than reaching into another module's private state.
- Real-time communication uses bounded, preallocated, thread-safe mechanisms suitable for audio callbacks.
- File persistence and export run outside the real-time audio thread.
- Shared timing uses one documented musical-time representation and explicit conversion rules.
- Device-loss callbacks only publish a bounded atomic event. The application control loop owns device close/open operations and processor lifecycle transitions.
- Automatic device recovery reuses the last valid device selection and audio configuration. It is bounded to five attempts; the application should service recovery approximately every 500 ms. Exhaustion produces a stable Failed state for explicit user retry.

## 7. Initial implementation sequence

1. **Root skeleton:** repository layout, CMake configuration, JUCE dependency pin, app entry point, and CTest wiring.
2. **Audio device foundation:** enumerate devices, select input/output, initialize and shut down safely, report actual sample rate and buffer size.
3. **Audio proof:** pass input to output safely, then capture a bounded test recording and play it back.
4. **Core timing and project model:** deterministic tests for tempo, transport, channels, and clip metadata.
5. **Arrangement MVP:** create, display, record into, and play back a real audio clip.
6. **Sampler and Piano Roll:** implement as separate modules with explicit MIDI/sample interfaces.
7. **Mixer, effects, and export:** integrate only after the preceding audio paths are stable.

The sequence may be revised only when a dependency or test result demonstrates that a different order is necessary.

## 8. Definition of done for each module

A module is complete for its current milestone only when:
- its responsibility and public interface are documented;
- its implementation is isolated from unrelated modules;
- automated tests cover its key rules and failure cases;
- it builds on the supported Windows toolchain;
- its integration with adjacent modules is verified;
- known limitations are reported honestly.

## 9. Explicit non-goals for the root milestone

The root milestone does not attempt to deliver a complete DAW UI, Sampler, Piano Roll, effects suite, or installer. It establishes a clean, testable application foundation and proves that the architecture can support real audio safely.

## 10. Decision log

- **DEC-001:** Use C++20, JUCE 8, CMake, and CTest for the clean PC-first rebuild. Approved by the project owner on 2026-12-12.
- **DEC-002:** Preserve legacy code and build the new implementation separately on `smax-loop-root`. Approved by the project owner.
- **DEC-003:** Automatically recover from device loss on the application control thread, using the previous valid setup and a five-attempt retry budget serviced at approximately 500 ms intervals. After exhaustion, report a stable failure for explicit user retry. Approved by the project owner on 2026-12-12.
