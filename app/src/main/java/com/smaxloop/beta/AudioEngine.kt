package com.smaxloop.beta

internal object AudioEngine {
    init { System.loadLibrary("smaxloop") }
    external fun init(inputDeviceId: Int, outputDeviceId: Int, monitorDeviceId: Int): Boolean
    external fun reconfigure(inputDeviceId: Int, outputDeviceId: Int, monitorDeviceId: Int): Boolean
    external fun startRecord(track: Int): Boolean
    external fun stopRecord(): Int
    external fun startPlayback(): Boolean
    external fun stopPlayback()
    external fun clearTrack(track: Int)
    external fun isRecording(): Boolean
    external fun isPlaying(): Boolean
    external fun isDualOutputActive(): Boolean
    external fun loopSeconds(): Float
    external fun getInputLevel(): Float
    external fun setBpm(bpm: Int)
    external fun setMetronomeEnabled(enabled: Boolean)
    external fun setTrackGain(track: Int, gain: Float)
    external fun getTrackGain(track: Int): Float
    external fun setTrackMuted(track: Int, muted: Boolean)
    external fun isTrackMuted(track: Int): Boolean
    external fun getMasterPeak(): Float
    external fun setMasterGain(gain: Float)
    external fun getMasterGain(): Float
    external fun getTransportFrames(): Long
    external fun setTrackOffset(track: Int, fraction: Float)
    external fun getTrackOffset(track: Int): Float
    external fun setFixedRecordFrames(frames: Int)
    external fun getWaveform(track: Int, buckets: Int): FloatArray
    external fun setTrackRange(track: Int, start: Float, end: Float)
    external fun shutdown()
}
