#include <jni.h>
#include <oboe/Oboe.h>
#include <atomic>
#include <algorithm>
#include <array>
#include <memory>
#include <cmath>
#include <utility>

namespace {
constexpr int32_t kRate = 48000;
constexpr int32_t kMaxFrames = kRate * 60;

class LoopEngine final : public oboe::AudioStreamDataCallback {
public:
    LoopEngine() {
        for (auto &track : tracks_) {
            track.reset(new std::atomic<float>[kMaxFrames]);
            for (int i = 0; i < kMaxFrames; ++i) track[i].store(0.0f);
        }
        for (auto &range : ranges_) { range.first.store(0); range.second.store(kMaxFrames); }
        for (auto &offset : offsets_) offset.store(0);
        for (auto &gain : gains_) gain.store(1.0f);
        for (auto &muted : muted_) muted.store(false);
    }

    bool open(int32_t inputDeviceId, int32_t outputDeviceId, int32_t monitorDeviceId) {
        oboe::AudioStreamBuilder out;
        out.setDirection(oboe::Direction::Output)
           ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
           ->setSharingMode(oboe::SharingMode::Shared)
           ->setFormat(oboe::AudioFormat::Float)
           ->setChannelCount(2)->setSampleRate(kRate)->setDataCallback(this);
        if (outputDeviceId >= 0) out.setDeviceId(outputDeviceId);
        auto result = out.openStream(output_);
        if (result != oboe::Result::OK || !output_) return false;

        if (monitorDeviceId >= 0 && monitorDeviceId != outputDeviceId) {
            oboe::AudioStreamBuilder monitor;
            monitor.setDirection(oboe::Direction::Output)
                ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
                ->setSharingMode(oboe::SharingMode::Shared)
                ->setFormat(oboe::AudioFormat::Float)
                ->setChannelCount(2)->setSampleRate(kRate)->setDataCallback(this);
            monitor.setDeviceId(monitorDeviceId);
            result = monitor.openStream(monitor_);
            if (result == oboe::Result::OK && monitor_) {
                monitorFramePosition_.store(transportFrames_.load());
            } else {
                monitor_.reset();
            }
        }

        oboe::AudioStreamBuilder in;
        in.setDirection(oboe::Direction::Input)
          ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
          ->setSharingMode(oboe::SharingMode::Shared)
          ->setFormat(oboe::AudioFormat::Float)
          ->setChannelCount(1)->setSampleRate(kRate)->setDataCallback(this);
        if (inputDeviceId >= 0) in.setDeviceId(inputDeviceId);
        result = in.openStream(input_);
        if (result != oboe::Result::OK || !input_) {
            // Retry with the device's native input rate if 48 kHz low-latency input is unavailable.
            input_.reset();
            in.setPerformanceMode(oboe::PerformanceMode::None);
            in.setSampleRate(0);
            result = in.openStream(input_);
        }
        if (result != oboe::Result::OK || !input_) { output_->close(); output_.reset(); return false; }
        inputRate_.store(input_->getSampleRate(), std::memory_order_relaxed);
        inputPhase_ = 0.0;

        if (output_->requestStart() != oboe::Result::OK ||
            input_->requestStart() != oboe::Result::OK) {
            close();
            return false;
        }
        if (monitor_) {
            monitorFramePosition_.store(transportFrames_.load());
            if (monitor_->requestStart() != oboe::Result::OK) {
                monitor_->close();
                monitor_.reset();
            }
        }
        return true;
    }

    void close() {
        recording_.store(-1);
        playing_.store(false);
        if (input_) { input_->requestStop(); input_->close(); input_.reset(); }
        if (monitor_) { monitor_->requestStop(); monitor_->close(); monitor_.reset(); }
        if (output_) { output_->requestStop(); output_->close(); output_.reset(); }
    }

    bool reconfigure(int32_t inputDeviceId, int32_t outputDeviceId, int32_t monitorDeviceId) {
        const bool wasPlaying = playing_.load();
        close();
        const bool ok = open(inputDeviceId, outputDeviceId, monitorDeviceId);
        if (ok) playing_.store(wasPlaying);
        return ok;
    }

    void setFixedFrames(int frames) { fixedFrames_.store(std::clamp(frames, 0, kMaxFrames)); }
    void setBpm(int bpm) { bpm_.store(std::clamp(bpm, 40, 240)); }
    void setMetronome(bool enabled) { metronomeEnabled_.store(enabled); }
    void setTrackGain(int track, float gain) { if (track >= 0 && track < 3) gains_[track].store(std::clamp(gain, 0.0f, 2.0f)); }
    float trackGain(int track) const { return track >= 0 && track < 3 ? gains_[track].load() : 1.0f; }
    void setTrackMuted(int track, bool muted) { if (track >= 0 && track < 3) muted_[track].store(muted); }
    bool trackMuted(int track) const { return track >= 0 && track < 3 && muted_[track].load(); }
    float masterPeak() const { return masterPeak_.load(); }
    void setMasterGain(float gain) { masterGain_.store(std::clamp(gain, 0.0f, 2.0f)); }
    float masterGain() const { return masterGain_.load(); }
    int64_t transportFrames() const { return transportFrames_.load(); }
    void setTrackOffset(int track, float fraction) {
        if (track < 0 || track > 2) return;
        const int loop = loopFrames_.load();
        if (loop <= 0) return;
        float normalized = std::fmod(fraction, 1.0f);
        if (normalized < 0.0f) normalized += 1.0f;
        offsets_[track].store(static_cast<int>(std::round(normalized * loop)) % loop);
    }
    float trackOffset(int track) const {
        if (track < 0 || track > 2) return 0.0f;
        const int loop = loopFrames_.load();
        return loop > 0 ? static_cast<float>(offsets_[track].load()) / loop : 0.0f;
    }
    void setTrackRange(int track, float start, float end) {
        if (track < 0 || track > 2) return;
        const int loop = loopFrames_.load();
        if (loop <= 0) return;
        const float s = std::clamp(start, 0.0f, 1.0f);
        const float e = std::clamp(end, s + 0.01f, 1.0f);
        ranges_[track].first.store(static_cast<int>(s * loop));
        ranges_[track].second.store(std::max(static_cast<int>(s * loop) + 1, static_cast<int>(e * loop)));
    }

    bool startRecord(int track) {
        if (track < 0 || track > 2 || recording_.load() != -1) return false;
        if (track == 0) {
            if (loopFrames_.load() > 0) return false;
            captureCount_.store(0);
            ranges_[0].first.store(0);
            ranges_[0].second.store(kMaxFrames);
            recording_.store(0);
            return true;
        }
        const int loop = loopFrames_.load();
        if (loop <= 0) return false;
        captureStart_.store(loopPosition_.load() % loop);
        capturePosition_.store(0);
        captureCount_.store(0);
        muted_[track].store(false);
        ranges_[track].first.store(0);
        ranges_[track].second.store(loop);
        offsets_[track].store(0);
        recording_.store(track);
        return true;
    }

    int stopRecord() {
        const int track = recording_.exchange(-1);
        if (track < 0) return 0;
        const int count = captureCount_.load();
        if (track == 0) {
            if (count < 2048) { loopFrames_.store(0); return 0; }
            loopFrames_.store(count);
            loopPosition_.store(0);
            ranges_[0].second.store(count);
            offsets_[0].store(0);
        }
        if (count > 0) playing_.store(true);
        return count;
    }

    bool play() {
        // Start the transport even before a master loop exists. Track 1 can be
        // recorded while PLAY is visibly running; playback begins once captured.
        playing_.store(true);
        return true;
    }
    void stop() { playing_.store(false); }

    void clear(int track) {
        if (track < 0 || track > 2) return;
        const int clearFrames = track == 0 ? std::clamp(captureCount_.load(), 0, kMaxFrames)
                                           : std::clamp(loopFrames_.load(), 0, kMaxFrames);
        for (int i = 0; i < clearFrames; ++i) tracks_[track][i].store(0.0f, std::memory_order_relaxed);
        ranges_[track].first.store(0);
        ranges_[track].second.store(kMaxFrames);
        offsets_[track].store(0);
        if (track == 0) {
            loopFrames_.store(0);
            loopPosition_.store(0);
            playing_.store(false);
            recording_.store(-1);
        }
    }

    bool isRecording() const { return recording_.load() != -1; }
    float inputLevel() const { return inputPeak_.load(); }
    bool isPlaying() const { return playing_.load(); }
    bool dualOutputActive() const { return monitor_ != nullptr; }
    float seconds() const { return static_cast<float>(loopFrames_.load()) / kRate; }

    jfloatArray waveform(JNIEnv *env, int track, int buckets) {
        if (track < 0 || track > 2 || buckets <= 0) return env->NewFloatArray(0);
        const int length = loopFrames_.load();
        if (length <= 0) return env->NewFloatArray(0);
        const int count = std::min(buckets, length);
        jfloatArray result = env->NewFloatArray(count);
        if (!result) return nullptr;
        std::unique_ptr<jfloat[]> values(new jfloat[count]);
        for (int b = 0; b < count; ++b) {
            const int begin = (b * length) / count;
            const int end = std::max(begin + 1, ((b + 1) * length) / count);
            float peak = 0.0f;
            for (int i = begin; i < end && i < length; ++i)
                peak = std::max(peak, std::abs(tracks_[track][i].load(std::memory_order_relaxed)));
            values[b] = peak;
        }
        env->SetFloatArrayRegion(result, 0, count, values.get());
        return result;
    }

    oboe::DataCallbackResult onAudioReady(oboe::AudioStream *stream, void *data, int32_t frames) override {
        if (stream->getDirection() == oboe::Direction::Input) {
            const auto *input = static_cast<const float *>(data);
            const int track = recording_.load(std::memory_order_relaxed);
            float peak = 0.0f;
            for (int i = 0; i < frames; ++i) peak = std::max(peak, std::abs(input[i]));
            inputPeak_.store(peak, std::memory_order_relaxed);
            if (track >= 0) {
                const int loop = loopFrames_.load(std::memory_order_relaxed);
                int count = captureCount_.load(std::memory_order_relaxed);
                int capturePos = capturePosition_.load(std::memory_order_relaxed);
                const int start = captureStart_.load(std::memory_order_relaxed);
                const int fixed = track == 0 ? fixedFrames_.load(std::memory_order_relaxed) : 0;
                const int inputRate = std::max(1, inputRate_.load(std::memory_order_relaxed));
                const double outputSamplesPerInput = static_cast<double>(kRate) / inputRate;
                // Keep recordings on the engine's 48 kHz timeline if Android falls
                // back to the device-native microphone sample rate.
                for (int i = 0; i < frames; ++i) {
                    inputPhase_ += outputSamplesPerInput;
                    while (inputPhase_ >= 1.0) {
                        if (fixed > 0 && count >= fixed) break;
                        if (track == 0 && count >= kMaxFrames) break;
                        if (track == 0) {
                            tracks_[0][count++].store(input[i], std::memory_order_relaxed);
                        } else {
                            if (loop <= 0) break;
                            const int index = (start + capturePos) % loop;
                            const float previous = tracks_[track][index].load(std::memory_order_relaxed);
                            tracks_[track][index].store(std::clamp(previous + input[i] * 0.75f, -1.0f, 1.0f), std::memory_order_relaxed);
                            if (++capturePos >= loop) capturePos = 0;
                            if (count < kMaxFrames) ++count;
                        }
                        inputPhase_ -= 1.0;
                    }
                    if ((fixed > 0 && count >= fixed) || (track == 0 && count >= kMaxFrames)) break;
                }
                captureCount_.store(count, std::memory_order_relaxed);
                if (track > 0) capturePosition_.store(capturePos, std::memory_order_relaxed);
                if (track == 0 && fixed > 0 && count >= fixed) {
                    if (count >= 2048) {
                        loopFrames_.store(count, std::memory_order_relaxed);
                        loopPosition_.store(0, std::memory_order_relaxed);
                        ranges_[0].second.store(count, std::memory_order_relaxed);
                    }
                    int expected = track;
                    if (recording_.compare_exchange_strong(expected, -1) && track == 0)
                        playing_.store(true, std::memory_order_relaxed);
                }
            }
            return oboe::DataCallbackResult::Continue;
        }

        auto *output = static_cast<float *>(data);
        const int channels = stream->getChannelCount();
        const bool monitorStream = monitor_ && stream == monitor_.get();
        const int bpm = bpm_.load();
        const int64_t beatFrames = static_cast<int64_t>(kRate) * 60 / std::max(1, bpm);
        const bool clickOn = metronomeEnabled_.load();
        const float masterGain = masterGain_.load(std::memory_order_relaxed);
        const int loop = loopFrames_.load();

        if (monitorStream) {
            // Best-effort second physical output: mirror the master mix to the
            // selected headphone device. Android/OEM routing may still reject
            // simultaneous speaker + headset playback.
            int pos = loopPosition_.load();
            const int64_t frame = transportFrames_.load();
            std::array<int, 3> blockOffsets{}, blockStarts{}, blockEnds{};
            std::array<float, 3> blockGains{};
            std::array<bool, 3> blockMutes{};
            for (int t = 0; t < 3; ++t) {
                blockOffsets[t] = offsets_[t].load(std::memory_order_relaxed);
                blockStarts[t] = ranges_[t].first.load(std::memory_order_relaxed);
                blockEnds[t] = ranges_[t].second.load(std::memory_order_relaxed);
                blockGains[t] = gains_[t].load(std::memory_order_relaxed);
                blockMutes[t] = muted_[t].load(std::memory_order_relaxed);
            }
            for (int f = 0; f < frames; ++f) {
                float mixed = 0.0f;
                if (playing_.load() && loop > 0) {
                    for (int t = 0; t < 3; ++t) {
                        int source = (pos - blockOffsets[t]) % loop;
                        if (source < 0) source += loop;
                        if (source >= blockStarts[t] && source < blockEnds[t] && source < kMaxFrames && !blockMutes[t])
                            mixed += tracks_[t][source].load(std::memory_order_relaxed) * blockGains[t];
                    }
                    if (++pos >= loop) pos = 0;
                }
                if (clickOn && beatFrames > 0) {
                    const int64_t beatPos = (frame + f) % beatFrames;
                    if (beatPos < 1700) {
                        const double envelope = 1.0 - static_cast<double>(beatPos) / 1700.0;
                        const double frequency = ((frame + f) / beatFrames) % 4 == 0 ? 1750.0 : 1350.0;
                        mixed += static_cast<float>(std::sin(6.283185307179586 * frequency * beatPos / kRate) * envelope * 0.32);
                    }
                }
                mixed = std::max(-0.95f, std::min(0.95f, mixed * masterGain * 0.72f));
                for (int c = 0; c < channels; ++c) output[f * channels + c] = mixed;
            }
            return oboe::DataCallbackResult::Continue;
        }

        std::array<int, 3> blockOffsets{}, blockStarts{}, blockEnds{};
        std::array<float, 3> blockGains{};
        std::array<bool, 3> blockMutes{};
        for (int t = 0; t < 3; ++t) {
            blockOffsets[t] = offsets_[t].load(std::memory_order_relaxed);
            blockStarts[t] = ranges_[t].first.load(std::memory_order_relaxed);
            blockEnds[t] = ranges_[t].second.load(std::memory_order_relaxed);
            blockGains[t] = gains_[t].load(std::memory_order_relaxed);
            blockMutes[t] = muted_[t].load(std::memory_order_relaxed);
        }
        const int64_t frameBase = transportFrames_.fetch_add(frames);
        int pos = loopPosition_.load();
        float blockPeak = 0.0f;
        for (int f = 0; f < frames; ++f) {
            float mixed = 0.0f;
            if (playing_.load() && loop > 0) {
                for (int t = 0; t < 3; ++t) {
                    int source = (pos - blockOffsets[t]) % loop;
                    if (source < 0) source += loop;
                    if (source >= blockStarts[t] && source < blockEnds[t] && source < kMaxFrames && !blockMutes[t])
                        mixed += tracks_[t][source].load(std::memory_order_relaxed) * blockGains[t];
                }
                if (++pos >= loop) pos = 0;
            }
            if (clickOn && !monitor_ && beatFrames > 0) {
                const int64_t beatPos = (frameBase + f) % beatFrames;
                if (beatPos < 1700) {
                    const double envelope = 1.0 - static_cast<double>(beatPos) / 1700.0;
                    const double frequency = ((frameBase + f) / beatFrames) % 4 == 0 ? 1750.0 : 1350.0;
                    mixed += static_cast<float>(std::sin(6.283185307179586 * frequency * beatPos / kRate) * envelope * 0.32);
                }
            }
            mixed = std::max(-0.95f, std::min(0.95f, mixed * masterGain * 0.72f));
            blockPeak = std::max(blockPeak, std::abs(mixed));
            for (int c = 0; c < channels; ++c) output[f * channels + c] = mixed;
        }
        masterPeak_.store(blockPeak, std::memory_order_relaxed);
        loopPosition_.store(pos);
        return oboe::DataCallbackResult::Continue;
    }

private:
    std::array<std::unique_ptr<std::atomic<float>[]>, 3> tracks_;
    std::array<std::pair<std::atomic<int>, std::atomic<int>>, 3> ranges_;
    std::array<std::atomic<int>, 3> offsets_;
    std::array<std::atomic<float>, 3> gains_;
    std::array<std::atomic<bool>, 3> muted_;
    std::shared_ptr<oboe::AudioStream> output_, input_, monitor_;
    std::atomic<int> loopFrames_{0}, loopPosition_{0}, recording_{-1};
    std::atomic<int> captureCount_{0}, captureStart_{0}, capturePosition_{0}, fixedFrames_{0};
    std::atomic<int> bpm_{120};
    std::atomic<int64_t> transportFrames_{0}, monitorFramePosition_{0};
    std::atomic<bool> playing_{false}, metronomeEnabled_{false};
    std::atomic<float> inputPeak_{0.0f}, masterPeak_{0.0f}, masterGain_{1.0f};
    std::atomic<int> inputRate_{kRate};
    double inputPhase_ = 0.0;
};

LoopEngine *engine = nullptr;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_smaxloop_beta_AudioEngine_init(JNIEnv *, jobject, jint inputDeviceId, jint outputDeviceId, jint monitorDeviceId) {
    if (engine) return JNI_TRUE;
    engine = new LoopEngine();
    if (!engine->open(inputDeviceId, outputDeviceId, monitorDeviceId)) { delete engine; engine = nullptr; return JNI_FALSE; }
    return JNI_TRUE;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_smaxloop_beta_AudioEngine_reconfigure(JNIEnv *, jobject, jint inputDeviceId, jint outputDeviceId, jint monitorDeviceId) {
    return engine && engine->reconfigure(inputDeviceId, outputDeviceId, monitorDeviceId) ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_smaxloop_beta_AudioEngine_startRecord(JNIEnv *, jobject, jint track) {
    return engine && engine->startRecord(track) ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT jint JNICALL
Java_com_smaxloop_beta_AudioEngine_stopRecord(JNIEnv *, jobject) {
    return engine ? engine->stopRecord() : 0;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_smaxloop_beta_AudioEngine_startPlayback(JNIEnv *, jobject) {
    return engine && engine->play() ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_stopPlayback(JNIEnv *, jobject) { if (engine) engine->stop(); }
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_clearTrack(JNIEnv *, jobject, jint track) { if (engine) engine->clear(track); }
extern "C" JNIEXPORT jboolean JNICALL
Java_com_smaxloop_beta_AudioEngine_isRecording(JNIEnv *, jobject) {
    return engine && engine->isRecording() ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_smaxloop_beta_AudioEngine_isPlaying(JNIEnv *, jobject) {
    return engine && engine->isPlaying() ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_smaxloop_beta_AudioEngine_isDualOutputActive(JNIEnv *, jobject) {
    return engine && engine->dualOutputActive() ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_setBpm(JNIEnv *, jobject, jint bpm) { if (engine) engine->setBpm(bpm); }
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_setMetronomeEnabled(JNIEnv *, jobject, jboolean enabled) { if (engine) engine->setMetronome(enabled == JNI_TRUE); }
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_setTrackGain(JNIEnv *, jobject, jint track, jfloat gain) { if (engine) engine->setTrackGain(track, gain); }
extern "C" JNIEXPORT jfloat JNICALL
Java_com_smaxloop_beta_AudioEngine_getTrackGain(JNIEnv *, jobject, jint track) { return engine ? engine->trackGain(track) : 1.0f; }
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_setTrackMuted(JNIEnv *, jobject, jint track, jboolean muted) { if (engine) engine->setTrackMuted(track, muted == JNI_TRUE); }
extern "C" JNIEXPORT jboolean JNICALL
Java_com_smaxloop_beta_AudioEngine_isTrackMuted(JNIEnv *, jobject, jint track) { return engine && engine->trackMuted(track) ? JNI_TRUE : JNI_FALSE; }
extern "C" JNIEXPORT jfloat JNICALL
Java_com_smaxloop_beta_AudioEngine_getMasterPeak(JNIEnv *, jobject) { return engine ? engine->masterPeak() : 0.0f; }
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_setMasterGain(JNIEnv *, jobject, jfloat gain) { if (engine) engine->setMasterGain(gain); }
extern "C" JNIEXPORT jfloat JNICALL
Java_com_smaxloop_beta_AudioEngine_getMasterGain(JNIEnv *, jobject) { return engine ? engine->masterGain() : 1.0f; }
extern "C" JNIEXPORT jlong JNICALL
Java_com_smaxloop_beta_AudioEngine_getTransportFrames(JNIEnv *, jobject) { return engine ? engine->transportFrames() : 0; }
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_setTrackOffset(JNIEnv *, jobject, jint track, jfloat fraction) { if (engine) engine->setTrackOffset(track, fraction); }
extern "C" JNIEXPORT jfloat JNICALL
Java_com_smaxloop_beta_AudioEngine_getTrackOffset(JNIEnv *, jobject, jint track) { return engine ? engine->trackOffset(track) : 0.0f; }
extern "C" JNIEXPORT jfloat JNICALL
Java_com_smaxloop_beta_AudioEngine_getInputLevel(JNIEnv *, jobject) {
    return engine ? engine->inputLevel() : 0.0f;
}
extern "C" JNIEXPORT jfloat JNICALL
Java_com_smaxloop_beta_AudioEngine_loopSeconds(JNIEnv *, jobject) {
    return engine ? engine->seconds() : 0.0f;
}
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_setFixedRecordFrames(JNIEnv *, jobject, jint frames) {
    if (engine) engine->setFixedFrames(frames);
}
extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_smaxloop_beta_AudioEngine_getWaveform(JNIEnv *env, jobject, jint track, jint buckets) {
    return engine ? engine->waveform(env, track, buckets) : env->NewFloatArray(0);
}
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_setTrackRange(JNIEnv *, jobject, jint track, jfloat start, jfloat end) {
    if (engine) engine->setTrackRange(track, start, end);
}
extern "C" JNIEXPORT void JNICALL
Java_com_smaxloop_beta_AudioEngine_shutdown(JNIEnv *, jobject) {
    if (engine) { engine->close(); delete engine; engine = nullptr; }
}
