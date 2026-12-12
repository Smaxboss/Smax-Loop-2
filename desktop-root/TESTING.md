# Smax Loop Root — MVP 0.1 Test Guide

This guide applies to the first transport-focused desktop MVP. It is a technical smoke test, not a claim that recording, tracks, sampler, piano roll, or mixer are implemented yet.

## Before testing

- Use a Windows 10/11 x64 machine.
- Connect the intended default audio input and output devices before launching.
- Close other applications that may exclusively hold the audio device.
- Keep this test project separate from any important music work; project persistence is not implemented in this MVP.

## Test cases

### 1. First launch
1. Install Smax Loop using the generated Setup.exe.
2. Launch Smax Loop from the Start Menu shortcut.
3. Confirm the window opens and displays the Audio Engine status.
4. Expected: status becomes `Audio engine: Running` when Windows default audio devices are available. If startup fails, an error message should be visible.

### 2. Tempo control
1. Confirm the tempo control starts at 120 BPM.
2. Move the slider to 80 BPM, then 140 BPM.
3. Expected: the displayed tempo follows the selected integer BPM.
4. Expected: tempo control is disabled while transport is playing and enabled when stopped.

### 3. Play transport
1. Press `PLAY FROM START`.
2. Observe BAR / BEAT / TICK and PLAYING.
3. Expected: musical position advances while playing.
4. Press `STOP`.
5. Expected: transport stops and position resets to the beginning.

### 4. Restart from beginning
1. Start playback and wait until the bar number advances.
2. Press `STOP`, then `PLAY FROM START`.
3. Expected: playback begins again from the first bar.

### 5. Device recovery smoke test
1. Start the app with the default audio devices connected.
2. Disconnect the active default input or output device.
3. Wait for the engine recovery scheduler to run.
4. Reconnect the device and set it as the Windows default device if necessary.
5. Expected: the engine attempts recovery and reports its current state. Record whether it returns to Running.
6. Repeat with a different device only if the first test is stable.

## Report back

For each test, report:
- Pass / Fail
- What you clicked or disconnected
- What the status label showed
- Whether audio glitched, froze, or the app closed
- A screenshot or short screen recording if the result differs from expected

## Known scope limitations in MVP 0.1

- No audio recording or playback clips yet.
- No dynamic track list yet.
- No mixer yet.
- No sampler or piano roll yet.
- No project save/load yet.
- No metronome click yet.
- Device recovery has passed CI but still requires physical hardware testing.
