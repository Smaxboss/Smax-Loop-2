# Smax Loop beta

Native Android 3-track loopstation MVP using Kotlin + C++ Oboe.

## Beta 0.1
- Microphone capture into three mono tracks.
- Track 1 establishes the master loop length (maximum 60 seconds).
- Tracks 2 and 3 record one loop cycle, aligned to the current playback position.
- PLAY / STOP / CLEAR.
- Oboe requests 48 kHz and low-latency audio; output attempts exclusive mode and falls back to shared mode.
- GitHub Actions builds a debug APK.

## Build on GitHub
1. Push these files to the `main` branch.
2. Open **Actions** and select **Build Smax Loop APK**.
3. Wait for the workflow to finish successfully.
4. Download the `Smax-Loop-beta-debug` artifact and extract `app-debug.apk`.
5. Install on the OPPO A60 and grant microphone permission.

## First test
1. Connect wired headphones.
2. Open Smax Loop and allow microphone access.
3. Tap Track 1 REC, perform a short sound, then tap STOP REC.
4. Tap PLAY to hear the loop.
5. While it plays, tap Track 2 REC / OVERDUB; it records one cycle automatically.
6. Repeat for Track 3.

## Known MVP limitations
This is an initial build, not a latency-certified release. Actual latency depends on the OPPO model, ColorOS audio routing, microphone path and output device. Bluetooth is not recommended for live use. The app currently uses a fixed 48 kHz processing assumption; device compatibility and audio stability must be verified on the target phone.
