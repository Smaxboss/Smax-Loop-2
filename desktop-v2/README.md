# Smax Loop Desktop v2

A clean Windows-first rebuild. The legacy desktop implementation remains untouched under `desktop/` and is reference material only.

## Principles

- Build the smallest reliable foundation before adding DAW features.
- Keep the real-time audio callback free of allocation, locks, file I/O, and UI work.
- Keep project state and transport independent from JUCE UI components.
- Add features behind tests and keep each milestone buildable.
- Do not publish installers until CI and a real Windows smoke test pass.

## Initial milestone

1. JUCE application starts and shuts down cleanly.
2. Audio device lifecycle is owned by a dedicated audio host.
3. Project model starts with three audio channels.
4. Transport has deterministic play, pause, stop, seek, tempo, and loop behavior.
5. Core tests run without opening an audio device.

## Toolchain

- C++20 (MSVC 2022 baseline; use C++23 only when the supported Windows toolchain is verified).
- JUCE 8 via CMake FetchContent.
- CMake + CTest.
- Windows audio backends provided through JUCE (WASAPI first; ASIO where available).

Qt is intentionally not added to the first milestone: one UI framework and one audio framework reduce integration and deployment risk. The UI can be reconsidered only if JUCE cannot meet a concrete interaction requirement.
