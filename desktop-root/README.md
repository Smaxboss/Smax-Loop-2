# Smax Loop Root

This is the clean PC-first implementation. The legacy Android and desktop projects elsewhere in the repository are retained for reference and are not dependencies of this application.

## Technology

- C++20
- JUCE 8.0.4 (pinned in CMake)
- CMake 3.24+
- CTest
- Windows / Visual Studio 2022 as the initial supported build environment

## Configure and build (Windows)

From the repository root:

```powershell
cmake -S desktop-root -B build-root -A x64
cmake --build build-root --config Release
ctest --test-dir build-root -C Release --output-on-failure
```

The first configure fetches the pinned JUCE source revision.

## Current milestone

Root skeleton only: JUCE application entry point, minimal startup window, and a CTest smoke-test target. No audio recording, playback, Arrangement, Sampler, Piano Roll, or production UI is implemented yet.
