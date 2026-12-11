#include <juce_audio_utils/juce_audio_utils.h>
#include "SamplerUI.h"
#include <Velopack.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <wrl/client.h>
#include <filesystem>
#include <thread>
#include <functional>
#include <string>
#include <cwctype>
#include <array>
#include <atomic>
#include <memory>
#include <vector>
#include <algorithm>
#include <cmath>

namespace {
const juce::Colour bg(0xfff7f5fb), panel(0xffffffff), ink(0xff292533), purple(0xff9880d1), muted(0xff817b8d);

class VeloApi {
public:
    using AppRun = decltype(&vpkc_app_run);
    using NewGithubSource = decltype(&vpkc_new_source_github);
    using FreeSource = decltype(&vpkc_free_source);
    using NewManager = decltype(&vpkc_new_update_manager_with_source);
    using FreeManager = decltype(&vpkc_free_update_manager);
    using Check = decltype(&vpkc_check_for_updates);
    using Download = decltype(&vpkc_download_updates);
    using Apply = decltype(&vpkc_wait_exit_then_apply_updates);
    using FreeInfo = decltype(&vpkc_free_update_info);
    using LastError = decltype(&vpkc_get_last_error);
    static VeloApi& instance() { static VeloApi api; return api; }
    bool load() {
        if (module) return true;
        wchar_t exe[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const auto dir = std::filesystem::path(exe).parent_path();
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (ec || !entry.is_regular_file()) continue;
            auto name = entry.path().filename().wstring(), lower=name;
            std::transform(lower.begin(),lower.end(),lower.begin(),std::towlower);
            if (entry.path().extension()==L".dll" && lower.find(L"velopack")!=std::wstring::npos) {
                module=LoadLibraryW(entry.path().c_str());
                if(module) break;
            }
        }
        if(!module) return false;
        appRun=get<AppRun>("vpkc_app_run"); newGithubSource=get<NewGithubSource>("vpkc_new_source_github");
        freeSource=get<FreeSource>("vpkc_free_source"); newManager=get<NewManager>("vpkc_new_update_manager_with_source");
        freeManager=get<FreeManager>("vpkc_free_update_manager"); check=get<Check>("vpkc_check_for_updates");
        download=get<Download>("vpkc_download_updates"); apply=get<Apply>("vpkc_wait_exit_then_apply_updates");
        freeInfo=get<FreeInfo>("vpkc_free_update_info"); lastError=get<LastError>("vpkc_get_last_error");
        return appRun&&newGithubSource&&freeSource&&newManager&&freeManager&&check&&download&&apply&&freeInfo&&lastError;
    }
    void runStartupHook() { if(load()) appRun(nullptr); }
    std::string error() const {
        if(!lastError) return "Velopack is not available.";
        char buffer[2048]{}; lastError(buffer,sizeof(buffer));
        return buffer[0]?buffer:"Unknown updater error.";
    }
    HMODULE module{}; AppRun appRun{}; NewGithubSource newGithubSource{}; FreeSource freeSource{};
    NewManager newManager{}; FreeManager freeManager{}; Check check{}; Download download{};
    Apply apply{}; FreeInfo freeInfo{}; LastError lastError{};
private:
    template<typename T> T get(const char* name) { return reinterpret_cast<T>(GetProcAddress(module,name)); }
};

class LoopEngine final : public juce::AudioIODeviceCallback {
public:
    static constexpr int tracks=3, maxLayers=8, maxSeconds=60;
    struct Layer { explicit Layer(int n): data(static_cast<size_t>(n),0.0f) {} std::vector<float> data; std::atomic<bool> active{false}; };
    LoopEngine(){for(auto& t:layers)for(auto& p:t)p.store(nullptr);}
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
    void togglePlay(){if(length.load()>0)playing.store(!playing.load());}
    void stopAndReturnToStart(){playing.store(false);position.store(0);}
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
    void audioDeviceStopped()override{}
    void audioDeviceIOCallbackWithContext(const float*const*in,int inCount,float*const*out,int outCount,int n,const juce::AudioIODeviceCallbackContext&)override{
        const float* mic=(inCount>0&&in)?in[0]:nullptr;
        int len=length.load(),pos=position.load();
        if(sampler){sampler->captureInput(mic,n);sampler->beginBlock(pos,len,playing.load());}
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
            const int frame=len>0?(pos+i)%len:0;
            if(playing.load()&&len>0){
                for(int t=0;t<tracks;++t)if(!muted[t].load()){
                    int sourceFrame=(frame-offsetFrames[t].load())%len;if(sourceFrame<0)sourceFrame+=len;
                    float trackSum=0;for(int l=0;l<next[t].load();++l){auto*p=layers[t][l].load();if(p&&p->active.load())trackSum+=p->data[static_cast<size_t>(sourceFrame)];}
                    mixed+=trackSum*gain[t].load();
                }
            }
            if(sampler)sampler->renderSample(mixed,frame,len,playing.load());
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
    std::atomic<int>recording{-1},pending{-1},countInTrack{-1},countInRemaining{0},countInBars{1},recordSlot{-1},written{0},recordStart{0},length{0},position{0},masterTrack{-1},bpm{120},bars{2},targetFrames{0};
    std::atomic<long long>clockFrames{0};
    std::atomic<bool>playing{false},metronome{true};
    std::atomic<double>rate{48000};
    uint32_t noiseState{0x6d2b79f5u};float previousNoise{0.0f};
    juce::CriticalSection mutex;
    SamplerEngine* sampler{nullptr};
};

class AudioSettingsPanel final : public juce::Component, private juce::Timer {
public:
    explicit AudioSettingsPanel(juce::AudioDeviceManager& manager)
        : devices(manager), selector(manager,0,2,1,2,false,false,true,false) {
        addAndMakeVisible(selector);
        bufferTitle.setText("Buffer Size",juce::dontSendNotification);
        bufferTitle.setColour(juce::Label::textColourId,ink);
        addAndMakeVisible(bufferTitle);
        bufferValue.setColour(juce::Label::textColourId,ink);
        bufferValue.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(bufferValue);
        bufferSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        bufferSlider.setTextBoxStyle(juce::Slider::NoTextBox,false,0,0);
        bufferSlider.onValueChange=[this]{updateBufferPreview();};
        bufferSlider.onDragEnd=[this]{applyBufferSize();};
        addAndMakeVisible(bufferSlider);
        sampleRateLabel.setColour(juce::Label::textColourId,muted);
        addAndMakeVisible(sampleRateLabel);
        statusLabel.setColour(juce::Label::textColourId,muted);
        addAndMakeVisible(statusLabel);
        refreshDeviceInfo();
        startTimerHz(2);
    }
    ~AudioSettingsPanel() override { stopTimer(); }
    void resized() override {
        auto area=getLocalBounds().reduced(14);
        selector.setBounds(area.removeFromTop(350));
        area.removeFromTop(8);
        auto row=area.removeFromTop(26);
        bufferTitle.setBounds(row.removeFromLeft(120));
        bufferValue.setBounds(row);
        bufferSlider.setBounds(area.removeFromTop(32));
        sampleRateLabel.setBounds(area.removeFromTop(24));
        statusLabel.setBounds(area.removeFromTop(24));
    }
private:
    juce::AudioDeviceManager& devices;
    juce::AudioDeviceSelectorComponent selector;
    juce::Label bufferTitle,bufferValue,sampleRateLabel,statusLabel;
    juce::Slider bufferSlider;
    juce::Array<int> supportedSizes;
    bool updating{false};
    void refreshDeviceInfo() {
        if(bufferSlider.isMouseButtonDown())return;
        auto* device=devices.getCurrentAudioDevice();
        if(device==nullptr){
            supportedSizes.clear();
            bufferSlider.setEnabled(false);
            bufferValue.setText("Unavailable",juce::dontSendNotification);
            sampleRateLabel.setText("Sample Rate: unavailable",juce::dontSendNotification);
            return;
        }
        supportedSizes=device->getAvailableBufferSizes();
        std::sort(supportedSizes.begin(),supportedSizes.end());
        const int current=device->getCurrentBufferSizeSamples();
        updating=true;
        if(supportedSizes.size()>0){
            bufferSlider.setRange(0,supportedSizes.size()-1,1);
            int selected=0;
            for(int i=0;i<supportedSizes.size();++i)
                if(supportedSizes.getReference(i)==current){selected=i;break;}
            bufferSlider.setValue(selected,juce::dontSendNotification);
            bufferSlider.setEnabled(supportedSizes.size()>1);
            bufferValue.setText(juce::String(current)+" samples",juce::dontSendNotification);
        }else{
            bufferSlider.setEnabled(false);
            bufferValue.setText(juce::String(current)+" samples",juce::dontSendNotification);
        }
        sampleRateLabel.setText("Sample Rate: "+juce::String(device->getCurrentSampleRate(),0)+" Hz",juce::dontSendNotification);
        updating=false;
    }
    void updateBufferPreview() {
        if(updating||supportedSizes.isEmpty())return;
        const int index=juce::jlimit(0,supportedSizes.size()-1,juce::roundToInt(bufferSlider.getValue()));
        bufferValue.setText(juce::String(supportedSizes.getReference(index))+" samples",juce::dontSendNotification);
    }
    void applyBufferSize() {
        if(updating||supportedSizes.isEmpty())return;
        const int index=juce::jlimit(0,supportedSizes.size()-1,juce::roundToInt(bufferSlider.getValue()));
        juce::AudioDeviceManager::AudioDeviceSetup setup;
        devices.getAudioDeviceSetup(setup);
        setup.bufferSize=supportedSizes.getReference(index);
        const auto error=devices.setAudioDeviceSetup(setup,true);
        if(error.isNotEmpty()){
            statusLabel.setText(error,juce::dontSendNotification);
            refreshDeviceInfo();
            return;
        }
        statusLabel.setText("Buffer updated",juce::dontSendNotification);
        refreshDeviceInfo();
    }
    void timerCallback() override { refreshDeviceInfo(); }
};

class Main final : public juce::Component, private juce::Timer {
public:
    Main(){
        setSize(1020,720);setWantsKeyboardFocus(true);engine.setSamplerEngine(&sampler);devices.initialise(1,2,nullptr,true);devices.addAudioCallback(&engine);
        title.setText("Smax Loop",juce::dontSendNotification);title.setFont(juce::Font(juce::FontOptions(30,juce::Font::bold)));title.setColour(juce::Label::textColourId,ink);addAndMakeVisible(title);button(backToLooper,"←  LOOPER",[this]{showLooper();});backToLooper.setVisible(false);
        button(play,"PLAY", [this]{engine.togglePlay();});
        button(stop,"STOP", [this]{engine.stopAndReturnToStart();});
        button(settings,"AUDIO SETTINGS",[this]{audioSettings();});
        button(update,"CHECK FOR UPDATES",[this]{checkForUpdates();});
        button(exportButton,"EXPORT",[this]{showExportMenu();});
        button(metro,"METRONOME ON",[this]{engine.setMetronome(!engine.getMetronome());metro.setButtonText(engine.getMetronome()?"METRONOME ON":"METRONOME OFF");});
        button(tap,"TAP TEMPO",[this]{tapTempo();});
        barsLabel.setText("BARS",juce::dontSendNotification);barsLabel.setColour(juce::Label::textColourId,ink);addAndMakeVisible(barsLabel);
        barsBox.addItem("1",1);barsBox.addItem("2",2);barsBox.addItem("4",4);barsBox.addItem("8",8);barsBox.setSelectedId(2);barsBox.setWantsKeyboardFocus(false);barsBox.onChange=[this]{engine.setBars(barsBox.getSelectedId());};addAndMakeVisible(barsBox);engine.setBars(2);
        bpmLabel.setText("BPM",juce::dontSendNotification);bpmLabel.setColour(juce::Label::textColourId,ink);addAndMakeVisible(bpmLabel);
        bpmReadout.setText("120",juce::dontSendNotification);bpmReadout.setFont(juce::Font(juce::FontOptions(17,juce::Font::bold)));bpmReadout.setColour(juce::Label::textColourId,ink);bpmReadout.setJustificationType(juce::Justification::centred);addAndMakeVisible(bpmReadout);
        bpmValue.setRange(40,240,1);bpmValue.setValue(120);bpmValue.setSliderStyle(juce::Slider::IncDecButtons);bpmValue.setWantsKeyboardFocus(false);bpmValue.setTextBoxStyle(juce::Slider::NoTextBox,false,0,0);bpmValue.onValueChange=[this]{engine.setBpm((int)bpmValue.getValue());};addAndMakeVisible(bpmValue);
        button(countIn,"COUNT-IN: 1 BAR",[this]{int next=engine.countInBarsValue()==0?1:engine.countInBarsValue()==1?2:0;engine.setCountInBars(next);countIn.setButtonText(next==0?"COUNT-IN: OFF":"COUNT-IN: "+juce::String(next)+" BAR"+(next==1?"":"S"));});
        for(int i=0;i<3;++i){
            rows[i].label.setText("TRACK "+juce::String(i+1),juce::dontSendNotification);rows[i].label.setFont(juce::Font(juce::FontOptions(16,juce::Font::bold)));rows[i].label.setColour(juce::Label::textColourId,ink);addAndMakeVisible(rows[i].label);
            button(rows[i].rec,"REC",[this,i]{if(engine.currentRecording()==i||engine.pendingTrack()==i)engine.stopRecord();else if(!engine.record(i))status.setText("Cannot start recording. Check loop / layer limit.",juce::dontSendNotification);});
            button(rows[i].sampler,"SAMPLER",[this,i]{openSampler(i);});
            button(rows[i].clear,"CLEAR",[this,i]{engine.clear(i);sampler.clearEvents(i);});
            button(rows[i].mute,juce::String::fromUTF8("\xF0\x9F\x94\x8A"),[this,i]{engine.setMute(i,!engine.getMute(i));rows[i].mute.setButtonText(engine.getMute(i)?juce::String::fromUTF8("\xF0\x9F\x94\x87"):juce::String::fromUTF8("\xF0\x9F\x94\x8A"));rows[i].mute.setTooltip(engine.getMute(i)?"Unmute track":"Mute track");});
            rows[i].volumeValue.setText("0.0 dB",juce::dontSendNotification);rows[i].volumeValue.setColour(juce::Label::textColourId,muted);rows[i].volumeValue.setJustificationType(juce::Justification::centredRight);rows[i].volumeValue.setTooltip("Double-click to reset volume to 0 dB");rows[i].volumeValue.addMouseListener(this,false);addAndMakeVisible(rows[i].volumeValue);
            rows[i].volume.setRange(-20.0,20.0,0.1);rows[i].volume.setValue(0.0);rows[i].volume.setSliderStyle(juce::Slider::LinearHorizontal);rows[i].volume.setWantsKeyboardFocus(false);rows[i].volume.setTextBoxStyle(juce::Slider::NoTextBox,false,0,0);rows[i].volume.onValueChange=[this,i]{const float db=(float)rows[i].volume.getValue();engine.setGain(i,juce::Decibels::decibelsToGain(db));rows[i].volumeValue.setText(juce::String(db,1)+" dB",juce::dontSendNotification);};addAndMakeVisible(rows[i].volume);
        }
        status.setColour(juce::Label::textColourId,muted);addAndMakeVisible(status);startTimerHz(20);grabKeyboardFocus();
    }
    ~Main()override{stopTimer();if(exportThread.joinable())exportThread.join();devices.removeAudioCallback(&engine);}
    bool keyPressed(const juce::KeyPress& key)override{if(key.getKeyCode()==juce::KeyPress::spaceKey){engine.togglePlay();return true;}return false;}
    void paint(juce::Graphics&g)override{
        g.fillAll(bg);
        // Smax Loop logo: align its 68px tile with the app title.
        constexpr float logoX=34.0f, logoY=34.0f, logoScale=0.68f;
        auto logoTile=juce::Rectangle<float>(logoX,logoY,68.0f,68.0f);
        g.setColour(juce::Colour(0xffeee8fa));g.fillRoundedRectangle(logoTile,18.0f);
        auto px=[](float x){return logoX+x*logoScale;};
        auto py=[](float y){return logoY+y*logoScale;};
        juce::Path mark;
        mark.startNewSubPath(px(61),py(7));mark.lineTo(px(39),py(29));mark.lineTo(px(59),py(36));mark.lineTo(px(45),py(52));
        mark.startNewSubPath(px(12),py(61));mark.lineTo(px(30),py(45));mark.lineTo(px(43),py(56));mark.lineTo(px(61),py(42));mark.lineTo(px(82),py(61));
        mark.startNewSubPath(px(35),py(70));mark.lineTo(px(46),py(70));
        mark.startNewSubPath(px(58),py(70));mark.lineTo(px(69),py(70));
        mark.startNewSubPath(px(12),py(79));mark.lineTo(px(34),py(96));mark.lineTo(px(50),py(78));mark.lineTo(px(68),py(91));mark.lineTo(px(87),py(76));
        g.setColour(juce::Colour(0xff8065bd));
        g.strokePath(mark,juce::PathStrokeType(2.8f,juce::PathStrokeType::curved,juce::PathStrokeType::rounded));
        auto card=getLocalBounds().toFloat().reduced(22).withTrimmedTop(112);g.setColour(panel);g.fillRoundedRectangle(card,18);g.setColour(juce::Colour(0xffe9e4f0));g.drawRoundedRectangle(card,18,1);
        if(activeSamplerTrack<0)for(int i=0;i<3;++i){auto r=trackArea[i].toFloat();g.setColour(juce::Colour(0xfff3f0f8));g.fillRoundedRectangle(r,12);g.setColour(juce::Colour(0xffddd5ed));g.drawLine(r.getX()+12,r.getCentreY(),r.getRight()-12,r.getCentreY(),1);
            const int loopBars=engine.getBars();
            const int totalBeats=std::max(1,loopBars*4);
            const float gridLeft=r.getX()+12.0f, gridWidth=r.getWidth()-24.0f;
            for(int beat=0;beat<=totalBeats;++beat){
                const float x=gridLeft+gridWidth*static_cast<float>(beat)/totalBeats;
                g.setColour((beat%4)==0?juce::Colour(0xffb6a4d9):juce::Colour(0x557f70a0));
                g.drawLine(x,r.getY()+5.0f,x,r.getBottom()-5.0f,(beat%4)==0?1.6f:0.8f);
                if((beat%4)==0&&beat<totalBeats){g.setFont(juce::Font(juce::FontOptions(10.0f)));g.drawText(juce::String(beat/4+1),juce::Rectangle<float>(x+3,r.getY()+3,18,12).toNearestInt(),juce::Justification::centredLeft);}
            }
            auto wave=engine.waveform(i,180);if(!wave.empty()){g.setColour(purple);float step=(r.getWidth()-24.0f)/wave.size();for(size_t k=0;k<wave.size();++k){float h=std::max(1.0f,wave[k]*(r.getHeight()*0.42f));float x=r.getX()+12+step*k;g.drawLine(x,r.getCentreY()-h,x,r.getCentreY()+h,1.5f);}}
            // Draw a lightweight playhead only on tracks that contain recorded audio.
            const int loopLength=engine.loopLength();
            if(loopLength>0&&engine.layerCount(i)>0){
                const float playheadX=gridLeft+gridWidth*static_cast<float>(engine.playPosition())/static_cast<float>(loopLength);
                g.setColour(juce::Colour(0xff8065bd).withAlpha(0.18f));
                g.fillRect(juce::Rectangle<float>(playheadX-4.0f,r.getY()+2.0f,8.0f,r.getHeight()-4.0f));
                g.setColour(juce::Colour(0xff7250b5));
                g.drawLine(playheadX,r.getY()+2.0f,playheadX,r.getBottom()-2.0f,2.2f);
                g.fillEllipse(playheadX-4.0f,r.getY()+1.0f,8.0f,8.0f);
            }
            g.setColour(muted);g.setFont(juce::Font(juce::FontOptions(11.0f)));
            auto offsetText="OFFSET "+juce::String(engine.getOffsetMs(i),1)+" ms  ·  drag to align  ·  double-click to reset";
            g.drawText(offsetText,r.toNearestInt().reduced(8,3).removeFromTop(17),juce::Justification::topRight);
            if(engine.pendingTrack()==i){g.setColour(purple);g.drawText("WAITING FOR LOOP START",r.toNearestInt(),juce::Justification::centred);}
            else if(engine.isCountingIn()&&engine.currentRecording()<0){g.setColour(purple);g.drawText("COUNT-IN  "+juce::String(engine.countInBeatsRemaining()),r.toNearestInt().removeFromTop(20),juce::Justification::centred);}
            else if(engine.currentRecording()==i){g.setColour(juce::Colour(0xffd9485f));g.drawText("RECORDING",r.toNearestInt().removeFromTop(20),juce::Justification::centred);}
        }
    }
    void mouseDown(const juce::MouseEvent& e)override{
        if(engine.loopLength()<=0)return;
        for(int i=0;i<3;++i)if(trackArea[i].contains(e.getPosition())){
            draggingTrack=i;dragStartX=e.x;dragStartOffset=engine.getOffsetFrames(i);return;
        }
    }
    void mouseDrag(const juce::MouseEvent& e)override{
        if(draggingTrack<0||engine.loopLength()<=0)return;
        const double precision=e.mods.isShiftDown()?0.0005:0.005;
        const int delta=juce::roundToInt((e.x-dragStartX)*engine.sampleRate()*precision);
        int target=dragStartOffset+delta;
        engine.setOffsetFrames(draggingTrack,target);
    }
    void mouseUp(const juce::MouseEvent&)override{draggingTrack=-1;}
    void mouseDoubleClick(const juce::MouseEvent& e)override{
        for(int i=0;i<3;++i)if(e.eventComponent==&rows[i].volumeValue){
            rows[i].volume.setValue(0.0,juce::sendNotificationSync);
            return;
        }
        for(int i=0;i<3;++i)if(trackArea[i].contains(e.getPosition())){engine.resetOffset(i);return;}
    }
    void resized()override{
        auto b=getLocalBounds().reduced(34);auto header=b.removeFromTop(68);title.setBounds(header.withX(118).withWidth(std::max(0,getWidth()-300)));backToLooper.setBounds(header.removeFromRight(126).reduced(0,15));b.removeFromTop(12);
        auto top=b.removeFromTop(44);play.setBounds(top.removeFromLeft(72));stop.setBounds(top.removeFromLeft(62).reduced(2,0));metro.setBounds(top.removeFromLeft(112).reduced(3,0));bpmLabel.setBounds(top.removeFromLeft(32));bpmReadout.setBounds(top.removeFromLeft(42));bpmValue.setBounds(top.removeFromLeft(54));barsLabel.setBounds(top.removeFromLeft(38));barsBox.setBounds(top.removeFromLeft(54).reduced(2,4));tap.setBounds(top.removeFromLeft(70).reduced(2,0));countIn.setBounds(top.removeFromLeft(102).reduced(2,0));settings.setBounds(top.removeFromRight(132));update.setBounds(top.removeFromRight(142));b.removeFromTop(16);
        for(int i=0;i<3;++i){auto row=b.removeFromTop(145);rows[i].label.setBounds(row.removeFromLeft(92).withHeight(28).translated(0,4));rows[i].rec.setBounds(row.removeFromLeft(76).withHeight(32).translated(0,4));rows[i].mute.setBounds(row.removeFromLeft(48).withHeight(32).translated(0,4));rows[i].sampler.setBounds(row.removeFromLeft(88).withHeight(32).translated(0,4));row.removeFromRight(18);rows[i].clear.setBounds(row.removeFromRight(72).withHeight(32));auto volumeRow=row.removeFromBottom(30).reduced(10,0);rows[i].volumeValue.setBounds(volumeRow.removeFromRight(62));rows[i].volume.setBounds(volumeRow);trackArea[i]=row.reduced(4,5);}
        auto statusRow=b.removeFromTop(32);status.setBounds(statusRow.removeFromLeft(statusRow.getWidth()-112));exportButton.setBounds(statusRow.removeFromRight(100).reduced(0,1));if(activeSamplerTrack>=0){auto samplerArea=getLocalBounds().reduced(34);samplerArea.removeFromTop(126);if(samplerPages[static_cast<size_t>(activeSamplerTrack)])samplerPages[static_cast<size_t>(activeSamplerTrack)]->setBounds(samplerArea);}
    }
private:
    struct Row{juce::Label label,volumeValue;juce::TextButton rec,clear,mute,sampler;juce::Slider volume;};
    int draggingTrack{-1},dragStartX{0},dragStartOffset{0};
    LoopEngine engine;SamplerEngine sampler;juce::AudioDeviceManager devices;juce::Label title,status,bpmLabel,bpmReadout,barsLabel;juce::Slider bpmValue;juce::ComboBox barsBox;juce::TextButton play,stop,settings,update,exportButton,metro,tap,countIn;double lastTapMs{0.0};std::vector<double>tapIntervals;std::atomic<bool> updateBusy{false},exportBusy{false};std::array<Row,3>rows;std::array<juce::Rectangle<int>,3>trackArea;std::array<std::unique_ptr<SamplerPanel>,3>samplerPages;juce::TextButton backToLooper;int activeSamplerTrack{-1};std::unique_ptr<juce::FileChooser> exportChooser;std::thread exportThread;

    static bool writeMp3(const juce::File& file,const std::vector<float>& mono,double sourceRate,juce::String& error){
        using Microsoft::WRL::ComPtr;
        HRESULT co=CoInitializeEx(nullptr,COINIT_MULTITHREADED);const bool uninit=SUCCEEDED(co);
        HRESULT hr=MFStartup(MF_VERSION,MFSTARTUP_FULL);if(FAILED(hr)){if(uninit)CoUninitialize();error="Windows Media Foundation could not start.";return false;}
        bool ok=false;ComPtr<IMFSinkWriter> writer;ComPtr<IMFMediaType> outType,inType;
        do{
            hr=MFCreateSinkWriterFromURL(file.getFullPathName().toWideCharPointer(),nullptr,nullptr,&writer);if(FAILED(hr))break;
            hr=MFCreateMediaType(&outType);if(FAILED(hr))break;
            outType->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio);outType->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_MP3);
            outType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,2);outType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,44100);
            outType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,16000);outType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,1);
            outType->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX,TRUE);
            DWORD stream=0;hr=writer->AddStream(outType.Get(),&stream);if(FAILED(hr))break;
            hr=MFCreateMediaType(&inType);if(FAILED(hr))break;
            inType->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio);inType->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_PCM);
            inType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,2);inType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,44100);
            inType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,16);inType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,4);
            inType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,176400);inType->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX,TRUE);
            hr=writer->SetInputMediaType(stream,inType.Get(),nullptr);if(FAILED(hr))break;
            hr=writer->BeginWriting();if(FAILED(hr))break;
            std::vector<float> resampled;resampled.resize(static_cast<size_t>(std::max(1,juce::roundToInt(mono.size()*44100.0/sourceRate))));
            // The source mix is resampled to 44.1 kHz for broad MP3 encoder compatibility.
            const double ratio=sourceRate/44100.0;
            for(size_t i=0;i<resampled.size();++i){double p=i*ratio;size_t a=std::min(static_cast<size_t>(p),mono.size()-1),b=std::min(a+1,mono.size()-1);float f=static_cast<float>(p-a);resampled[i]=mono[a]+(mono[b]-mono[a])*f;}
            const DWORD chunk=4096;LONGLONG frame=0;const LONGLONG total=static_cast<LONGLONG>(resampled.size());
            while(frame<total){DWORD count=static_cast<DWORD>(std::min<LONGLONG>(chunk,total-frame));ComPtr<IMFMediaBuffer> buffer;ComPtr<IMFSample> sample;
                hr=MFCreateMemoryBuffer(count*4,&buffer);if(FAILED(hr))break;BYTE* data=nullptr;DWORD maxLen=0,curLen=0;hr=buffer->Lock(&data,&maxLen,&curLen);if(FAILED(hr))break;
                auto* pcm=reinterpret_cast<int16_t*>(data);for(DWORD i=0;i<count;++i){float v=std::clamp(resampled[static_cast<size_t>(frame+i)],-1.0f,1.0f);int16_t q=static_cast<int16_t>(std::lrint(v*32767.0f));pcm[i*2]=q;pcm[i*2+1]=q;}
                buffer->Unlock();buffer->SetCurrentLength(count*4);hr=MFCreateSample(&sample);if(FAILED(hr))break;sample->AddBuffer(buffer.Get());
                sample->SetSampleTime(frame*10000000LL/44100);sample->SetSampleDuration(static_cast<LONGLONG>(count)*10000000LL/44100);
                hr=writer->WriteSample(stream,sample.Get());if(FAILED(hr))break;frame+=count;
            }
            if(FAILED(hr))break;hr=writer->Finalize();if(SUCCEEDED(hr))ok=true;
        }while(false);
        if(!ok){error="Windows could not initialize its MP3 encoder. WAV export is still available; MP3 may require the Windows Media Feature Pack or an MP3 encoder component.";file.deleteFile();}
        writer.Reset();inType.Reset();outType.Reset();MFShutdown();if(uninit)CoUninitialize();return ok;
    }
    void showExportMenu(){
        if(!engine.canExport()){juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,"Nothing to export","Create a loop first, and finish any recording before exporting.");return;}
        juce::PopupMenu menu;menu.addItem(1,"Export as WAV");menu.addItem(2,"Export as MP3");
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&exportButton),[this](int choice){if(choice==1)chooseExport(1);else if(choice==2)chooseExport(2);});
    }
    void chooseExport(int format){
        const auto ext=format==1?"wav":"mp3";const auto suggested=juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Smax Loop."+juce::String(ext));
        exportChooser=std::make_unique<juce::FileChooser>("Export Smax Loop",suggested,"*."+juce::String(ext));
        exportChooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles|juce::FileBrowserComponent::warnAboutOverwriting,[this,format](const juce::FileChooser& fc){
            auto file=fc.getResult();exportChooser.reset();if(file==juce::File{})return;
            if(file.getFileExtension().isEmpty())file=juce::File(file.getFullPathName()+"."+(format==1?"wav":"mp3"));
            if(exportBusy.exchange(true)){status.setText("An export is already running.",juce::dontSendNotification);return;}
            auto mix=engine.renderForExport();const double rate=engine.sampleRate();juce::Component::SafePointer<Main> safe(this);
            if(exportThread.joinable())exportThread.join();
            exportThread=std::thread([safe,file,format,mix=std::move(mix),rate]()mutable{
                bool ok=false;juce::String error;
                if(format==1){
                    juce::WavAudioFormat wav;auto stream=file.createOutputStream();
                    if(stream){std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(),rate,2,24,{},0));
                        if(writer){stream.release();juce::AudioBuffer<float> audio(2,static_cast<int>(mix.size()));for(int i=0;i<audio.getNumSamples();++i){audio.setSample(0,i,mix[static_cast<size_t>(i)]);audio.setSample(1,i,mix[static_cast<size_t>(i)]);}ok=writer->writeFromAudioSampleBuffer(audio,0,audio.getNumSamples());writer->flush();}
                    }
                    if(!ok)error="Could not write the WAV file.";
                }else ok=Main::writeMp3(file,mix,rate,error);
                juce::MessageManager::callAsync([safe,ok,file,error]{if(safe){safe->exportBusy.store(false);safe->status.setText(ok?"Exported: "+file.getFileName():error,juce::dontSendNotification);if(!ok)juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Export failed",error);}});
            });
            status.setText("Exporting...",juce::dontSendNotification);
        });
    }

    void button(juce::TextButton&b,const juce::String&t,std::function<void()>fn){b.setButtonText(t);b.setColour(juce::TextButton::buttonColourId,purple);b.setColour(juce::TextButton::textColourOffId,juce::Colours::white);b.setWantsKeyboardFocus(false);b.onClick=std::move(fn);addAndMakeVisible(b);}
    static void updateProgress(void*user,size_t progress){auto*self=static_cast<Main*>(user);juce::MessageManager::callAsync([self,progress]{if(self)self->status.setText("Downloading update  ·  "+juce::String((int)progress)+"%",juce::dontSendNotification);});}
    void checkForUpdates(){
        bool expected=false;if(!updateBusy.compare_exchange_strong(expected,true))return;
        if(!VeloApi::instance().load()){updateBusy.store(false);juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Updater unavailable","Install Smax Loop using its Setup installer to enable updates.");return;}
        status.setText("Checking for updates...",juce::dontSendNotification);
        std::thread([this]{auto&api=VeloApi::instance();auto*source=api.newGithubSource(SMAX_UPDATE_REPO,nullptr,true);vpkc_update_manager_t*manager=nullptr;
            if(!source||!api.newManager(source,nullptr,nullptr,&manager)){auto msg=api.error();if(source)api.freeSource(source);updateBusy.store(false);juce::MessageManager::callAsync([this,msg]{status.setText("Update check failed",juce::dontSendNotification);juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Update check failed",msg);});return;}
            vpkc_update_info_t*info=nullptr;auto result=api.check(manager,&info);
            if(result==NO_UPDATE_AVAILABLE||result==REMOTE_IS_EMPTY){api.freeManager(manager);api.freeSource(source);updateBusy.store(false);juce::MessageManager::callAsync([this]{status.setText("You're up to date.",juce::dontSendNotification);juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::NoIcon,"Smax Loop","You're using the latest available Beta version.");});return;}
            if(result!=UPDATE_AVAILABLE||!info||!info->TargetFullRelease){auto msg=api.error();if(info)api.freeInfo(info);api.freeManager(manager);api.freeSource(source);updateBusy.store(false);juce::MessageManager::callAsync([this,msg]{status.setText("Update check failed",juce::dontSendNotification);juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Update check failed",msg);});return;}
            auto version=std::string(info->TargetFullRelease->Version?info->TargetFullRelease->Version:"new version");juce::MessageManager::callAsync([this,version]{status.setText("Update available: "+version,juce::dontSendNotification);});
            if(!api.download(manager,info,&Main::updateProgress,this)){auto msg=api.error();api.freeInfo(info);api.freeManager(manager);api.freeSource(source);updateBusy.store(false);juce::MessageManager::callAsync([this,msg]{status.setText("Download failed",juce::dontSendNotification);juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Update download failed",msg);});return;}
            auto*target=info->TargetFullRelease;juce::MessageManager::callAsync([this,version]{status.setText("Applying "+version+" · restarting...",juce::dontSendNotification);juce::Timer::callAfterDelay(1200,[]{if(auto*app=juce::JUCEApplication::getInstance())app->systemRequestedQuit();});});
            bool applied=api.apply(manager,target,false,true,nullptr,0);if(!applied){auto msg=api.error();juce::MessageManager::callAsync([msg]{juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Could not apply update",msg);});}
            api.freeInfo(info);api.freeManager(manager);api.freeSource(source);
        }).detach();
    }
    void tapTempo(){const double now=juce::Time::getMillisecondCounterHiRes();if(lastTapMs>0.0){const double delta=now-lastTapMs;if(delta>=250.0&&delta<=1500.0){tapIntervals.push_back(delta);if(tapIntervals.size()>4)tapIntervals.erase(tapIntervals.begin());double total=0;for(double v:tapIntervals)total+=v;int value=juce::roundToInt(60000.0/(total/tapIntervals.size()));value=std::clamp(value,40,240);engine.setBpm(value);bpmValue.setValue(value,juce::dontSendNotification);}else tapIntervals.clear();}lastTapMs=now;}
    void setLooperControlsVisible(bool visible){
        for(auto& row:rows){row.label.setVisible(visible);row.rec.setVisible(visible);row.mute.setVisible(visible);row.sampler.setVisible(visible);row.clear.setVisible(visible);row.volume.setVisible(visible);row.volumeValue.setVisible(visible);}
        status.setVisible(visible);exportButton.setVisible(visible);
    }
    void showLooper(){
        activeSamplerTrack=-1;
        for(auto& page:samplerPages)if(page)page->setVisible(false);
        backToLooper.setVisible(false);
        setLooperControlsVisible(true);
        repaint();resized();
    }
    void openSampler(int track){
        if(track<0||track>=3)return;
        juce::Component::SafePointer<Main> safe(this);
        juce::MessageManager::callAsync([safe,track]{
            if(safe!=nullptr)safe->openSamplerNow(track);
        });
    }
    void openSamplerNow(int track){
        if(track<0||track>=3)return;
        const auto index=static_cast<size_t>(track);
        for(auto& page:samplerPages)if(page)page->setVisible(false);
        if(!samplerPages[index]){
            auto position=[this]{return engine.playPosition();};
            auto length=[this]{return engine.loopLength();};
            auto bars=[this]{return engine.getBars();};
            auto togglePlayback=[this]{engine.togglePlay();};
            auto isPlaying=[this]{return engine.isPlaying();};
            samplerPages[index]=std::make_unique<SamplerPanel>(sampler,track,std::move(position),std::move(length),engine.sampleRate(),std::move(bars),std::move(togglePlayback),std::move(isPlaying));
            addChildComponent(*samplerPages[index]);
        }
        activeSamplerTrack=track;
        setLooperControlsVisible(false);
        backToLooper.setVisible(true);
        resized();
        samplerPages[index]->setVisible(true);
        samplerPages[index]->grabKeyboardFocus();
    }
    void audioSettings(){juce::DialogWindow::LaunchOptions o;o.dialogTitle="Audio settings";o.dialogBackgroundColour=bg;o.content.setOwned(new AudioSettingsPanel(devices));o.content->setSize(560,500);o.launchAsync();}
    void timerCallback()override{
        auto state=engine.isCountingIn()?"Count-in":engine.pendingTrack()>=0?"Waiting for loop boundary":engine.currentRecording()>=0?"Recording":engine.isPlaying()?"Playing":"Ready";
        bpmReadout.setText(juce::String(engine.getBpm()),juce::dontSendNotification);play.setButtonText(engine.isPlaying()?"PAUSE":"PLAY");
        repaint();
    }
};
class MainWindow final:public juce::DocumentWindow{public:MainWindow(const juce::String&name,juce::Colour colour):juce::DocumentWindow(name,colour,juce::DocumentWindow::allButtons){}void closeButtonPressed()override{if(auto*app=juce::JUCEApplication::getInstance())app->systemRequestedQuit();}};
class App final:public juce::JUCEApplication{
public:const juce::String getApplicationName()override{return "Smax Loop";}const juce::String getApplicationVersion()override{return SMAX_VERSION;}bool moreThanOneInstanceAllowed()override{return true;}
void initialise(const juce::String&)override{VeloApi::instance().runStartupHook();window=std::make_unique<MainWindow>("Smax Loop",bg);window->setUsingNativeTitleBar(true);window->setContentOwned(new Main(),true);window->centreWithSize(1020,720);window->setResizable(true,true);window->setVisible(true);}
void shutdown()override{window.reset();}
private:std::unique_ptr<juce::DocumentWindow> window;
};
}
START_JUCE_APPLICATION(App)