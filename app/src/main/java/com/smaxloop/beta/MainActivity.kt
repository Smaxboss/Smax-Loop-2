package com.smaxloop.beta

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.pm.PackageManager
import android.content.res.ColorStateList
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.media.AudioTrack
import android.media.AudioAttributes
import android.media.AudioFormat
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sin

class MainActivity : Activity() {
    private lateinit var status: TextView
    private lateinit var loopInfo: TextView
    private lateinit var bpmLabel: TextView
    private lateinit var modeLabel: TextView
    private lateinit var metronomeButton: Button
    private lateinit var barsLabel: TextView
    private lateinit var beatReference: BeatReferenceView
    private lateinit var micLevelLabel: TextView
    private var selectedMicDeviceId = -1
    private var selectedOutputDeviceId = -1
    private var selectedMonitorDeviceId = -1
    private var beatStartMs = 0L
    private val recButtons = mutableListOf<Button>()
    private val handler = Handler(Looper.getMainLooper())
    private var activeTrack = -1
    private var engineReady = false
    private var bpm = 120
    private var bars = 4
    private var fixedMode = false
    private var metronomeOn = false
    private var countInOn = true
    private var lastTap = 0L
    private val tapIntervals = mutableListOf<Long>()
    private var clickPlayer: HeadphoneMetronome? = null
    private var pendingTrack = -1
    private var countInTask: Runnable? = null

    private val poll = object : Runnable {
        override fun run() {
            if (engineReady) {
                if (activeTrack >= 0 && !AudioEngine.isRecording()) {
                    val finished = activeTrack
                    activeTrack = -1
                    setRecButtonState(finished, "idle")
                    status.text = if (finished == 0) "Master loop captured." else "Track captured."
                }
                val seconds = AudioEngine.loopSeconds()
                loopInfo.text = if (seconds > 0f) "LOOP  •  %.2f SEC".format(seconds) else "LOOP  •  NOT SET"
                micLevelLabel.text = "MIC INPUT  •  %.3f".format(AudioEngine.getInputLevel())
                beatReference.update(bpm, beatStartMs, metronomeOn || AudioEngine.isPlaying())
            }
            handler.postDelayed(this, 100)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        buildUi()
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 41)
        } else initializeAudio()
        handler.post(poll)
    }

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()
    private fun params(w: Int = -1, h: Int = -2) = LinearLayout.LayoutParams(w, h)

    private fun buildUi() {
        val page = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(18), dp(22), dp(18), dp(24))
            setBackgroundColor(Color.rgb(14, 17, 24))
        }
        page.addView(TextView(this).apply {
            text = "SMAX LOOP"
            textSize = 27f
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
        }, params())
        page.addView(TextView(this).apply {
            text = "LIVE LOOPING"
            textSize = 11f
            letterSpacing = 0.18f
            setTextColor(Color.rgb(145, 157, 178))
            gravity = Gravity.CENTER
            setPadding(0, dp(3), 0, dp(18))
        }, params())

        val tempoCard = panel()
        tempoCard.addView(TextView(this).apply {
            text = "TEMPO"
            textSize = 11f
            setTextColor(Color.rgb(155, 169, 191))
        }, params())
        val tempoRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
        }
        tempoRow.addView(actionButton("−") { setBpm(bpm - 1) }, params(dp(58), dp(48)))
        bpmLabel = TextView(this).apply {
            text = "$bpm BPM"
            textSize = 28f
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
        }
        tempoRow.addView(bpmLabel, LinearLayout.LayoutParams(0, dp(52), 1f))
        tempoRow.addView(actionButton("+") { setBpm(bpm + 1) }, params(dp(58), dp(48)))
        tempoCard.addView(tempoRow, params())
        val tempoActions = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER }
        tempoActions.addView(actionButton("TAP TEMPO") { tapTempo() }, LinearLayout.LayoutParams(0, dp(42), 1f))
        tempoActions.addView(actionButton("RESET 120") { setBpm(120) }, LinearLayout.LayoutParams(0, dp(42), 1f).apply { leftMargin = dp(8) })
        tempoCard.addView(tempoActions, params())
        beatReference = BeatReferenceView(this)
        tempoCard.addView(beatReference, params(-1, dp(42)).apply { topMargin = dp(8) })
        page.addView(tempoCard, params().apply { bottomMargin = dp(12) })

        val rhythmCard = panel()
        val rhythmRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        rhythmRow.addView(TextView(this).apply {
            text = "METRONOME"
            textSize = 14f
            setTextColor(Color.WHITE)
        }, LinearLayout.LayoutParams(0, dp(44), 1f))
        metronomeButton = actionButton("OFF") { toggleMetronome() }
        rhythmRow.addView(metronomeButton, params(dp(92), dp(42)))
        rhythmCard.addView(rhythmRow, params())
        val countRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        countRow.addView(TextView(this).apply {
            text = "COUNT-IN"
            textSize = 13f
            setTextColor(Color.rgb(220, 225, 235))
        }, LinearLayout.LayoutParams(0, dp(42), 1f))
        countRow.addView(actionButton("ON") {
            countInOn = !countInOn
            (it as Button).text = if (countInOn) "ON" else "OFF"
        }, params(dp(92), dp(40)))
        rhythmCard.addView(countRow, params())
        page.addView(rhythmCard, params().apply { bottomMargin = dp(8) })
        page.addView(actionButton("AUDIO DEVICES  •  MIC / MONITOR / OUTPUT") { showAudioDeviceSettings() },
            params(-1, dp(44)).apply { bottomMargin = dp(12) })

        val modeCard = panel()
        modeLabel = TextView(this).apply {
            text = "RECORD MODE  •  FREE"
            textSize = 13f
            setTextColor(Color.WHITE)
        }
        modeCard.addView(modeLabel, params())
        val modeRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        modeRow.addView(actionButton("FREE") { fixedMode = false; updateModeUi() }, LinearLayout.LayoutParams(0, dp(44), 1f))
        modeRow.addView(actionButton("FIXED") { fixedMode = true; updateModeUi() }, LinearLayout.LayoutParams(0, dp(44), 1f).apply { leftMargin = dp(8) })
        modeCard.addView(modeRow, params().apply { topMargin = dp(8) })
        val barsRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        barsRow.addView(TextView(this).apply {
            text = "LOOP LENGTH"
            textSize = 12f
            setTextColor(Color.rgb(155, 169, 191))
        }, LinearLayout.LayoutParams(0, dp(40), 1f))
        barsRow.addView(actionButton("−") { bars = max(1, bars - 1); updateBarsUi() }, params(dp(42), dp(38)))
        barsLabel = TextView(this).apply {
            text = "$bars BARS"
            textSize = 13f
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
        }
        barsRow.addView(barsLabel, params(dp(78), dp(38)))
        barsRow.addView(actionButton("+") { bars = min(8, bars + 1); updateBarsUi() }, params(dp(42), dp(38)))
        modeCard.addView(barsRow, params().apply { topMargin = dp(4) })
        page.addView(modeCard, params().apply { bottomMargin = dp(16) })

        status = TextView(this).apply {
            text = "Waiting for microphone permission..."
            textSize = 12f
            setTextColor(Color.rgb(255, 205, 100))
            gravity = Gravity.CENTER
            setPadding(dp(8), dp(8), dp(8), dp(8))
        }
        page.addView(status, params())
        micLevelLabel = TextView(this).apply {
            text = "MIC INPUT  •  --"
            textSize = 11f
            setTextColor(Color.rgb(115, 220, 160))
            gravity = Gravity.CENTER
            setPadding(0, dp(2), 0, dp(6))
        }
        page.addView(micLevelLabel, params())
        loopInfo = TextView(this).apply {
            text = "LOOP  •  NOT SET"
            textSize = 13f
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
            setPadding(0, dp(4), 0, dp(14))
        }
        page.addView(loopInfo, params())

        for (i in 0..2) {
            val card = panel()
            card.addView(TextView(this).apply {
                text = "TRACK 0" + (i + 1)
                textSize = 15f
                setTextColor(Color.WHITE)
            }, params())
            val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            val rec = actionButton(if (i == 0) "REC" else "REC / OVERDUB") { onRecordPressed(i) }
            recButtons.add(rec)
            row.addView(rec, LinearLayout.LayoutParams(0, dp(50), 1.35f))
            row.addView(actionButton("EDIT") { openEditor(i) }, LinearLayout.LayoutParams(0, dp(50), 0.8f).apply { leftMargin = dp(8) })
            row.addView(actionButton("CLEAR") { clearTrack(i) }, LinearLayout.LayoutParams(0, dp(50), 0.8f).apply { leftMargin = dp(8) })
            card.addView(row, params().apply { topMargin = dp(8) })
            page.addView(card, params().apply { bottomMargin = dp(10) })
        }

        val transport = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        transport.addView(actionButton("PLAY") { play() }, LinearLayout.LayoutParams(0, dp(62), 1f))
        transport.addView(actionButton("STOP") { stopAll() }, LinearLayout.LayoutParams(0, dp(62), 1f).apply { leftMargin = dp(12) })
        page.addView(transport, params().apply { topMargin = dp(4) })
        page.addView(TextView(this).apply {
            text = "Tap EDIT on a track to view its waveform after recording."
            textSize = 11f
            setTextColor(Color.rgb(145, 157, 178))
            gravity = Gravity.CENTER
            setPadding(0, dp(14), 0, 0)
        }, params())

        setContentView(ScrollView(this).apply {
            isFillViewport = true
            setBackgroundColor(Color.rgb(14, 17, 24))
            addView(page)
        })
    }

    private fun panel() = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(14), dp(12), dp(14), dp(12))
        setBackgroundColor(Color.rgb(29, 35, 47))
    }

    private fun actionButton(label: String, action: (View) -> Unit) = Button(this).apply {
        text = label
        textSize = if (label == "PLAY" || label == "STOP" || label == "−" || label == "+") 16f else 12f
        isAllCaps = false
        setTextColor(Color.WHITE)
        backgroundTintList = ColorStateList.valueOf(Color.rgb(55, 65, 81))
        setOnClickListener { action(this) }
    }

    private fun setBpm(value: Int) {
        bpm = value.coerceIn(40, 240)
        bpmLabel.text = "$bpm BPM"
        clickPlayer?.setBpm(bpm)
    }

    private fun tapTempo() {
        val now = SystemClock.elapsedRealtime()
        if (lastTap > 0L) {
            val interval = now - lastTap
            if (interval in 250L..1500L) {
                tapIntervals.add(interval)
                if (tapIntervals.size > 4) tapIntervals.removeAt(0)
                setBpm((60000.0 / tapIntervals.average()).toInt())
            } else tapIntervals.clear()
        }
        lastTap = now
    }

    private fun updateModeUi() {
        modeLabel.text = "RECORD MODE  •  " + if (fixedMode) "FIXED" else "FREE"
    }

    private fun updateBarsUi() { barsLabel.text = "$bars BARS" }

    private fun toggleMetronome() {
        if (!metronomeOn) {
            try {
                clickPlayer = HeadphoneMetronome(findOutputDevice(selectedMonitorDeviceId), bpm).also { it.start() }
                metronomeOn = true
                metronomeButton.text = "ON"
                metronomeButton.backgroundTintList = ColorStateList.valueOf(Color.rgb(22, 163, 74))
                beatStartMs = SystemClock.elapsedRealtime()
                status.text = "Metronome running. Choose a monitor device in AUDIO DEVICES."
            } catch (_: Throwable) {
                clickPlayer = null
                status.text = "Could not start headphone metronome."
            }
        } else {
            clickPlayer?.stop()
            clickPlayer = null
            metronomeOn = false
            metronomeButton.text = "OFF"
            metronomeButton.backgroundTintList = ColorStateList.valueOf(Color.rgb(55, 65, 81))
        }
    }

    private fun initializeAudio() {
        status.text = "Starting low-latency audio..."
        Thread {
            val ok = try { AudioEngine.init(selectedMicDeviceId, selectedOutputDeviceId) } catch (_: Throwable) { false }
            runOnUiThread {
                engineReady = ok
                status.text = if (ok) "Audio ready." else "Audio could not start. Check microphone access."
                status.setTextColor(if (ok) Color.rgb(115, 220, 160) else Color.rgb(255, 130, 130))
            }
        }.start()
    }

    private fun recordLabel(track: Int) = if (track == 0) "REC" else "REC / OVERDUB"

    private fun setRecButtonState(track: Int, state: String) {
        if (track !in recButtons.indices) return
        val button = recButtons[track]
        button.text = when (state) {
            "recording" -> "STOP REC"
            "pending" -> "CANCEL"
            else -> recordLabel(track)
        }
        val color = when (state) {
            "recording" -> Color.rgb(220, 38, 38)
            "pending" -> Color.rgb(217, 119, 6)
            else -> Color.rgb(55, 65, 81)
        }
        button.backgroundTintList = ColorStateList.valueOf(color)
    }

    private fun findOutputDevice(id: Int): AudioDeviceInfo? {
        if (id < 0) return null
        val manager = getSystemService(Context.AUDIO_SERVICE) as AudioManager
        return manager.getDevices(AudioManager.GET_DEVICES_OUTPUTS).firstOrNull { it.id == id }
    }

    private fun showAudioDeviceSettings() {
        AlertDialog.Builder(this)
            .setTitle("AUDIO ROUTING")
            .setItems(arrayOf("Microphone input", "Main audio output", "Headphone monitor (metronome)")) { _, which ->
                val manager = getSystemService(Context.AUDIO_SERVICE) as AudioManager
                val inputs = manager.getDevices(AudioManager.GET_DEVICES_INPUTS).toList()
                val outputs = manager.getDevices(AudioManager.GET_DEVICES_OUTPUTS).toList()
                when (which) {
                    0 -> showDevicePicker("MIC INPUT", inputs, selectedMicDeviceId) {
                        selectedMicDeviceId = it
                        restartAudioEngine()
                    }
                    1 -> showDevicePicker("MAIN AUDIO OUTPUT", outputs, selectedOutputDeviceId) {
                        selectedOutputDeviceId = it
                        restartAudioEngine()
                    }
                    2 -> showDevicePicker("HEADPHONE MONITOR (METRONOME)", outputs, selectedMonitorDeviceId) {
                        selectedMonitorDeviceId = it
                        if (metronomeOn) {
                            clickPlayer?.stop()
                            clickPlayer = null
                            try {
                                clickPlayer = HeadphoneMetronome(findOutputDevice(selectedMonitorDeviceId), bpm).also { it.start() }
                                status.text = "Metronome routed to selected monitor."
                            } catch (_: Throwable) { status.text = "Could not start selected monitor output." }
                        }
                    }
                }
            }.setNegativeButton("CLOSE", null).show()
    }

    private fun showDevicePicker(title: String, devices: List<AudioDeviceInfo>, selectedId: Int, onPick: (Int) -> Unit) {
        val labels = listOf("System default") + devices.map { "${it.productName}  •  ${deviceTypeName(it.type)}  •  ID ${it.id}" }
        val checked = if (selectedId < 0) 0 else (devices.indexOfFirst { it.id == selectedId } + 1).coerceAtLeast(0)
        AlertDialog.Builder(this).setTitle(title)
            .setSingleChoiceItems(labels.toTypedArray(), checked) { dialog, which ->
                onPick(if (which == 0) -1 else devices[which - 1].id)
                dialog.dismiss()
            }.setNegativeButton("CLOSE", null).show()
    }

    private fun deviceTypeName(type: Int): String = when (type) {
        AudioDeviceInfo.TYPE_BUILTIN_MIC -> "Built-in mic"
        AudioDeviceInfo.TYPE_BUILTIN_SPEAKER -> "Speaker"
        AudioDeviceInfo.TYPE_WIRED_HEADSET -> "Wired headset"
        AudioDeviceInfo.TYPE_WIRED_HEADPHONES -> "Headphones"
        AudioDeviceInfo.TYPE_USB_DEVICE, AudioDeviceInfo.TYPE_USB_HEADSET -> "USB audio"
        AudioDeviceInfo.TYPE_BLUETOOTH_SCO, AudioDeviceInfo.TYPE_BLE_HEADSET -> "Bluetooth headset"
        AudioDeviceInfo.TYPE_BLUETOOTH_A2DP -> "Bluetooth audio"
        else -> "Audio device"
    }

    private fun restartAudioEngine() {
        if (activeTrack >= 0) { AudioEngine.stopRecord(); activeTrack = -1 }
        if (engineReady) AudioEngine.shutdown()
        engineReady = false
        status.text = "Switching audio devices..."
        Thread {
            val ok = try { AudioEngine.init(selectedMicDeviceId, selectedOutputDeviceId) } catch (_: Throwable) { false }
            runOnUiThread {
                engineReady = ok
                status.text = if (ok) "Audio devices updated." else "Could not open selected devices. Try System default."
                status.setTextColor(if (ok) Color.rgb(115, 220, 160) else Color.rgb(255, 130, 130))
                recButtons.indices.forEach { setRecButtonState(it, "idle") }
            }
        }.start()
    }

    private fun onRecordPressed(track: Int) {
        if (!engineReady) { status.text = "Audio engine is not ready."; return }
        if (pendingTrack == track) {
            countInTask?.let { handler.removeCallbacks(it) }
            countInTask = null
            pendingTrack = -1
            setRecButtonState(track, "idle")
            status.text = "Count-in cancelled."
            return
        }
        if (activeTrack == track) {
            AudioEngine.stopRecord()
            activeTrack = -1
            setRecButtonState(track, "idle")
            status.text = if (track == 0) "Master loop captured." else "Recording stopped."
            return
        }
        if (activeTrack != -1 || pendingTrack != -1) { status.text = "Stop the current recording first."; return }
        if (track > 0 && AudioEngine.loopSeconds() <= 0f) {
            status.text = "Record Track 1 first to create the master loop."
            return
        }
        if (countInOn && metronomeOn) {
            pendingTrack = track
            setRecButtonState(track, "pending")
            status.text = "Count-in: 4 beats..."
            val delay = (4 * 60000L / bpm).coerceAtLeast(250L)
            countInTask = Runnable {
                pendingTrack = -1
                countInTask = null
                setRecButtonState(track, "idle")
                beginRecording(track)
            }.also { handler.postDelayed(it, delay) }
        } else {
            if (countInOn && !metronomeOn) {
                status.text = "Enable the metronome to use the 4-beat count-in."
                return
            }
            beginRecording(track)
        }
    }

    private fun beginRecording(track: Int) {
        if (track == 0 && fixedMode) {
            val frames = (48000.0 * 60.0 / bpm * 4.0 * bars).toInt()
            AudioEngine.setFixedRecordFrames(frames)
        } else AudioEngine.setFixedRecordFrames(0)
        if (track > 0) AudioEngine.setFixedRecordFrames(0)
        if (AudioEngine.startRecord(track)) {
            activeTrack = track
            setRecButtonState(track, "recording")
            status.text = if (track == 0) {
                if (fixedMode) "Recording $bars bars at $bpm BPM..." else "Free recording. Tap STOP REC when ready."
            } else "Recording one master loop cycle..."
        } else status.text = "Could not start recording."
    }

    private fun play() {
        if (!engineReady) return
        val started = AudioEngine.startPlayback()
        if (started) beatStartMs = SystemClock.elapsedRealtime()
        status.text = if (started) "Playing synchronized loops." else "Record Track 1 first."
    }

    private fun stopAll() {
        if (!engineReady) return
        if (activeTrack != -1) {
            AudioEngine.stopRecord()
            setRecButtonState(activeTrack, "idle")
            activeTrack = -1
        }
        AudioEngine.stopPlayback()
        status.text = "Playback stopped."
    }

    private fun clearTrack(track: Int) {
        if (!engineReady) return
        if (activeTrack == track) {
            AudioEngine.stopRecord()
            activeTrack = -1
            setRecButtonState(track, "idle")
        }
        AudioEngine.clearTrack(track)
        status.text = "Track 0" + (track + 1) + " cleared."
    }

    private fun openEditor(track: Int) {
        if (!engineReady) return
        val waveform = AudioEngine.getWaveform(track, 220)
        if (waveform.isEmpty() || waveform.all { abs(it) < 0.0001f }) {
            status.text = "This track has no recording yet."
            return
        }
        val view = WaveformView(this, waveform, bpm, AudioEngine.loopSeconds())
        val snapButton = actionButton("SNAP: ON") {
            view.snapToGrid = !view.snapToGrid
            (it as Button).text = if (view.snapToGrid) "SNAP: ON" else "SNAP: OFF"
        }
        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(12), dp(8), dp(12), dp(8))
            addView(view, params(-1, dp(190)))
            addView(snapButton, params(-1, dp(42)).apply { topMargin = dp(8) })
            addView(TextView(this@MainActivity).apply {
                text = "Drag the green handles to select the part to play."
                textSize = 11f
                setTextColor(Color.LTGRAY)
                setPadding(0, dp(8), 0, 0)
            }, params())
        }
        AlertDialog.Builder(this)
            .setTitle("TRACK 0" + (track + 1) + " EDITOR")
            .setView(container)
            .setPositiveButton("APPLY") { _, _ ->
                AudioEngine.setTrackRange(track, view.startFraction, view.endFraction)
                status.text = "Track range updated."
            }
            .setNegativeButton("CLOSE", null)
            .show()
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == 41 && grantResults.firstOrNull() == PackageManager.PERMISSION_GRANTED) initializeAudio()
        else status.text = "Microphone permission is required."
    }

    override fun onDestroy() {
        handler.removeCallbacks(poll)
        countInTask?.let { handler.removeCallbacks(it) }
        clickPlayer?.stop()
        if (engineReady) AudioEngine.shutdown()
        super.onDestroy()
    }
}

private class HeadphoneMetronome(private val device: AudioDeviceInfo?, initialBpm: Int) {
    @Volatile private var running = false
    @Volatile private var bpm = initialBpm
    private var track: AudioTrack? = null
    private var worker: Thread? = null

    fun setBpm(value: Int) { bpm = value.coerceIn(40, 240) }

    fun start() {
        val sampleRate = 48000
        val minBuffer = AudioTrack.getMinBufferSize(sampleRate, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT)
        val audio = AudioTrack.Builder()
            .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
            .setAudioFormat(AudioFormat.Builder().setSampleRate(sampleRate).setEncoding(AudioFormat.ENCODING_PCM_16BIT).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build())
            .setBufferSizeInBytes(max(minBuffer, 4096))
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build()
        if (device != null && !audio.setPreferredDevice(device)) {
            audio.release()
            throw IllegalStateException("Could not route click to selected monitor")
        }
        if (audio.state != AudioTrack.STATE_INITIALIZED) {
            audio.release()
            throw IllegalStateException("AudioTrack initialization failed")
        }
        track = audio
        running = true
        audio.setVolume(1.0f)
        audio.play()
        worker = Thread {
            val chunk = ShortArray(240)
            var samplePosition = 0L
            var nextBeat = 0L
            var clickLeft = 0
            var phase = 0.0
            while (running) {
                val interval = (sampleRate * 60.0 / bpm).toLong().coerceAtLeast(1L)
                for (i in chunk.indices) {
                    var value = 0.0
                    if (samplePosition >= nextBeat) {
                        clickLeft = 1500
                        nextBeat += interval
                    }
                    if (clickLeft > 0) {
                        val progress = 1.0 - clickLeft / 1500.0
                        value = sin(phase) * (1.0 - progress) * 0.55
                        phase += 2.0 * PI * 1350.0 / sampleRate
                        clickLeft--
                    }
                    chunk[i] = (value * Short.MAX_VALUE).toInt().toShort()
                    samplePosition++
                }
                audio.write(chunk, 0, chunk.size, AudioTrack.WRITE_BLOCKING)
            }
        }.apply { name = "SmaxLoopMetronome"; start() }
    }

    fun stop() {
        running = false
        try { worker?.join(250) } catch (_: InterruptedException) {}
        track?.pause()
        track?.flush()
        track?.release()
        track = null
        worker = null
    }
}

private class BeatReferenceView(context: Context) : View(context) {
    private val boxPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.rgb(203, 213, 225)
        textSize = 11f * resources.displayMetrics.density
        textAlign = Paint.Align.CENTER
    }
    private var bpm = 120
    private var startMs = 0L
    private var running = false
    fun update(newBpm: Int, origin: Long, isRunning: Boolean) {
        bpm = newBpm
        if (origin > 0L) startMs = origin
        running = isRunning
        invalidate()
    }
    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val gap = 5f * resources.displayMetrics.density
        val w = (width - gap * 3f) / 4f
        val h = height * 0.58f
        val active = if (running && startMs > 0L) {
            (((SystemClock.elapsedRealtime() - startMs).coerceAtLeast(0L) * bpm / 60000.0).toInt() % 4)
        } else -1
        for (i in 0..3) {
            val left = i * (w + gap)
            boxPaint.color = if (i == active) Color.rgb(34, 197, 94) else Color.rgb(51, 65, 85)
            canvas.drawRoundRect(left, 0f, left + w, h, 7f, 7f, boxPaint)
            textPaint.color = if (i == active) Color.WHITE else Color.rgb(203, 213, 225)
            canvas.drawText((i + 1).toString(), left + w / 2f, h + textPaint.textSize + 2f, textPaint)
        }
        postInvalidateDelayed(40)
    }
}

private class WaveformView(context: Context, private val samples: FloatArray, private val bpm: Int, private val loopSeconds: Float) : View(context) {
    private val wavePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(56, 189, 248); strokeWidth = 2f }
    private val gridPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(100, 116, 139); strokeWidth = 1f }
    private val centerPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(71, 85, 105); strokeWidth = 1f }
    private val handlePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(34, 197, 94); strokeWidth = 4f }
    private val selectedPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.argb(35, 34, 197, 94) }
    var startFraction = 0.0f
        private set
    var endFraction = 1.0f
        private set
    var snapToGrid = true
    private var draggingStart = false
    private var draggingEnd = false

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        canvas.drawColor(Color.rgb(17, 24, 39))
        val left = 12f
        val right = width - 12f
        val mid = height / 2f
        val usable = right - left
        val beatCount = max(1, (loopSeconds * bpm / 60f).toInt())
        for (i in 0..beatCount) {
            val x = left + usable * i / beatCount
            canvas.drawLine(x, 8f, x, height - 8f, gridPaint)
        }
        canvas.drawLine(left, mid, right, mid, centerPaint)
        val sx = left + usable * startFraction
        val ex = left + usable * endFraction
        canvas.drawRect(sx, 0f, ex, height.toFloat(), selectedPaint)
        val step = max(1, samples.size / usable.toInt().coerceAtLeast(1))
        var x = left
        var index = 0
        while (index < samples.size && x <= right) {
            val peak = abs(samples[index]).coerceIn(0f, 1f)
            val h = peak * (height * 0.43f)
            canvas.drawLine(x, mid - h, x, mid + h, wavePaint)
            x += 1f
            index += step
        }
        canvas.drawLine(sx, 0f, sx, height.toFloat(), handlePaint)
        canvas.drawLine(ex, 0f, ex, height.toFloat(), handlePaint)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val left = 12f
        val usable = (width - 24f).coerceAtLeast(1f)
        when (event.action) {
            MotionEvent.ACTION_DOWN -> {
                val f = ((event.x - left) / usable).coerceIn(0f, 1f)
                draggingStart = abs(f - startFraction) <= abs(f - endFraction)
                draggingEnd = !draggingStart
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                val f = ((event.x - left) / usable).coerceIn(0f, 1f)
                if (draggingStart) startFraction = min(f, endFraction - 0.02f).coerceAtLeast(0f)
                if (draggingEnd) endFraction = max(f, startFraction + 0.02f).coerceAtMost(1f)
                invalidate()
                return true
            }
            MotionEvent.ACTION_UP -> {
                if (snapToGrid) {
                    val beats = max(1, (loopSeconds * bpm / 60f).toInt())
                    startFraction = (kotlin.math.round(startFraction * beats) / beats.toFloat()).coerceIn(0f, 0.98f)
                    endFraction = (kotlin.math.round(endFraction * beats) / beats.toFloat()).coerceIn(startFraction + 0.02f, 1f)
                }
                draggingStart = false
                draggingEnd = false
                invalidate()
                return true
            }
        }
        return true
    }
}
