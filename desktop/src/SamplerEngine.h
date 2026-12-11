#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <atomic>
#include <memory>
#include <algorithm>
#include <cmath>
#include <vector>

class SamplerEngine final {
public:
    static constexpr int kTracks = 16;
    static constexpr int kPads = 8;
    static constexpr int kMaxEvents = 2048;

    struct EventView { int pad = 0, start = 0, end = 0; bool active = false; };

    SamplerEngine() {
        formats.registerBasicFormats();
        for (auto& track : samples)
            for (auto& pad : track) pad.store(nullptr, std::memory_order_relaxed);
        for (auto& track : liveNoteEvent) track.fill(-1);
    }

    bool loadSample(int track, int pad, const juce::File& file, double targetRate) {
        if (!valid(track, pad) || !file.existsAsFile()) return false;
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (!reader || reader->lengthInSamples <= 0 || reader->lengthInSamples > targetRate * 60.0) return false;
        auto sample = std::make_unique<Sample>();
        sample->audio.setSize(2, static_cast<int>(reader->lengthInSamples));
        if (!reader->read(&sample->audio, 0, sample->audio.getNumSamples(), 0, true, true)) return false;
        sample->sourceRate = reader->sampleRate;
        sample->lengthSamples.store(static_cast<int>(reader->lengthInSamples));
        Sample* raw = sample.get();
        if (owners[track][pad]) retiredSamples.push_back(std::move(owners[track][pad]));
        owners[track][pad] = std::move(sample);
        samples[track][pad].store(raw, std::memory_order_release);
        trimStart[track][pad].store(0.0f);
        trimEnd[track][pad].store(1.0f);
        return true;
    }

    int sampleLength(int track,int pad) const noexcept { auto* s=valid(track,pad)?samples[track][pad].load(std::memory_order_acquire):nullptr;return s?s->lengthSamples.load():0; }
    bool startSampleRecording(int track,int pad,double rate) {
        if(!valid(track,pad)||sampleRecordActive.load())return false;
        auto sample=std::make_unique<Sample>();const int capacity=juce::jmax(1,juce::roundToInt((rate>0?rate:48000.0)*10.0));sample->audio.setSize(2,capacity);sample->audio.clear();sample->sourceRate=rate>0?rate:48000.0;sample->name="Recorded sample";
        Sample* raw=sample.get();if(owners[track][pad])retiredSamples.push_back(std::move(owners[track][pad]));owners[track][pad]=std::move(sample);samples[track][pad].store(raw,std::memory_order_release);
        sampleRecordFrames.store(0);sampleRecordCapacity.store(capacity);trimStart[track][pad].store(0.0f,std::memory_order_release);trimEnd[track][pad].store(1.0f,std::memory_order_release);sampleRecordTarget.store(raw,std::memory_order_release);sampleRecordActive.store(true,std::memory_order_release);return true;
    }
    void stopSampleRecording() noexcept { if(!sampleRecordActive.exchange(false))return;auto* s=sampleRecordTarget.exchange(nullptr);if(s)s->lengthSamples.store(sampleRecordFrames.load(),std::memory_order_release); }
    bool isSampleRecording()const noexcept{return sampleRecordActive.load();}
    void captureInput(const float* input,int count) noexcept {auto* s=sampleRecordTarget.load(std::memory_order_acquire);if(!s||!input||count<=0)return;int at=sampleRecordFrames.load(std::memory_order_relaxed);int n=juce::jmin(count,sampleRecordCapacity.load()-at);for(int i=0;i<n;++i){s->audio.setSample(0,at+i,input[i]);s->audio.setSample(1,at+i,input[i]);}sampleRecordFrames.store(at+n,std::memory_order_release);if(at+n>=sampleRecordCapacity.load())stopSampleRecording();}
    const juce::AudioBuffer<float>* getSampleBuffer(int track, int pad) const noexcept {
        if (!valid(track,pad)) return nullptr;
        auto* sample = samples[track][pad].load(std::memory_order_acquire);
        return sample ? &sample->audio : nullptr;
    }
    bool hasSample(int track, int pad) const noexcept {
        return valid(track, pad) && samples[track][pad].load(std::memory_order_acquire) != nullptr;
    }
    juce::String sampleName(int track, int pad) const {
        return valid(track, pad) && owners[track][pad] ? owners[track][pad]->name : juce::String{};
    }
    void setSampleName(int track, int pad, const juce::String& name) {
        if (valid(track, pad) && owners[track][pad]) owners[track][pad]->name = name;
    }
    void setTrim(int track, int pad, float start, float end) noexcept {
        if (!valid(track, pad)) return;
        start = std::clamp(start, 0.0f, 0.999f);
        end = std::clamp(end, start + 0.001f, 1.0f);
        trimStart[track][pad].store(start, std::memory_order_release);
        trimEnd[track][pad].store(end, std::memory_order_release);
    }
    float getTrimStart(int t, int p) const noexcept { return valid(t,p) ? trimStart[t][p].load() : 0.0f; }
    float getTrimEnd(int t, int p) const noexcept { return valid(t,p) ? trimEnd[t][p].load() : 1.0f; }
    void setGate(int t, int p, bool gate) noexcept { if (valid(t,p)) gateMode[t][p].store(gate); }
    bool isGate(int t, int p) const noexcept { return valid(t,p) && gateMode[t][p].load(); }
    float playbackProgress(int t,int p) const noexcept { return valid(t,p)?playbackProgressValue[t][p].load(std::memory_order_relaxed):0.0f; }

    void setSampleRate(double rate) noexcept { currentRate = rate > 0.0 ? rate : 48000.0; }
    void setRecordingTrack(int track) noexcept { recordingTrack.store(track >= 0 && track < kTracks ? track : -1); }
    void stopRecordingTrack(int track, int position) noexcept {
        if (track < 0 || track >= kTracks) return;
        recordingTrack.store(-1, std::memory_order_release);
        for (int pad = 0; pad < kPads; ++pad) push({track, pad, position, false});
    }
    int getRecordingTrack() const noexcept { return recordingTrack.load(); }

    void padDown(int track, int pad, int position) noexcept { push({track,pad,position,true}); }
    void padUp(int track, int pad, int position) noexcept { push({track,pad,position,false}); }

    int addEvent(int track, int pad, int start, int end) noexcept {
        if (track < 0 || track >= kTracks) return -1;
        const int count = eventCounts[track].load(std::memory_order_acquire);
        if (count >= kMaxEvents) return -1;
        auto& e = events[track][count]; e.pad.store(std::clamp(pad,0,kPads-1)); e.start.store(std::max(0,start)); e.end.store(std::max(start+1,end)); e.active.store(true);
        eventCounts[track].store(count+1,std::memory_order_release); return count;
    }
    int eventCount(int track) const noexcept {
        return track >= 0 && track < kTracks ? eventCounts[track].load(std::memory_order_acquire) : 0;
    }
    EventView eventAt(int track, int index) const noexcept {
        if (track < 0 || track >= kTracks || index < 0 || index >= eventCount(track)) return {};
        const auto& e = events[track][index];
        return {e.pad.load(), e.start.load(), e.end.load(), e.active.load()};
    }
    void editEvent(int track, int index, int pad, int start, int end, bool active) noexcept {
        if (track < 0 || track >= kTracks || index < 0 || index >= eventCount(track)) return;
        auto& e = events[track][index];
        e.pad.store(std::clamp(pad,0,kPads-1));
        e.start.store(std::max(0,start));
        e.end.store(std::max(start+1,end));
        e.active.store(active);
    }
    void clearEvents(int track) noexcept {
        if (track < 0 || track >= kTracks) return;
        for (int i=0;i<eventCounts[track].load();++i) events[track][i].active.store(false);
        eventCounts[track].store(0);
        playbackCursor[track].store(0,std::memory_order_release);
    }

    void beginBlock(int transportPosition,int loopLength,bool transportPlaying) noexcept {
        int r = commandRead.load(std::memory_order_relaxed);
        const int w = commandWrite.load(std::memory_order_acquire);
        while (r != w) {
            const Command c = commands[static_cast<size_t>(r)];
            r = (r + 1) % kCommandCapacity;
            if (!valid(c.track,c.pad)) continue;
            const int eventPosition=loopLength>0?transportPosition:c.position;
            if (c.down) {
                int noteIndex = -1;
                const int rec = recordingTrack.load(std::memory_order_relaxed);
                if (rec == c.track) {
                    int count = eventCounts[c.track].load(std::memory_order_relaxed);
                    if (count < kMaxEvents) {
                        auto& e = events[c.track][count];
                        e.pad.store(c.pad); e.start.store(eventPosition); e.end.store(-1);e.skipFirstPlayback.store(transportPlaying);
                        e.active.store(true);
                        eventCounts[c.track].store(count+1,std::memory_order_release);
                        noteIndex = count;
                    }
                }
                startVoice(c.track,c.pad,noteIndex);
                liveNoteEvent[c.track][c.pad] = noteIndex;
            } else {
                const int noteIndex = liveNoteEvent[c.track][c.pad];
                if (noteIndex >= 0 && noteIndex < eventCounts[c.track].load()) {
                    int end=eventPosition;const int start=events[c.track][noteIndex].start.load();if(loopLength>0&&end<start)end+=loopLength;
                    events[c.track][noteIndex].end.store(end,std::memory_order_release);
                }
                liveNoteEvent[c.track][c.pad] = -1;
                if (isGate(c.track,c.pad)) {
                    for (auto& v : voices) if (v.active && v.track==c.track && v.pad==c.pad) v.active=false;
                    playbackProgressValue[c.track][c.pad].store(0.0f,std::memory_order_relaxed);
                }
            }
        }
        commandRead.store(r,std::memory_order_release);
    }

    void renderSample(float& mix, int frame, int loopLength, bool transportPlaying, const bool* arrangementChannels = nullptr) noexcept {
        if (loopLength > 0 && transportPlaying) {
            for (int t=0;t<kTracks;++t) {
                if (arrangementChannels && !arrangementChannels[t]) { playbackCursor[t].store(0, std::memory_order_relaxed); continue; }
                int count=eventCounts[t].load(std::memory_order_acquire);
                if (frame < previousFrame[t]) playbackCursor[t].store(0,std::memory_order_relaxed);
                previousFrame[t]=frame;
                int cursor=playbackCursor[t].load(std::memory_order_relaxed);
                while (cursor<count) {
                    const auto& e=events[t][cursor];
                    if (!e.active.load()) { ++cursor; continue; }
                    const int start=e.start.load();
                    if (start > frame) break;
                    if (start == frame && !e.skipFirstPlayback.exchange(false,std::memory_order_acq_rel)) startVoice(t,e.pad.load(),cursor);
                    ++cursor;
                }
                playbackCursor[t].store(cursor,std::memory_order_relaxed);
            }
        }
        for (auto& v : voices) {
            if (!v.active || v.sample == nullptr) continue;
            if (arrangementChannels && v.noteIndex >= 0 && v.track >= 0 && !arrangementChannels[v.track]) { v.active = false; continue; }
            if (v.noteIndex >= 0 && v.track >= 0) {
                const int end=events[v.track][v.noteIndex].end.load(std::memory_order_acquire);
                if (end >= 0 && frame == (loopLength>0?end%loopLength:end) && isGate(v.track,v.pad)) { v.active=false; continue; }
            }
            const int total=v.sample->audio.getNumSamples();
            if (v.cursor >= v.end) { if(valid(v.track,v.pad))playbackProgressValue[v.track][v.pad].store(0.0f,std::memory_order_relaxed);v.active=false;continue; }
            if(valid(v.track,v.pad)&&v.end>v.begin)playbackProgressValue[v.track][v.pad].store(std::clamp(static_cast<float>((v.cursor-v.begin)/(v.end-v.begin)),0.0f,1.0f),std::memory_order_relaxed);
            const int index=juce::jlimit(0,total-1,static_cast<int>(v.cursor));
            mix += v.sample->audio.getSample(0,index) * 0.75f;
            v.cursor += v.step;
        }
    }

private:
    struct Sample {
        juce::AudioBuffer<float> audio;
        std::atomic<int> lengthSamples{0};
        double sourceRate=48000.0;
        juce::String name;
        std::atomic<float> start{0.0f}, end{1.0f};
    };
    struct Event {
        std::atomic<int> pad{0},start{0},end{-1};
        std::atomic<bool> active{false}; mutable std::atomic<bool> skipFirstPlayback{false};
    };
    struct Command { int track=0,pad=0,position=0; bool down=false; };
    struct Voice { Sample* sample=nullptr; double cursor=0.0,step=1.0; int begin=0,end=0,track=-1,pad=-1,noteIndex=-1; bool active=false; };
    static constexpr int kCommandCapacity=512;
    static bool valid(int t,int p) noexcept { return t>=0&&t<kTracks&&p>=0&&p<kPads; }
    void push(Command c) noexcept {
        const int w=commandWrite.load(std::memory_order_relaxed);
        const int next=(w+1)%kCommandCapacity;
        if(next==commandRead.load(std::memory_order_acquire)) return;
        commands[static_cast<size_t>(w)]=c;
        commandWrite.store(next,std::memory_order_release);
    }
    void startVoice(int track,int pad,int noteIndex) noexcept {
        Sample* s=samples[track][pad].load(std::memory_order_acquire);
        if(!s) return;
        Voice* target=nullptr;
        for(auto& v:voices) if(!v.active){target=&v;break;}
        if(!target) target=&voices[0];
        const int total=juce::jmax(1,s->lengthSamples.load(std::memory_order_acquire));
        const int begin=juce::jlimit(0,total-1,juce::roundToInt(trimStart[track][pad].load()*total));
        const int end=juce::jlimit(begin+1,total,juce::roundToInt(trimEnd[track][pad].load()*total));
        target->sample=s;target->cursor=begin;target->begin=begin;target->end=end;target->step=s->sourceRate/currentRate;playbackProgressValue[track][pad].store(0.0f,std::memory_order_relaxed);
        target->track=track;target->pad=pad;target->noteIndex=noteIndex;target->active=true;
    }

    juce::AudioFormatManager formats;
    std::array<std::array<std::unique_ptr<Sample>,kPads>,kTracks> owners;
    std::vector<std::unique_ptr<Sample>> retiredSamples;
    std::array<std::array<std::atomic<Sample*>,kPads>,kTracks> samples;
    std::array<std::array<std::atomic<float>,kPads>,kTracks> trimStart{},trimEnd{};
    std::array<std::array<std::atomic<bool>,kPads>,kTracks> gateMode{};
    std::array<std::array<std::atomic<float>,kPads>,kTracks> playbackProgressValue{};
    std::array<std::array<Event,kMaxEvents>,kTracks> events;
    std::array<std::atomic<int>,kTracks> eventCounts{};
    std::array<std::array<int,kPads>,kTracks> liveNoteEvent{};
    std::array<std::atomic<int>,kTracks> playbackCursor{};
    std::array<int,kTracks> previousFrame{};
    std::array<Voice,32> voices{};
    std::array<Command,kCommandCapacity> commands{};
    std::atomic<int> commandWrite{0},commandRead{0},recordingTrack{-1};
    std::atomic<Sample*> sampleRecordTarget{nullptr};std::atomic<int> sampleRecordFrames{0},sampleRecordCapacity{0};std::atomic<bool> sampleRecordActive{false};
    double currentRate=48000.0;
};
