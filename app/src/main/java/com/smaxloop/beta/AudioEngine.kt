package com.smaxloop.beta

internal object AudioEngine {
    init { System.loadLibrary("smaxloop") }
    external fun init(): Boolean
    external fun startRecord(track: Int): Boolean
    external fun stopRecord(): Int
    external fun startPlayback(): Boolean
    external fun stopPlayback()
    external fun clearTrack(track: Int)
    external fun isRecording(): Boolean
    external fun isPlaying(): Boolean
    external fun loopSeconds(): Float
    external fun shutdown()
}
