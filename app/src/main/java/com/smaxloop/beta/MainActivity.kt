package com.smaxloop.beta

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.graphics.Color
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView

class MainActivity : Activity() {
    private lateinit var status: TextView
    private lateinit var loopInfo: TextView
    private val recButtons = mutableListOf<Button>()
    private var activeTrack = -1
    private var engineReady = false
    private val handler = Handler(Looper.getMainLooper())
    private val poll = object : Runnable {
        override fun run() {
            if (engineReady) {
                if (activeTrack >= 1 && !AudioEngine.isRecording()) {
                    recButtons[activeTrack].text = "REC / OVERDUB"
                    activeTrack = -1
                    status.text = "Overdub captured for one loop cycle."
                }
                val seconds = AudioEngine.loopSeconds()
                loopInfo.text = if (seconds > 0f) "MASTER LOOP: %.2f seconds".format(seconds) else "MASTER LOOP: not set"
            }
            handler.postDelayed(this, 120)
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

    private fun buildUi() {
        val page = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(22, 28, 22, 22)
            setBackgroundColor(Color.rgb(17, 20, 29))
        }
        page.addView(TextView(this).apply {
            text = "SMAX LOOP"
            textSize = 29f
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
        }, matchWrap())
        page.addView(TextView(this).apply {
            text = "3-TRACK LOOP STATION  •  BETA 0.1"
            textSize = 12f
            setTextColor(Color.LTGRAY)
            gravity = Gravity.CENTER
            setPadding(0, 6, 0, 20)
        }, matchWrap())
        status = TextView(this).apply {
            text = "Waiting for microphone permission..."
            textSize = 14f
            setTextColor(Color.rgb(255, 205, 100))
            gravity = Gravity.CENTER
            setPadding(8, 10, 8, 10)
        }
        page.addView(status, matchWrap())
        loopInfo = TextView(this).apply {
            text = "MASTER LOOP: not set"
            textSize = 15f
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
            setPadding(0, 8, 0, 18)
        }
        page.addView(loopInfo, matchWrap())

        for (i in 0..2) {
            val card = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(14, 12, 14, 12)
                setBackgroundColor(Color.rgb(35, 40, 54))
            }
            card.addView(TextView(this).apply {
                text = "TRACK 0${i + 1}"
                textSize = 17f
                setTextColor(Color.WHITE)
            }, matchWrap())
            val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            val rec = makeButton(if (i == 0) "REC" else "REC / OVERDUB") { onRecordPressed(i) }
            recButtons.add(rec)
            row.addView(rec, LinearLayout.LayoutParams(0, 54, 2f))
            val clear = makeButton("CLEAR") { clearTrack(i) }
            row.addView(clear, LinearLayout.LayoutParams(0, 54, 1f).apply { leftMargin = 8 })
            card.addView(row, matchWrap())
            page.addView(card, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = 12 })
        }

        val controls = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        controls.addView(makeButton("PLAY") { play() }, LinearLayout.LayoutParams(0, 58, 1f))
        controls.addView(makeButton("STOP") { stopAll() }, LinearLayout.LayoutParams(0, 58, 1f).apply { leftMargin = 8 })
        page.addView(controls, matchWrap())
        page.addView(TextView(this).apply {
            text = "Track 1 sets the loop length. Tracks 2 and 3 capture one cycle. Use wired headphones for best results."
            textSize = 12f
            setTextColor(Color.LTGRAY)
            gravity = Gravity.CENTER
            setPadding(4, 18, 4, 0)
        }, matchWrap())
        setContentView(page)
    }

    private fun matchWrap() = LinearLayout.LayoutParams(-1, -2)
    private fun makeButton(label: String, action: () -> Unit) = Button(this).apply {
        text = label
        textSize = 13f
        isAllCaps = false
        setOnClickListener { action() }
    }

    private fun initializeAudio() {
        status.text = "Starting low-latency audio..."
        Thread {
            val ok = try { AudioEngine.init() } catch (_: Throwable) { false }
            runOnUiThread {
                engineReady = ok
                status.text = if (ok) "Audio ready. Microphone connected." else "Audio could not start. Check microphone access and restart."
                status.setTextColor(if (ok) Color.rgb(115, 220, 160) else Color.rgb(255, 130, 130))
            }
        }.start()
    }

    private fun onRecordPressed(track: Int) {
        if (!engineReady) { status.text = "Audio engine is not ready."; return }
        if (activeTrack == track) {
            val frames = AudioEngine.stopRecord()
            activeTrack = -1
            recButtons[track].text = if (track == 0) "REC" else "REC / OVERDUB"
            status.text = if (track == 0 && frames > 0) "Master loop captured. Press PLAY." else "Recording stopped."
            return
        }
        if (activeTrack != -1) { status.text = "Stop the current recording first."; return }
        if (track > 0 && AudioEngine.loopSeconds() <= 0f) {
            status.text = "Record Track 1 first to create the master loop."
            return
        }
        if (AudioEngine.startRecord(track)) {
            activeTrack = track
            recButtons[track].text = "STOP REC"
            status.text = if (track == 0) "Recording Track 1. Tap STOP REC to finish the master loop." else "Recording one loop cycle..."
        } else status.text = "Could not start recording."
    }

    private fun play() {
        if (!engineReady) return
        status.text = if (AudioEngine.startPlayback()) "Playing synchronized loops." else "Record Track 1 before playback."
    }

    private fun stopAll() {
        if (!engineReady) return
        if (activeTrack != -1) {
            AudioEngine.stopRecord()
            recButtons[activeTrack].text = if (activeTrack == 0) "REC" else "REC / OVERDUB"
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
            recButtons[track].text = if (track == 0) "REC" else "REC / OVERDUB"
        }
        AudioEngine.clearTrack(track)
        status.text = "Track 0${track + 1} cleared."
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == 41 && grantResults.firstOrNull() == PackageManager.PERMISSION_GRANTED) initializeAudio()
        else status.text = "Microphone permission is required."
    }

    override fun onDestroy() {
        handler.removeCallbacks(poll)
        if (engineReady) AudioEngine.shutdown()
        super.onDestroy()
    }
}
