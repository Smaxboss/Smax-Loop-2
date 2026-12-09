package com.smaxloop.beta

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.pm.PackageManager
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
                    recButtons[finished].text = recordLabel(finished)
                    status.text = if (finished == 0) "Master loop captured." else "Track captured."
                }
                val seconds = AudioEngine.loopSeconds()
                loopInfo.text = if (seconds > 0f) "LOOP  •  %.2f SEC".format(seconds) else "LOOP  •  NOT SET"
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
        page.addView(rhythmCard, params().apply { bottomMargin = dp(12) })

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
            val manager = getSystemService(Context.AUDIO_SERVICE) as AudioManager
            val headset = manager.getDevices(AudioManager.GET_DEVICES_OUTPUTS).firstOrNull {
                it.type == AudioDeviceInfo.TYPE_WIRED_HEADPHONES ||
                it.type == AudioDeviceInfo.TYPE_WIRED_HEADSET ||
                it.type == AudioDeviceInfo.TYPE_USB_HEADSET
            }
            if (headset == null) {
                status.text = "Connect wired or USB headphones before enabling the metronome."
                return
            }
            try {
                clickPlayer = HeadphoneMetronome(headset, bpm).also { it.start() }
                metronomeOn = true
                metronomeButton.text = "ON"
                status.text = "Click sent to the selected headphone device."
            } catch (_: Throwable) {
                clickPlayer = null
                status.text = "Could not start headphone metronome."
            }
        } else {
            clickPlayer?.stop()
            clickPlayer = null
            metronomeOn = false
            metronomeButton.text = "OFF"
        }
    }

    private fun initializeAudio() {
        status.text = "Starting low-latency audio..."
        Thread {
            val ok = try { AudioEngine.init() } catch (_: Throwable) { false }
            runOnUiThread {
                engineReady = ok
                status.text = if (ok) "Audio ready." else "Audio could not start. Check microphone access."
                status.setTextColor(if (ok) Color.rgb(115, 220, 160) else Color.rgb(255, 130, 130))
            }
        }.start()
    }

    private fun recordLabel(track: Int) = if (track == 0) "REC" else "REC / OVERDUB"

    private fun onRecordPressed(track: Int) {
        if (!engineReady) { status.text = "Audio engine is not ready."; return }
        if (pendingTrack == track) {
            countInTask?.let { handler.removeCallbacks(it) }
            countInTask = null
            pendingTrack = -1
            status.text = "Count-in cancelled."
            return
        }
        if (activeTrack == track) {
            AudioEngine.stopRecord()
            activeTrack = -1
            recButtons[track].text = recordLabel(track)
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
            recButtons[track].text = "CANCEL"
            status.text = "Count-in: 4 beats..."
            val delay = (4 * 60000L / bpm).coerceAtLeast(250L)
            countInTask = Runnable {
                pendingTrack = -1
                countInTask = null
                recButtons[track].text = recordLabel(track)
                beginRecording(track)
            }.also { handler.postDelayed(it, delay) }
        } else {
            if (countInOn && !metronomeOn) status.text = "Turn on the metronome for count-in."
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
            recButtons[track].text = "STOP REC"
            status.text = if (track == 0) {
                if (fixedMode) "Recording $bars bars at $bpm BPM..." else "Free recording. Tap STOP REC when ready."
            } else "Recording one master loop cycle..."
        } else status.text = "Could not start recording."
    }

    private fun play() {
        if (!engineReady) return
        status.text = if (AudioEngine.startPlayback()) "Playing synchronized loops." else "Record Track 1 first."
    }

    private fun stopAll() {
        if (!engineReady) return
        if (activeTrack != -1) {
            AudioEngine.stopRecord()
            recButtons[activeTrack].text = recordLabel(activeTrack)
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
            recButtons[track].text = recordLabel(track)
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

private class HeadphoneMetronome(private val device: AudioDeviceInfo, initialBpm: Int) {
    @Volatile private var running = false
    @Volatile private var bpm = initialBpm
    private var track: AudioTrack? = null
    private var worker: Thread? = null

    fun setBpm(value: Int) { bpm = value.coerceIn(40, 240) }

    fun start() {
        val sampleRate = 48000
        val minBuffer = AudioTrack.getMinBufferSize(sampleRate, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT)
        val audio = AudioTrack.Builder()
            .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ASSISTANCE_SONIFICATION).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build())
            .setAudioFormat(AudioFormat.Builder().setSampleRate(sampleRate).setEncoding(AudioFormat.ENCODING_PCM_16BIT).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build())
            .setBufferSizeInBytes(max(minBuffer, 4096))
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build()
        if (!audio.setPreferredDevice(device)) {
            audio.release()
            throw IllegalStateException("Could not route click to headphones")
        }
        track = audio
        running = true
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
