# Smax Loop

Smax Loop is a cross-platform live-looping project.

- \`app/\`: Android app (Kotlin + C++ / Oboe).
- \`desktop/\`: Windows-first PC app (C++ / JUCE).

## Desktop build (Windows 10/11)

Requirements: Visual Studio 2022 with Desktop development with C++, CMake 3.22+, and Git.

\`\`\`powershell
cmake -S desktop -B desktop/build -A x64
cmake --build desktop/build --config Release
\`\`\`

CMake downloads JUCE 8.0.4 and the pinned Velopack native SDK on first configure.

## PC prototype scope

- USB microphone input and laptop headphone output selected independently.
- Playback monitoring only: live microphone input is never routed directly to master output.
- Three loop tracks; Track 1 establishes loop length.
- Each Track 2/3 overdub pass is stored as a separate layer.
- Windows distribution uses a Velopack Setup installer.
- The updater checks GitHub prereleases on the \`beta\` channel and supports delta packages.
- User projects/settings must be stored outside the install directory so they survive updates.

The PC audio engine is the active development target. The Android project remains in \`app/\`.
