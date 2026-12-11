#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "src/SamplerEngine.h"
#include "src/TransportEngine.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

namespace smax {

class LoopEngine final : public juce::AudioIODeviceCallback {
public:
    static constexpr int tracks=16, maxLayers=8, maxSeconds=60, maxArrangementClips=16;
    struct Layer { explicit Layer(int n): data(static_cast<size_t>(n),0.0f) {} std::vector<float> data; std::atomic<bool> active{false}; };
    LoopEngine(){for(auto& t:layers)for(auto& p:t)p.store(nullptr);for(auto& g:gain)g.store(1.0f,std::memory_order_relaxed);}
    void setSamplerEngine(SamplerEngine* value) noexcept { sampler=value; }
    bool record(int track){
        if(track<0||track>=tracks||recording.load()>=0||pending.load()>=0||countInTrack.load()>=0)return false;
        const int slot=next[track].load(); if(slot>=maxLayers)return false;
        auto layer=std::make_unique<Layer>(static_cast<int>(rate.load()*maxSeconds)); Layer* raw=layer.get();
        {const juce::ScopedLock lock(mutex);
         if(recording.load()>=0||pending.load()>=0||countInTrack.load()>=0||next[track].load()!=slot)return false;
         pool[track][slot]=std::move(layer);layers[track][slot].store(raw);
         next[track].store(slot+1);recordSlot.store(slot);written.store(0);
         if(length.load()<=0){
            masterTrack.store(track);recordStart.store(0);clockFrames.store(0);
            const double framesPerBeat=rate.load()*60.0/static_cast<double>(bpm.load());
            targetFrames.store(std::max(1,juce::roundToInt(framesPerBeat*4.0*bars.load())));
            const int countBars=countInBars.load();
            const int countdown=countBars>0?std::max(1,juce::roundToInt(framesPerBeat*4.0*countBars)):0;
            if(countdown>0){countInTrack.store(track);countInRemaining.store(countdown);}
            else recording.store(track);
         } else {pending.store(track);}
        }
        return true;
    }
    void stopRecord(){
        int c=countInTrack.exchange(-1); if(c>=0){countInRemaining.store(0);recordSlot.store(-1);return;}
        int p=pending.exchange(-1); if(p>=0){recordSlot.store(-1);return;}
        int t=recording.exchange(-1); if(t<0)return;
        int n=written.load(),s=recordSlot.exchange(-1);
        if(s>=0)if(auto* l=layers[t][s].load())l->active.store(n>0);
        if(length.load()<=0&&n>128){length.store(n);position.store(0);playing.store(true);}
    }
    void togglePlay(){playing.store(!playing.load());}
    void setArrangementLoop(const ArrangementLoop& loop) noexcept {
        if (loop.enabled && !loop.isValid()) return;
        pendingLoopStart.store(loop.startBar, std::memory_order_relaxed);
        pendingLoopEnd.store(loop.endBarExclusive, std::memory_order_relaxed);
        pendingLoopEnabled.store(loop.enabled, std::memory_order_relaxed);
        transportLoopUpdateRequested.store(true, std::memory_order_release);
    }
    void seekTransportBar(std::int64_t bar) noexcept {
        pendingTransportSeek.store(std::max<std::int64_t>(0, bar) * MusicalTimebase::ticksPerBar(4, 4), std::memory_order_relaxed);
        transportSeekRequested.store(true, std::memory_order_release);
    }
    void setArrangementModeEnabled(bool enabled) noexcept { arrangementModeEnabled.store(enabled, std::memory_order_release); }
    bool arrangementModeActive() const noexcept { return arrangementModeEnabled.load(std::memory_order_acquire); }
    int arrangementPlayPositionFrames() const noexcept {
        const double ticksPerFrame = static_cast<double>(bpm.load()) * MusicalTimebase::ticksPerQuarter / (60.0 * rate.load());
        if (ticksPerFrame <= 0.0) return 0;
        double tick = static_cast<double>(publishedTransportTick.load(std::memory_order_acquire));
        if (publishedLoopEnabled.load(std::memory_order_acquire)) tick -= static_cast<double>(publishedLoopStartTick.load(std::memory_order_relaxed));
        return juce::jmax(0, juce::roundToInt(tick / ticksPerFrame));
    }
    int arrangementLoopLengthFrames() const noexcept {
        const double ticksPerFrame = static_cast<double>(bpm.load()) * MusicalTimebase::ticksPerQuarter / (60.0 * rate.load());
        if (ticksPerFrame <= 0.0) return 1;
        const auto start = publishedLoopStartTick.load(std::memory_order_relaxed);
        const auto end = publishedLoopEndTick.load(std::memory_order_relaxed);
        const auto ticks = publishedLoopEnabled.load(std::memory_order_acquire) ? end - start : MusicalTimebase::ticksPerBar(4, 4) * bars.load();
        return juce::jmax(1, juce::roundToInt(static_cast<double>(ticks) / ticksPerFrame));
    }
    void setChannelArrangementClip(int channel, std::int64_t startBar, int lengthBars, bool enabled) noexcept {
        if (channel < 0 || channel >= tracks || lengthBars < 1) return;
        clipStartTicks[channel][0].store(MusicalTimebase::barToTick(startBar), std::memory_order_relaxed);
        clipEndTicks[channel][0].store(MusicalTimebase::barToTick(startBar + lengthBars), std::memory_order_relaxed);
        clipCounts[channel].store(enabled ? 1 : 0, std::memory_order_release);
    }
    void setChannelArrangementClips(int channel, const std::vector<ArrangementClip>& clips) noexcept {
        if (channel < 0 || channel >= tracks) return;
        const int count = juce::jmin(maxArrangementClips, static_cast<int>(clips.size()));
        for (int i = 0; i < count; ++i) {
            clipStartTicks[channel][static_cast<size_t>(i)].store(MusicalTimebase::barToTick(clips[static_cast<size_t>(i)].startBar), std::memory_order_relaxed);
            clipEndTicks[channel][static_cast<size_t>(i)].store(MusicalTimebase::barToTick(clips[static_cast<size_t>(i)].startBar + clips[static_cast<size_t>(i)].lengthBars), std::memory_order_relaxed);
        }
        clipCounts[channel].store(count, std::memory_order_release);
    }
    void stopAndReturnToStart(){playing.store(false);position.store(0);transportResetRequested.store(true);}
    std::int64_t transportTicks() const noexcept { return publishedTransportTick.load(std::memory_order_acquire); }
    std::int64_t transportBar() const noexcept {
        const auto perBar = MusicalTimebase::ticksPerBar(4, 4);
        return perBar > 0 ? transportTicks() / perBar : 0;
    }
    std::int64_t patternLocalTick(int patternLengthBars) const noexcept {
        return MusicalTimebase::patternLocalTick(transportTicks(), patternLengthBars);
    }
    void clear(int t){
        if(t<0||t>=tracks)return;
        if(countInTrack.load()==t||pending.load()==t||recording.load()==t)stopRecord();
        if(pending.load()==t)pending.store(-1);
        for(int i=0;i<next[t].load();++i)if(auto* p=layers[t][i].load())p->active.store(false);
        if(masterTrack.load()==t){length.store(0);position.store(0);playing.store(false);masterTrack.store(-1);}
    }
    int layerCount(int t)const{int n=0;if(t<0||t>=tracks)return n;for(int i=0;i<next[t].load();++i)if(auto*p=layers[t][i].load())if(p->active.load())++n;return n;}
    int currentRecording()const{return recording.load();}
    int pendingTrack()const{return pending.load();}
    bool isCountingIn()const{return countInTrack.load()>=0;}
    int countInBarsValue()const{return countInBars.load();}
    int countInBeatsRemaining()const{
        if(countInTrack.load()<0)return 0;
        const double framesPerBeat=rate.load()*60.0/static_cast<double>(bpm.load());
        return framesPerBeat>0.0?std::max(1,static_cast<int>(std::ceil(countInRemaining.load()/framesPerBeat))):0;
    }
    void setCountInBars(int v){countInBars.store(std::clamp(v,0,2));}
    bool isPlaying()const{return playing.load();}
    bool canExport()const{return length.load()>0&&recording.load()<0&&pending.load()<0&&countInTrack.load()<0;}
    std::vector<float> renderForExport()const{
        const int len=length.load();std::vector<float> mix(static_cast<size_t>(std::max(0,len)),0.0f);if(len<=0)return mix;
        for(int t=0;t<tracks;++t){if(muted[t].load())continue;const float g=gain[t].load();const int offset=offsetFrames[t].load();
            for(int i=0;i<len;++i){int src=(i-offset)%len;if(src<0)src+=len;float sum=0.0f;
                for(int l=0;l<next[t].load();++l){auto*p=layers[t][l].load();if(p&&p->active.load())sum+=p->data[static_cast<size_t>(src)];}
                mix[static_cast<size_t>(i)]+=sum*g;
            }
        }for(auto&v:mix)v=std::clamp(v,-1.0f,1.0f);return mix;
    }
    int loopLength()const{return length.load();}
    int playPosition()const{return position.load();}
    double sampleRate()const{return rate.load();}
    void setBpm(int v){bpm.store(std::clamp(v,40,240));}
    int getBpm()const{return bpm.load();}
    void setBars(int v){bars.store(std::clamp(v,1,8));}
    int getBars()const{return bars.load();}
    void setMetronome(bool v){metronome.store(v);}
    bool getMetronome()const{return metronome.load();}
    void setOffsetFrames(int t,int v){if(t<0||t>=tracks)return;int len=length.load();if(len<=0){offsetFrames[t].store(0);return;}offsetFrames[t].store(std::clamp(v,-len/2,len/2));}
    int getOffsetFrames(int t)const{return t>=0&&t<tracks?offsetFrames[t].load():0;}
    double getOffsetMs(int t)const{return sampleRate()>0?1000.0*getOffsetFrames(t)/sampleRate():0.0;}
    void resetOffset(int t){if(t>=0&&t<tracks)offsetFrames[t].store(0);}
    void setGain(int t,float v){if(t>=0&&t<tracks)gain[t].store(std::clamp(v,0.0f,2.0f));}
    float getGain(int t)const{return t>=0&&t<tracks?gain[t].load():1.0f;}
    void setMute(int t,bool v){if(t>=0&&t<tracks)muted[t].store(v);}
    bool getMute(int t)const{return t>=0&&t<tracks?muted[t].load():false;}
    std::vector<float> waveform(int t,int buckets=180)const{
        std::vector<float> out;if(t<0||t>=tracks)return out;int len=length.load();if(len<=0)return out;
        out.resize(buckets,0.0f);
        const int offset=offsetFrames[t].load();
        for(int b=0;b<buckets;++b){int a=b*len/buckets,z=std::max(a+1,(b+1)*len/buckets);float peak=0;
            for(int i=a;i<z&&i<len;++i){int src=(i-offset)%len;if(src<0)src+=len;float sum=0;for(int l=0;l<next[t].load();++l){auto*p=layers[t][l].load();if(p&&p->active.load())sum+=p->data[static_cast<size_t>(src)];}peak=std::max(peak,std::abs(sum));}
            out[b]=std::clamp(peak,0.0f,1.0f);
        }return out;
    }
    void audioDeviceAboutToStart(juce::AudioIODevice*d)override{if(d){rate.store(d->getCurrentSampleRate());if(sampler)sampler->setSampleRate(d->getCurrentSampleRate());}}
    void audioDeviceStopped()override{transport.pause();transportWasPlaying=false;}
    void audioDeviceIOCallbackWithContext(const float*const*in,int inCount,float*const*out,int outCount,int n,const juce::AudioIODeviceCallbackContext&)override{
        const float* mic=(inCount>0&&in)?in[0]:nullptr;
        const bool transportPlaying=playing.load(std::memory_order_acquire);
        if(transportResetRequested.exchange(false,std::memory_order_acq_rel))transport.seek(0);
        if(transportLoopUpdateRequested.exchange(false,std::memory_order_acq_rel)){
            ArrangementLoop loop{pendingLoopEnabled.load(std::memory_order_relaxed),pendingLoopStart.load(std::memory_order_relaxed),pendingLoopEnd.load(std::memory_order_relaxed),LoopRestartPolicy::RestartAllPatterns};
            transport.setLoop(loop);
            publishedLoopStartTick.store(MusicalTimebase::barToTick(loop.startBar), std::memory_order_relaxed);
            publishedLoopEndTick.store(MusicalTimebase::barToTick(loop.endBarExclusive), std::memory_order_relaxed);
            publishedLoopEnabled.store(loop.enabled, std::memory_order_release);
        }
        if(transportSeekRequested.exchange(false,std::memory_order_acq_rel))transport.seek(pendingTransportSeek.load(std::memory_order_relaxed));
        transport.setTempo(bpm.load(std::memory_order_relaxed));
        const bool arrangementMode = arrangementModeEnabled.load(std::memory_order_acquire);
        const double ticksPerFrame = static_cast<double>(bpm.load(std::memory_order_relaxed)) * MusicalTimebase::ticksPerQuarter / (60.0 * rate.load());
        if(transportPlaying&&!transportWasPlaying)transport.play();
        else if(!transportPlaying&&transportWasPlaying)transport.pause();
        transportWasPlaying=transportPlaying;
        // Preserve the fractional phase at callback boundaries. Using only the
        // integer tick here would quantize arrangement playback once per block.
        const long double transportBlockStartTick = transport.positionTicksExact();
        const auto activeArrangementLoop = transport.loop();
        if(transportPlaying)publishedTransportTick.store(transport.advanceFrames(n,rate.load()).tick,std::memory_order_release);
        else publishedTransportTick.store(transport.positionTicks(),std::memory_order_release);
        int len=length.load(),pos=position.load();
        const double arrangementBaseTick = activeArrangementLoop.enabled ? static_cast<double>(MusicalTimebase::barToTick(activeArrangementLoop.startBar)) : 0.0;
        const int arrangementSamplerLength = arrangementMode ? juce::jmax(1, juce::roundToInt((activeArrangementLoop.enabled ? static_cast<double>(MusicalTimebase::barToTick(activeArrangementLoop.endBarExclusive) - MusicalTimebase::barToTick(activeArrangementLoop.startBar)) : static_cast<double>(MusicalTimebase::ticksPerBar(4,4) * bars.load())) / juce::jmax(1.0e-9, ticksPerFrame))) : len;
        const int arrangementSamplerStart = arrangementMode ? juce::jmax(0, juce::roundToInt((static_cast<double>(transportBlockStartTick) - arrangementBaseTick) / juce::jmax(1.0e-9, ticksPerFrame))) : pos;
        if(sampler){sampler->captureInput(mic,n);sampler->beginBlock(arrangementMode?arrangementSamplerStart:pos,arrangementMode?arrangementSamplerLength:len,playing.load());}
        for(int i=0;i<n;++i){
            if(countInTrack.load()>=0){
                const int remaining=countInRemaining.fetch_sub(1)-1;
                if(remaining<=0){
                    const int ready=countInTrack.exchange(-1);
                    if(ready>=0){clockFrames.store(-static_cast<long long>(i)-1);written.store(0);recording.store(ready);}
                }
            }
            int active=recording.load();
            if(active<0&&pending.load()>=0&&len>0&&playing.load()&&((pos+i)%len)==0){
                int wanted=pending.exchange(-1);if(wanted>=0){recordStart.store(0);written.store(0);recording.store(wanted);active=wanted;}
            }
            active=recording.load();int slot=recordSlot.load();
            if(active>=0&&slot>=0&&mic){
                auto* dest=layers[active][slot].load();
                if(dest){int at=(active==masterTrack.load()&&len<=0)?written.load():written.load();
                    if(at>=0&&at<(int)dest->data.size())dest->data[static_cast<size_t>(at)]=mic[i];
                    int w=written.fetch_add(1)+1;
                    if(len>0&&w>=len){dest->active.store(true);recording.store(-1);recordSlot.store(-1);}
                    else if(len<=0&&w>=targetFrames.load()){
                        dest->active.store(true);length.store(w);position.store(0);
                        recording.store(-1);recordSlot.store(-1);playing.store(true);
                    }
                }
            }
            float mixed=0.0f;
            const int legacyFrame=len>0?(pos+i)%len:0;
            double arrangementTick = static_cast<double>(transportBlockStartTick + static_cast<long double>(i) * static_cast<long double>(ticksPerFrame));
            if(activeArrangementLoop.enabled && activeArrangementLoop.isValid()){
                const double loopStart = static_cast<double>(MusicalTimebase::barToTick(activeArrangementLoop.startBar));
                const double loopEnd = static_cast<double>(MusicalTimebase::barToTick(activeArrangementLoop.endBarExclusive));
                const double loopTicks = loopEnd - loopStart;
                if(arrangementTick < loopStart) arrangementTick = loopStart;
                if(loopTicks > 0.0 && arrangementTick >= loopEnd) arrangementTick = loopStart + std::fmod(arrangementTick - loopStart, loopTicks);
            }
            std::array<bool,tracks> activeArrangementChannels{};
            std::array<std::int64_t,tracks> activeClipStartTicks{};
            if(arrangementMode){
                for(int t=0;t<tracks;++t){
                    const int count=clipCounts[t].load(std::memory_order_acquire);
                    for(int clip=0;clip<count;++clip){
                        const auto start=clipStartTicks[t][static_cast<size_t>(clip)].load(std::memory_order_relaxed);
                        const auto end=clipEndTicks[t][static_cast<size_t>(clip)].load(std::memory_order_relaxed);
                        if(arrangementTick>=static_cast<double>(start)&&arrangementTick<static_cast<double>(end)){
                            activeArrangementChannels[t]=true;activeClipStartTicks[t]=start;break;
                        }
                    }
                }
            } else activeArrangementChannels.fill(true);
            if(playing.load()&&len>0){
                for(int t=0;t<tracks;++t)if(!muted[t].load()){
                    if(arrangementMode && !activeArrangementChannels[t]) continue;
                    int sourceFrame = legacyFrame;
                    if(arrangementMode){
                        sourceFrame = static_cast<int>(std::floor((arrangementTick - juce::jmax(static_cast<double>(activeClipStartTicks[t]), arrangementBaseTick)) / juce::jmax(1.0e-9, ticksPerFrame))) % len;
                    }
                    sourceFrame=(sourceFrame-offsetFrames[t].load())%len;if(sourceFrame<0)sourceFrame+=len;
                    float trackSum=0;for(int l=0;l<next[t].load();++l){auto*p=layers[t][l].load();if(p&&p->active.load())trackSum+=p->data[static_cast<size_t>(sourceFrame)];}
                    mixed+=trackSum*gain[t].load();
                }
            }
            int samplerFrame = legacyFrame;
            if(arrangementMode){
                samplerFrame = juce::jmax(0, juce::roundToInt((arrangementTick - arrangementBaseTick) / juce::jmax(1.0e-9, ticksPerFrame)));
                if(activeArrangementLoop.enabled && arrangementSamplerLength > 0) samplerFrame %= arrangementSamplerLength;
            }
            if(sampler)sampler->renderSample(mixed,samplerFrame,arrangementMode?arrangementSamplerLength:len,playing.load(),arrangementMode?activeArrangementChannels.data():nullptr);
            if(countInTrack.load()>=0||(metronome.load()&&(recording.load()>=0||playing.load()))){
                const double framesPerBeat=rate.load()*60.0/static_cast<double>(bpm.load());
                const double clock=static_cast<double>(clockFrames.load()+i);
                const auto beatIndex=static_cast<long long>(std::floor(clock/framesPerBeat));
                const double phase=clock-static_cast<double>(beatIndex)*framesPerBeat;
                if(phase<rate.load()*0.032){
                    noiseState^=noiseState<<13;noiseState^=noiseState>>17;noiseState^=noiseState<<5;
                    const float noise=(static_cast<float>(noiseState&0xffff)/32767.5f)-1.0f;
                    const float high=noise-previousNoise*0.82f;previousNoise=noise;
                    const float env=std::exp(static_cast<float>(-phase/(rate.load()*0.009)));
                    const float accent=(beatIndex%4)==0?1.0f:0.72f;mixed+=0.22f*accent*env*high;
                }
            }
            mixed=std::clamp(mixed,-1.0f,1.0f);
            for(int c=0;c<outCount;++c)if(out&&out[c])out[c][i]=mixed;
        }
        if(len>0&&playing.load())position.store((pos+n)%len);
        if(recording.load()>=0||playing.load()||countInTrack.load()>=0)clockFrames.fetch_add(n);
    }
private:
    std::array<std::array<std::unique_ptr<Layer>,maxLayers>,tracks>pool;
    std::array<std::array<std::atomic<Layer*>,maxLayers>,tracks>layers;
    std::array<std::atomic<int>,tracks>next{};
    std::array<std::atomic<float>,tracks>gain{{1.0f,1.0f,1.0f}};
    std::array<std::atomic<int>,tracks>offsetFrames{};
    std::array<std::atomic<bool>,tracks>muted{};
    std::array<std::array<std::atomic<std::int64_t>,maxArrangementClips>,tracks>clipStartTicks{},clipEndTicks{};
    std::array<std::atomic<int>,tracks>clipCounts{};
    std::atomic<bool> arrangementModeEnabled{false};
    std::atomic<bool> publishedLoopEnabled{false};
    std::atomic<std::int64_t> publishedLoopStartTick{0},publishedLoopEndTick{MusicalTimebase::barToTick(4)};
    std::atomic<int>recording{-1},pending{-1},countInTrack{-1},countInRemaining{0},countInBars{1},recordSlot{-1},written{0},recordStart{0},length{0},position{0},masterTrack{-1},bpm{120},bars{2},targetFrames{0};
    std::atomic<long long>clockFrames{0};
    std::atomic<bool>playing{false},metronome{true};
    std::atomic<double>rate{48000};
    uint32_t noiseState{0x6d2b79f5u};float previousNoise{0.0f};
    juce::CriticalSection mutex;
    SamplerEngine* sampler{nullptr};
    TransportEngine transport; // Audio-callback-owned musical clock.
    bool transportWasPlaying{false};
    std::atomic<bool> transportResetRequested{false};
    std::atomic<bool> transportLoopUpdateRequested{false},transportSeekRequested{false},pendingLoopEnabled{false};
    std::atomic<std::int64_t> pendingLoopStart{0},pendingLoopEnd{4},pendingTransportSeek{0};
    std::atomic<std::int64_t> publishedTransportTick{0};
};


} // namespace smax
