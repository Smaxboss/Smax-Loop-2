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
import android.graphics.drawable.GradientDrawable
import android.media.AudioDeviceInfo
import android.media.AudioManager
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
import android.widget.SeekBar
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
    private lateinit var micLevelMeter: MicLevelMeterView
    private lateinit var masterLevelMeter: DbLevelMeterView
    private val trackTitles = mutableListOf<TextView>()
    private var selectedMicDeviceId = -1
    private var selectedOutputDeviceId = -1
    private var selectedMonitorDeviceId = -1
    private val recButtons = mutableListOf<Button>()
    private val handler = Handler(Looper.getMainLooper())
    private var activeTrack = -1
    private var engineReady = false
    private var bpm = 120
    private var bars = 4
    private var fixedMode = false
    private var metronomeOn = false
    private var countInOn = true
    private var darkMode = false
    private var lastTap = 0L
    private val tapIntervals = mutableListOf<Long>()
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
                micLevelMeter.setLevel(AudioEngine.getInputLevel())
                masterLevelMeter.setDb(AudioEngine.getMasterPeak())
                beatReference.update(bpm, AudioEngine.getTransportFrames(), metronomeOn || AudioEngine.isPlaying() || AudioEngine.isRecording())
            }
            handler.postDelayed(this, 100)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        darkMode = getPreferences(Context.MODE_PRIVATE).getBoolean("dark_mode", false)
        buildUi()
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 41)
        } else initializeAudio()
        handler.post(poll)
    }

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()
    private fun params(w: Int = -1, h: Int = -2) = LinearLayout.LayoutParams(w, h)

    private fun bg() = if (darkMode) Color.rgb(20, 19, 32) else Color.rgb(249, 247, 253)
    private fun cardBg() = if (darkMode) Color.rgb(34, 32, 51) else Color.WHITE
    private fun ink() = if (darkMode) Color.rgb(247, 244, 255) else Color.rgb(39, 32, 58)
    private fun muted() = if (darkMode) Color.rgb(173, 164, 195) else Color.rgb(126, 116, 145)
    private fun accent() = Color.rgb(132, 91, 220)
    private fun softAccent() = if (darkMode) Color.rgb(67, 53, 99) else Color.rgb(241, 234, 255)
    private fun roundBg(color: Int, radius: Int = 18) = GradientDrawable().apply {
        setColor(color)
        cornerRadius = dp(radius).toFloat()
    }
    private fun textLabel(value: String, size: Float = 14f, color: Int = ink(), bold: Boolean = false) =
        TextView(this).apply {
            text = value
            textSize = size
            setTextColor(color)
            if (bold) setTypeface(typeface, android.graphics.Typeface.BOLD)
        }
    private fun makeCard(padding: Int = 16) = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(padding), dp(padding), dp(padding), dp(padding))
        background = roundBg(cardBg(), 22)
        elevation = dp(if (darkMode) 0 else 2).toFloat()
    }

    private fun buildUi() {
        trackTitles.clear()
        recButtons.clear()
        val page = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(18), dp(18), dp(18), dp(28))
            setBackgroundColor(bg())
        }
        val header = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        val brand = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        brand.addView(textLabel("Smax Loop", 25f, ink(), true), params())
        brand.addView(textLabel("LOOP  ·  CREATE  ·  PERFORM", 10f, muted()), params())
        header.addView(brand, LinearLayout.LayoutParams(0, -2, 1f))
        header.addView(actionButton("⚙") { showAppSettings() }.apply {
            textSize = 20f
            backgroundTintList = ColorStateList.valueOf(softAccent())
            setTextColor(accent())
        }, params(dp(46), dp(44)))
        page.addView(header, params().apply { bottomMargin = dp(18) })

        val loopCard = makeCard(18)
        val loopTop = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        loopTop.addView(textLabel("MASTER LOOP", 11f, muted(), true), LinearLayout.LayoutParams(0, -2, 1f))
        loopTop.addView(textLabel(if (engineReady && AudioEngine.isPlaying()) "PLAYING" else "STUDIO", 10f, accent(), true).apply {
            setPadding(dp(10), dp(6), dp(10), dp(6))
            background = roundBg(softAccent(), 30)
        })
        loopCard.addView(loopTop, params())
        val tempoRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, dp(10), 0, dp(2))
        }
        tempoRow.addView(actionButton("−") { setBpm(bpm - 1) }.apply {
            backgroundTintList = ColorStateList.valueOf(softAccent()); setTextColor(accent()); textSize = 20f
        }, params(dp(46), dp(44)))
        bpmLabel = textLabel(bpm.toString() + " BPM", 28f, ink(), true).apply { gravity = Gravity.CENTER }
        tempoRow.addView(bpmLabel, LinearLayout.LayoutParams(0, dp(48), 1f))
        tempoRow.addView(actionButton("+") { setBpm(bpm + 1) }.apply {
            backgroundTintList = ColorStateList.valueOf(softAccent()); setTextColor(accent()); textSize = 20f
        }, params(dp(46), dp(44)))
        loopCard.addView(tempoRow, params())
        val tempoFooter = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER }
        tempoFooter.addView(actionButton("TAP TEMPO") { tapTempo() }.apply {
            backgroundTintList = ColorStateList.valueOf(bg()); setTextColor(muted())
        }, LinearLayout.LayoutParams(0, dp(36), 1f))
        tempoFooter.addView(actionButton("RESET") { setBpm(120) }.apply {
            backgroundTintList = ColorStateList.valueOf(bg()); setTextColor(muted())
        }, LinearLayout.LayoutParams(0, dp(36), 1f).apply { leftMargin = dp(8) })
        loopCard.addView(tempoFooter, params().apply { topMargin = dp(8) })
        beatReference = BeatReferenceView(this)
        loopCard.addView(beatReference, params(-1, dp(38)).apply { topMargin = dp(12) })
        loopInfo = textLabel("LOOP  ·  NOT SET", 11f, muted()).apply {
            gravity = Gravity.CENTER
            setPadding(0, dp(8), 0, 0)
        }
        loopCard.addView(loopInfo, params())
        page.addView(loopCard, params().apply { bottomMargin = dp(16) })

        val sectionHeader = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        sectionHeader.addView(textLabel("Your tracks", 18f, ink(), true), LinearLayout.LayoutParams(0, -2, 1f))
        sectionHeader.addView(textLabel("Tap a name to mute", 11f, muted()), params())
        page.addView(sectionHeader, params().apply { bottomMargin = dp(10) })

        val trackColors = intArrayOf(Color.rgb(155, 119, 235), Color.rgb(82, 190, 174), Color.rgb(239, 155, 111))
        for (i in 0..2) {
            val card = makeCard(14)
            val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
            row.addView(TextView(this).apply {
                text = "≋"
                textSize = 23f
                gravity = Gravity.CENTER
                setTextColor(trackColors[i])
                background = roundBg(if (darkMode) Color.rgb(53, 47, 72) else Color.rgb(246, 241, 255), 14)
            }, params(dp(42), dp(42)))
            val title = textLabel("Track " + (i + 1) + "  ·  " + if (i == 0) "Master" else "Overdub", 14f, ink(), true).apply {
                setPadding(dp(10), dp(8), dp(4), dp(8))
                setOnClickListener { toggleTrackMute(i) }
                setOnLongClickListener { showTrackVolume(i); true }
            }
            trackTitles.add(title)
            row.addView(title, LinearLayout.LayoutParams(0, -2, 1f))
            val rec = actionButton("REC") { onRecordPressed(i) }.apply {
                backgroundTintList = ColorStateList.valueOf(if (i == 0) Color.rgb(252, 231, 238) else softAccent())
                setTextColor(if (i == 0) Color.rgb(205, 73, 111) else accent())
                textSize = 11f
            }
            recButtons.add(rec)
            row.addView(rec, params(dp(76), dp(40)))
            card.addView(row, params())
            val actions = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(52), dp(4), 0, 0)
            }
            actions.addView(actionButton("VOLUME") { showTrackVolume(i) }.apply {
                backgroundTintList = ColorStateList.valueOf(bg()); setTextColor(muted())
            }, LinearLayout.LayoutParams(0, dp(34), 1f))
            actions.addView(actionButton("EDIT") { openEditor(i) }.apply {
                backgroundTintList = ColorStateList.valueOf(bg()); setTextColor(muted())
            }, LinearLayout.LayoutParams(0, dp(34), 1f).apply { leftMargin = dp(6) })
            actions.addView(actionButton("CLEAR") { clearTrack(i) }.apply {
                backgroundTintList = ColorStateList.valueOf(bg()); setTextColor(muted())
            }, LinearLayout.LayoutParams(0, dp(34), 1f).apply { leftMargin = dp(6) })
            card.addView(actions, params().apply { topMargin = dp(8) })
            page.addView(card, params().apply { bottomMargin = dp(10) })
        }

        val meters = makeCard(14)
        status = textLabel("Waiting for microphone permission…", 12f, muted())
        meters.addView(status, params().apply { bottomMargin = dp(6) })
        micLevelMeter = MicLevelMeterView(this)
        meters.addView(micLevelMeter, params(-1, dp(24)))
        masterLevelMeter = DbLevelMeterView(this)
        meters.addView(masterLevelMeter, params(-1, dp(30)).apply { topMargin = dp(6) })
        meters.addView(actionButton("MASTER VOLUME") { showMasterVolume() }.apply {
            backgroundTintList = ColorStateList.valueOf(softAccent()); setTextColor(accent())
        }, params(-1, dp(38)).apply { topMargin = dp(8) })
        page.addView(meters, params().apply { topMargin = dp(4); bottomMargin = dp(14) })

        val transport = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        transport.addView(actionButton("▶  PLAY") { play() }.apply {
            backgroundTintList = ColorStateList.valueOf(accent()); setTextColor(Color.WHITE); textSize = 15f
        }, LinearLayout.LayoutParams(0, dp(56), 1f))
        transport.addView(actionButton("■  STOP") { stopAll() }.apply {
            backgroundTintList = ColorStateList.valueOf(if (darkMode) Color.rgb(70, 58, 82) else Color.rgb(239, 234, 246))
            setTextColor(ink()); textSize = 15f
        }, LinearLayout.LayoutParams(0, dp(56), 1f).apply { leftMargin = dp(10) })
        page.addView(transport, params().apply { bottomMargin = dp(14) })

        val nav = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            background = roundBg(cardBg(), 18)
            setPadding(dp(6), dp(5), dp(6), dp(5))
        }
        nav.addView(actionButton("Mixer") { showMixer() }.apply {
            backgroundTintList = ColorStateList.valueOf(cardBg()); setTextColor(muted())
        }, LinearLayout.LayoutParams(0, dp(42), 1f))
        nav.addView(actionButton("Editor") {
            var selected = 0
            if (engineReady) for (idx in 0..2) {
                if (AudioEngine.getWaveform(idx, 24).any { abs(it) > 0.0001f }) { selected = idx; break }
            }
            openEditor(selected)
        }.apply {
            backgroundTintList = ColorStateList.valueOf(cardBg()); setTextColor(muted())
        }, LinearLayout.LayoutParams(0, dp(42), 1f))
        nav.addView(actionButton("Settings") { showAppSettings() }.apply {
            backgroundTintList = ColorStateList.valueOf(cardBg()); setTextColor(muted())
        }, LinearLayout.LayoutParams(0, dp(42), 1f))
        page.addView(nav, params())

        setContentView(ScrollView(this).apply {
            isFillViewport = true
            clipToPadding = false
            setBackgroundColor(bg())
            addView(page)
        })
        updateModeUi()
        updateBarsUi()
        recButtons.indices.forEach { updateTrackTitle(it) }
    }

    private fun panel() = makeCard(14)

    private fun actionButton(label: String, action: (View) -> Unit) = Button(this).apply {
        text = label
        textSize = if (label == "PLAY" || label == "STOP" || label == "−" || label == "+") 16f else 12f
        isAllCaps = false
        minHeight = dp(36)
        minimumHeight = dp(36)
        setPadding(dp(8), 0, dp(8), 0)
        setTextColor(ink())
        backgroundTintList = ColorStateList.valueOf(if (darkMode) Color.rgb(64, 57, 83) else Color.rgb(241, 237, 248))
        stateListAnimator = null
        setOnClickListener { action(this) }
    }

    private fun showMixer() {
        if (!engineReady) return
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(18), dp(8), dp(18), dp(8)) }
        val master = SeekBar(this).apply { max = 200; progress = (AudioEngine.getMasterGain() * 100f).toInt().coerceIn(0, 200) }
        val masterLabel = textLabel("Master  ·  " + master.progress + "%", 13f, ink(), true)
        box.addView(masterLabel, params())
        box.addView(master, params())
        master.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                AudioEngine.setMasterGain(value / 100f)
                masterLabel.text = "Master  ·  " + value + "%"
            }
            override fun onStartTrackingTouch(bar: SeekBar?) {}
            override fun onStopTrackingTouch(bar: SeekBar?) {}
        })
        for (i in 0..2) {
            val seek = SeekBar(this).apply { max = 200; progress = (AudioEngine.getTrackGain(i) * 100f).toInt().coerceIn(0, 200) }
            val label = textLabel("Track " + (i + 1) + "  ·  " + seek.progress + "%", 13f, ink(), true)
            box.addView(label, params().apply { topMargin = dp(12) })
            box.addView(seek, params())
            seek.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                    AudioEngine.setTrackGain(i, value / 100f)
                    label.text = "Track " + (i + 1) + "  ·  " + value + "%"
                }
                override fun onStartTrackingTouch(bar: SeekBar?) {}
                override fun onStopTrackingTouch(bar: SeekBar?) {}
            })
        }
        AlertDialog.Builder(this).setTitle("Mixer").setView(box).setPositiveButton("Done", null).show()
    }

    private fun showAppSettings() {
        val items = arrayOf(
            if (darkMode) "Switch to Light Mode" else "Switch to Dark Mode",
            "Metronome: " + if (metronomeOn) "On" else "Off",
            "Count-in: " + if (countInOn) "On" else "Off",
            "Recording mode: " + if (fixedMode) "Fixed" else "Free",
            "Loop length: " + bars + " bars",
            "Audio devices"
        )
        AlertDialog.Builder(this).setTitle("Settings").setItems(items) { _, which ->
            when (which) {
                0 -> {
                    darkMode = !darkMode
                    getPreferences(Context.MODE_PRIVATE).edit().putBoolean("dark_mode", darkMode).apply()
                    buildUi()
                }
                1 -> toggleMetronome()
                2 -> {
                    countInOn = !countInOn
                    status.text = "Count-in " + if (countInOn) "enabled." else "disabled."
                }
                3 -> {
                    fixedMode = !fixedMode
                    updateModeUi()
                    status.text = "Recording mode: " + if (fixedMode) "Fixed." else "Free."
                }
                4 -> {
                    bars = if (bars >= 8) 1 else bars + 1
                    updateBarsUi()
                    status.text = "Master loop length set to " + bars + " bars."
                }
                5 -> showAudioDeviceSettings()
            }
        }.setNegativeButton("Close", null).show()
    }

    private fun setBpm(value: Int) {
        bpm = value.coerceIn(40, 240)
        bpmLabel.text = "$bpm BPM"
        if (engineReady) AudioEngine.setBpm(bpm)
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
        if (::modeLabel.isInitialized) modeLabel.text = "RECORD MODE  •  " + if (fixedMode) "FIXED" else "FREE"
    }

    private fun updateBarsUi() {
        if (::barsLabel.isInitialized) barsLabel.text = "$bars BARS"
    }

    private fun toggleMetronome() {
        metronomeOn = !metronomeOn
        if (engineReady) AudioEngine.setMetronomeEnabled(metronomeOn)
        if (::metronomeButton.isInitialized) {
            metronomeButton.text = if (metronomeOn) "ON" else "OFF"
            metronomeButton.backgroundTintList = ColorStateList.valueOf(if (metronomeOn) accent() else softAccent())
        }
        status.text = if (metronomeOn) "Metronome on. Shared with the transport clock." else "Metronome off. Recording remains available."
    }

    private fun selectBestEffortDualOutputs() {
        val manager = getSystemService(Context.AUDIO_SERVICE) as AudioManager
        val outputs = manager.getDevices(AudioManager.GET_DEVICES_OUTPUTS).toList()
        val wiredHeadphones = outputs.firstOrNull {
            it.type == AudioDeviceInfo.TYPE_WIRED_HEADPHONES ||
                it.type == AudioDeviceInfo.TYPE_WIRED_HEADSET ||
                it.type == AudioDeviceInfo.TYPE_USB_HEADSET
        }
        val builtInSpeaker = outputs.firstOrNull { it.type == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER }
        if (wiredHeadphones != null && builtInSpeaker != null) {
            selectedOutputDeviceId = builtInSpeaker.id
            selectedMonitorDeviceId = wiredHeadphones.id
        } else {
            selectedOutputDeviceId = -1
            selectedMonitorDeviceId = -1
        }
    }

    private fun initializeAudio() {
        selectBestEffortDualOutputs()
        status.text = "Starting low-latency audio..."
        Thread {
            val ok = try { AudioEngine.init(selectedMicDeviceId, selectedOutputDeviceId, selectedMonitorDeviceId) } catch (_: Throwable) { false }
            val dualOpened = if (ok) try { AudioEngine.isDualOutputActive() } catch (_: Throwable) { false } else false
            runOnUiThread {
                engineReady = ok
                if (ok) {
                    AudioEngine.setBpm(bpm)
                    AudioEngine.setMetronomeEnabled(metronomeOn)
                }
                status.text = when {
                    !ok -> "Audio could not start. Check microphone access."
                    dualOpened -> "Dual outputs opened. Test speaker and headphones; Android may still limit routing."
                    selectedMonitorDeviceId >= 0 -> "Headphone output could not open. Using the main output."
                    else -> "Audio ready. Connect wired headphones, then reopen AUDIO DEVICES to retry dual output."
                }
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
            else -> if (track == 0) Color.rgb(252, 231, 238) else softAccent()
        }
        button.setTextColor(if (state == "recording") Color.WHITE else if (track == 0) Color.rgb(205, 73, 111) else accent())
        button.backgroundTintList = ColorStateList.valueOf(color)
    }

    private fun showAudioDeviceSettings() {
        AlertDialog.Builder(this)
            .setTitle("AUDIO ROUTING")
            .setItems(arrayOf("Microphone input", "Speaker / main output", "Headphones / second output")) { _, which ->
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
                    2 -> showDevicePicker("HEADPHONES / SECOND OUTPUT", outputs, selectedMonitorDeviceId) {
                        selectedMonitorDeviceId = it
                        restartAudioEngine()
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
        if (activeTrack >= 0) {
            AudioEngine.stopRecord()
            activeTrack = -1
        }
        val wasReady = engineReady
        engineReady = false
        status.text = "Switching audio devices..."
        Thread {
            val ok = try {
                if (wasReady) {
                    AudioEngine.reconfigure(selectedMicDeviceId, selectedOutputDeviceId, selectedMonitorDeviceId)
                } else {
                    AudioEngine.init(selectedMicDeviceId, selectedOutputDeviceId, selectedMonitorDeviceId)
                }
            } catch (_: Throwable) { false }
            runOnUiThread {
                engineReady = ok
                if (ok) {
                    AudioEngine.setBpm(bpm)
                    AudioEngine.setMetronomeEnabled(metronomeOn)
                }
                status.text = if (ok) "Audio devices updated. Existing loops preserved." else "Could not open selected devices. Try System default."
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
        if (track == 0 && countInOn) {
            pendingTrack = track
            setRecButtonState(track, "pending")
            val beatFrames = (48000.0 * 60.0 / bpm).toLong().coerceAtLeast(1L)
            val nowFrame = AudioEngine.getTransportFrames()
            val firstBeat = ((nowFrame / beatFrames) + 1L) * beatFrames
            val startFrame = firstBeat + 4L * beatFrames
            lateinit var countTask: Runnable
            countTask = Runnable {
                if (pendingTrack != track) return@Runnable
                val currentFrame = AudioEngine.getTransportFrames()
                if (currentFrame >= startFrame) {
                    pendingTrack = -1
                    countInTask = null
                    beginRecording(track)
                } else {
                    val count = (((currentFrame - firstBeat).coerceAtLeast(0L) / beatFrames) + 1L).coerceIn(1L, 4L)
                    status.text = "COUNT-IN  •  $count / 4"
                    handler.postDelayed(countTask, 5L)
                }
            }
            countInTask = countTask
            status.text = "COUNT-IN  •  1 / 4"
            handler.post(countTask)
        } else {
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
            } else "Overdubbing freely. Tap STOP REC to finish."
        } else status.text = "Could not start recording."
    }

    private fun play() {
        if (!engineReady) return
        val started = AudioEngine.startPlayback()
        status.text = if (started) "PLAYING. You can record/overdub while playback continues." else "Record Track 1 first."
    }

    private fun stopAll() {
        if (!engineReady) return
        if (pendingTrack >= 0) {
            countInTask?.let { handler.removeCallbacks(it) }
            setRecButtonState(pendingTrack, "idle")
            pendingTrack = -1
            countInTask = null
        }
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

    private fun toggleTrackMute(track: Int) {
        if (!engineReady) return
        val muted = !AudioEngine.isTrackMuted(track)
        AudioEngine.setTrackMuted(track, muted)
        updateTrackTitle(track)
        status.text = if (muted) "Track 0" + (track + 1) + " muted." else "Track 0" + (track + 1) + " playing."
    }

    private fun updateTrackTitle(track: Int) {
        if (track !in trackTitles.indices) return
        val muted = engineReady && AudioEngine.isTrackMuted(track)
        trackTitles[track].text = "Track " + (track + 1) + "  ·  " + if (muted) "Muted" else if (track == 0) "Master" else "Overdub"
        trackTitles[track].setTextColor(if (muted) muted() else ink())
    }

    private fun showTrackVolume(track: Int) {
        if (!engineReady) return
        val seek = SeekBar(this).apply {
            max = 200
            progress = (AudioEngine.getTrackGain(track) * 100f).toInt().coerceIn(0, 200)
        }
        val label = TextView(this).apply {
            text = "Volume: " + seek.progress + "%"
            textSize = 14f
            setTextColor(Color.WHITE)
            setPadding(dp(16), dp(8), dp(16), dp(4))
        }
        seek.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                AudioEngine.setTrackGain(track, value / 100f)
                label.text = "Volume: " + value + "%"
            }
            override fun onStartTrackingTouch(bar: SeekBar?) {}
            override fun onStopTrackingTouch(bar: SeekBar?) {}
        })
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(16), dp(8), dp(16), dp(8))
            addView(label, params())
            addView(seek, params())
        }
        AlertDialog.Builder(this).setTitle("TRACK 0" + (track + 1) + " VOLUME")
            .setView(box).setPositiveButton("DONE", null).show()
    }

    private fun showMasterVolume() {
        if (!engineReady) return
        val seek = SeekBar(this).apply {
            max = 200
            progress = (AudioEngine.getMasterGain() * 100f).toInt().coerceIn(0, 200)
        }
        val label = TextView(this).apply {
            text = "Master: " + seek.progress + "%"
            textSize = 14f
            setTextColor(Color.WHITE)
            setPadding(dp(16), dp(8), dp(16), dp(4))
        }
        seek.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                AudioEngine.setMasterGain(value / 100f)
                label.text = "Master: " + value + "%"
            }
            override fun onStartTrackingTouch(bar: SeekBar?) {}
            override fun onStopTrackingTouch(bar: SeekBar?) {}
        })
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(16), dp(8), dp(16), dp(8))
            addView(label, params())
            addView(seek, params())
        }
        AlertDialog.Builder(this).setTitle("MASTER OUTPUT VOLUME")
            .setView(box).setPositiveButton("DONE", null).show()
    }

    private fun openEditor(track: Int) {
        if (!engineReady) return
        val waveform = AudioEngine.getWaveform(track, 220)
        if (waveform.isEmpty() || waveform.all { abs(it) < 0.0001f }) {
            status.text = "This track has no recording yet."
            return
        }
        val view = WaveformView(this, waveform, bpm, AudioEngine.loopSeconds(), AudioEngine.getTrackOffset(track))
        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(12), dp(8), dp(12), dp(8))
            addView(view, params(-1, dp(190)))
            addView(TextView(this@MainActivity).apply {
                text = "Drag the waveform freely to align it by hand."
                textSize = 11f
                setTextColor(Color.LTGRAY)
                setPadding(0, dp(8), 0, 0)
            }, params())
        }
        AlertDialog.Builder(this)
            .setTitle("TRACK 0" + (track + 1) + " EDITOR")
            .setView(container)
            .setPositiveButton("APPLY") { _, _ ->
                AudioEngine.setTrackOffset(track, view.offsetFraction)
                status.text = "Clip position updated."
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
        if (engineReady) AudioEngine.shutdown()
        super.onDestroy()
    }
}

private class MicLevelMeterView(context: Context) : View(context) {
    private val backgroundPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(45, 55, 72) }
    private val levelPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val labelPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.rgb(203, 213, 225)
        textSize = 10f * resources.displayMetrics.density
    }
    private var level = 0f
    fun setLevel(value: Float) {
        level = value.coerceIn(0f, 1f)
        invalidate()
    }
    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val density = resources.displayMetrics.density
        val labelWidth = 72f * density
        val top = 7f * density
        val bottom = height - 7f * density
        canvas.drawText("MIC LEVEL", 0f, bottom, labelPaint)
        val left = labelWidth
        val right = width.toFloat()
        canvas.drawRoundRect(left, top, right, bottom, 5f * density, 5f * density, backgroundPaint)
        val fill = left + (right - left) * level
        levelPaint.color = when {
            level >= 0.90f -> Color.rgb(239, 68, 68)
            level >= 0.65f -> Color.rgb(234, 179, 8)
            else -> Color.rgb(34, 197, 94)
        }
        if (fill > left) canvas.drawRoundRect(left, top, fill, bottom, 5f * density, 5f * density, levelPaint)
    }
}

private class DbLevelMeterView(context: Context) : View(context) {
    private val bg = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(45, 55, 72) }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val label = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.rgb(203, 213, 225)
        textSize = 10f * resources.displayMetrics.density
    }
    private var db = -60f
    fun setDb(peak: Float) {
        db = if (peak <= 0.0001f) -60f else (20.0 * kotlin.math.log10(peak.coerceAtMost(1f).toDouble())).toFloat().coerceIn(-60f, 0f)
        invalidate()
    }
    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val d = resources.displayMetrics.density
        val left = 78f * d
        val right = width - 42f * d
        val top = 8f * d
        val bottom = height - 7f * d
        canvas.drawText("MASTER dBFS", 0f, bottom, label)
        canvas.drawRoundRect(left, top, right, bottom, 5f * d, 5f * d, bg)
        val frac = ((db + 60f) / 60f).coerceIn(0f, 1f)
        fill.color = when { db > -3f -> Color.RED; db > -12f -> Color.YELLOW; else -> Color.GREEN }
        canvas.drawRoundRect(left, top, left + (right - left) * frac, bottom, 5f * d, 5f * d, fill)
        canvas.drawText("%.1f".format(db), right + 4f * d, bottom, label)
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
    private var transportFrames = 0L
    private var running = false
    fun update(newBpm: Int, frames: Long, isRunning: Boolean) {
        bpm = newBpm
        transportFrames = frames
        running = isRunning
        invalidate()
    }
    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val gap = 5f * resources.displayMetrics.density
        val w = (width - gap * 3f) / 4f
        val h = height * 0.58f
        val beatFrames = (48000.0 * 60.0 / bpm.coerceAtLeast(1)).toLong().coerceAtLeast(1L)
        val active = if (running) ((transportFrames / beatFrames) % 4L).toInt() else -1
        for (i in 0..3) {
            val left = i * (w + gap)
            boxPaint.color = if (i == active) Color.rgb(34, 197, 94) else Color.rgb(51, 65, 85)
            canvas.drawRoundRect(left, 0f, left + w, h, 7f, 7f, boxPaint)
            textPaint.color = if (i == active) Color.WHITE else Color.rgb(203, 213, 225)
            canvas.drawText((i + 1).toString(), left + w / 2f, h + textPaint.textSize + 2f, textPaint)
        }
    }
}

private class WaveformView(context: Context, private val samples: FloatArray, private val bpm: Int, private val loopSeconds: Float, initialOffset: Float) : View(context) {
    private val wavePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(56, 189, 248); strokeWidth = 2f }
    private val gridPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(100, 116, 139); strokeWidth = 1f }
    private val downbeatPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(34, 197, 94); strokeWidth = 2f }
    private val centerPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(71, 85, 105); strokeWidth = 1f }
    var offsetFraction = initialOffset.coerceIn(0f, 0.9999f)
        private set
    private var lastTouchX = 0f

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
            canvas.drawLine(x, 8f, x, height - 8f, if (i % 4 == 0) downbeatPaint else gridPaint)
        }
        canvas.drawLine(left, mid, right, mid, centerPaint)
        val step = max(1, samples.size / usable.toInt().coerceAtLeast(1))
        var index = 0
        while (index < samples.size) {
            val sourceFraction = index.toFloat() / samples.size
            var destinationFraction = (sourceFraction + offsetFraction) % 1f
            if (destinationFraction < 0f) destinationFraction += 1f
            val x = left + usable * destinationFraction
            val peak = abs(samples[index]).coerceIn(0f, 1f)
            val h = peak * (height * 0.43f)
            canvas.drawLine(x, mid - h, x, mid + h, wavePaint)
            index += step
        }
        val offsetX = left + usable * offsetFraction
        canvas.drawLine(offsetX, 0f, offsetX, height.toFloat(), downbeatPaint)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val usable = (width - 24f).coerceAtLeast(1f)
        when (event.action) {
            MotionEvent.ACTION_DOWN -> {
                lastTouchX = event.x
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                val delta = (event.x - lastTouchX) / usable
                offsetFraction = (offsetFraction + delta).let { ((it % 1f) + 1f) % 1f }
                lastTouchX = event.x
                invalidate()
                return true
            }
            MotionEvent.ACTION_UP -> {
                invalidate()
                return true
            }
        }
        return true
    }
}
