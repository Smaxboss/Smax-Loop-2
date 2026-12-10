#include <juce_audio_utils/juce_audio_utils.h>
#include <Velopack.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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
    static constexpr int tracks=3, maxLayers=32, maxSeconds=60;
    struct Layer { explicit Layer(int n): data(static_cast<size_t>(n),0.0f) {} std::vector<float> data; std::atomic<bool> active{false}; };
    LoopEngine() { for(auto& t: layers) for(auto& p:t) p.store(nullptr); }
    bool record(int t) {
        if(t<0||t>=tracks||recording.load()>=0) return false;
        int slot=next[t].load(); if(slot>=maxLayers) return false;
        int loop=length.load(); if(t>0&&loop<=0) return false;
        auto layer=std::make_unique<Layer>(static_cast<int>(rate.load()*maxSeconds));
        Layer* raw=layer.get();
        { const juce::ScopedLock lock(mutex);
          if(recording.load()>=0||next[t].load()!=slot) return false;
          pool[t][slot]=std::move(layer); layers[t][slot].store(raw);
          next[t].store(slot+1); written.store(0); recordStart.store(t==0?0:position.load());
          recordSlot.store(slot); recording.store(t); }
        return true;
    }
    void stopRecord() {
        int t=recording.exchange(-1); if(t<0)return;
        int n=written.load(), s=recordSlot.exchange(-1);
        if(t==0) { if(n<128) return; length.store(n); position.store(0); }
        if(s>=0) if(auto* p=layers[t][s].load()) p->active.store(n>0);
        playing.store(length.load()>0);
    }
    void togglePlay(){ playing.store(!playing.load()); }
    void clear(int t) {
        if(t<0||t>=tracks)return;
        for(int i=0;i<next[t].load();++i) if(auto* p=layers[t][i].load()) p->active.store(false);
        if(t==0){length.store(0);position.store(0);playing.store(false);recording.store(-1);recordSlot.store(-1);}
    }
    int layerCount(int t) const {int n=0;for(int i=0;i<next[t].load();++i)if(auto*p=layers[t][i].load())if(p->active.load())++n;return n;}
    int currentRecording()const{return recording.load();}
    bool isPlaying()const{return playing.load();}
    int loopLength()const{return length.load();}
    double sampleRate()const{return rate.load();}
    void audioDeviceAboutToStart(juce::AudioIODevice* d) override {if(d)rate.store(d->getCurrentSampleRate());}
    void audioDeviceStopped() override {}
    void audioDeviceIOCallbackWithContext(const float* const* in,int inCount,float* const* out,int outCount,int n,const juce::AudioIODeviceCallbackContext&) override {
        int t=recording.load(), s=recordSlot.load(), count=written.load();
        Layer* dest=(t>=0&&s>=0)?layers[t][s].load():nullptr;
        int loop=length.load(), start=recordStart.load();
        const float* mic=(inCount>0&&in)?in[0]:nullptr;
        if(dest&&mic) {
            int amount=std::min(n,t==0?static_cast<int>(dest->data.size())-count:std::max(0,loop-count));
            for(int i=0;i<amount;++i){int at=t==0?count+i:(start+count+i)%std::max(1,loop);dest->data[static_cast<size_t>(at)]=mic[i];}
            count+=amount; written.store(count);
            if(t>0&&count>=loop){dest->active.store(true);recording.store(-1);recordSlot.store(-1);playing.store(true);}
        }
        bool run=playing.load(); int pos=position.load(), len=length.load();
        for(int i=0;i<n;++i){
            float sample=0;
            if(run&&len>0){int at=(pos+i)%len;for(int tr=0;tr<tracks;++tr)for(int l=0;l<next[tr].load();++l){auto*p=layers[tr][l].load();if(p&&p->active.load()&&at<(int)p->data.size())sample+=p->data[(size_t)at];}}
            sample=std::clamp(sample,-1.0f,1.0f);
            for(int ch=0;ch<outCount;++ch)if(out&&out[ch])out[ch][i]=sample;
        }
        if(run&&len>0)position.store((pos+n)%len);
    }
private:
    std::array<std::array<std::unique_ptr<Layer>,maxLayers>,tracks> pool;
    std::array<std::array<std::atomic<Layer*>,maxLayers>,tracks> layers;
    std::array<std::atomic<int>,tracks> next{};
    std::atomic<int> recording{-1},recordSlot{-1},written{0},recordStart{0},length{0},position{0};
    std::atomic<bool> playing{false}; std::atomic<double> rate{48000};
    juce::CriticalSection mutex;
};

class Main final : public juce::Component, private juce::Timer {
public:
    Main(){
        setSize(980,660); devices.initialise(1,2,nullptr,true); devices.addAudioCallback(&engine);
        title.setText("Smax Loop",juce::dontSendNotification);title.setFont(juce::Font(juce::FontOptions(30,juce::Font::bold)));title.setColour(juce::Label::textColourId,ink);addAndMakeVisible(title);
        subtitle.setText("A simple space for live looping.",juce::dontSendNotification);subtitle.setColour(juce::Label::textColourId,muted);addAndMakeVisible(subtitle);
        button(play,"PLAY / STOP",[this]{engine.togglePlay();});
        button(update,"CHECK FOR UPDATES",[this]{checkForUpdates();});
        button(settings,"AUDIO SETTINGS",[this]{audioSettings();});
        for(int i=0;i<3;++i){rows[i].label.setText("TRACK "+juce::String(i+1),juce::dontSendNotification);rows[i].label.setFont(juce::Font(juce::FontOptions(16,juce::Font::bold)));rows[i].label.setColour(juce::Label::textColourId,ink);addAndMakeVisible(rows[i].label);
          button(rows[i].rec,i==0?"REC":"OVERDUB",[this,i]{if(engine.currentRecording()==i)engine.stopRecord();else engine.record(i);});
          button(rows[i].clear,"CLEAR",[this,i]{engine.clear(i);});}
        status.setColour(juce::Label::textColourId,muted);addAndMakeVisible(status);startTimerHz(15);
    }
    ~Main()override{devices.removeAudioCallback(&engine);}
    void paint(juce::Graphics& g)override{
        g.fillAll(bg);auto card=getLocalBounds().toFloat().reduced(22).withTrimmedTop(82);g.setColour(panel);g.fillRoundedRectangle(card,18);g.setColour(juce::Colour(0xffe9e4f0));g.drawRoundedRectangle(card,18,1);
        for(int i=0;i<3;++i){auto r=trackArea[i].toFloat();g.setColour(juce::Colour(0xfff3f0f8));g.fillRoundedRectangle(r,12);g.setColour(purple.withAlpha(.65f));g.drawLine(r.getX()+14,r.getCentreY(),r.getRight()-14,r.getCentreY(),1.2f);
          int count=engine.layerCount(i);for(int l=0;l<count;++l){float x=r.getX()+18+float(l%8)*3;g.setColour(purple.withAlpha(.12f));g.fillRoundedRectangle(x,r.getY()+12,r.getWidth()-36,r.getHeight()-24,5);}}
    }
    void resized()override{
        auto b=getLocalBounds().reduced(36);title.setBounds(b.removeFromTop(42));subtitle.setBounds(b.removeFromTop(28));b.removeFromTop(16);
        auto top=b.removeFromTop(46);play.setBounds(top.removeFromLeft(150));settings.setBounds(top.removeFromRight(170));update.setBounds(top.removeFromRight(176));b.removeFromTop(18);
        for(int i=0;i<3;++i){auto row=b.removeFromTop(124);rows[i].label.setBounds(row.removeFromLeft(105).withHeight(30).translated(0,8));rows[i].clear.setBounds(row.removeFromRight(86).withHeight(34).translated(0,6));rows[i].rec.setBounds(row.removeFromRight(112).withHeight(34).translated(0,6));trackArea[i]=row.reduced(8,8);}status.setBounds(b.removeFromTop(28));
    }
private:
    struct Row{juce::Label label;juce::TextButton rec,clear;};
    LoopEngine engine;juce::AudioDeviceManager devices;juce::Label title,subtitle,status;juce::TextButton play,settings,update;std::atomic<bool> updateBusy{false};std::array<Row,3> rows;std::array<juce::Rectangle<int>,3> trackArea;
    void button(juce::TextButton& b,const juce::String& text,std::function<void()> fn){b.setButtonText(text);b.setColour(juce::TextButton::buttonColourId,purple);b.setColour(juce::TextButton::textColourOffId,juce::Colours::white);b.onClick=std::move(fn);addAndMakeVisible(b);}

    static void updateProgress(void* user,size_t progress) {
        auto* self=static_cast<Main*>(user);
        juce::MessageManager::callAsync([self,progress]{if(self) self->status.setText("Downloading update  ·  "+juce::String(static_cast<int>(progress))+"%",juce::dontSendNotification);});
    }
    void checkForUpdates() {
        bool expected=false;
        if(!updateBusy.compare_exchange_strong(expected,true)) return;
        if(!VeloApi::instance().load()) {
            updateBusy.store(false);
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Updater unavailable","Install Smax Loop using its Setup installer to enable updates.");
            return;
        }
        status.setText("Checking for updates...",juce::dontSendNotification);
        std::thread([this]{
            auto& api=VeloApi::instance();
            auto* source=api.newGithubSource(SMAX_UPDATE_REPO,nullptr,true);
            vpkc_update_manager_t* manager=nullptr;
            if(!source || !api.newManager(source,nullptr,nullptr,&manager)) {
                const auto message=api.error(); if(source) api.freeSource(source); updateBusy.store(false);
                juce::MessageManager::callAsync([this,message]{status.setText("Update check failed",juce::dontSendNotification);juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Update check failed",message);}); return;
            }
            vpkc_update_info_t* info=nullptr; const auto result=api.check(manager,&info);
            if(result==NO_UPDATE_AVAILABLE || result==REMOTE_IS_EMPTY) {
                api.freeManager(manager);api.freeSource(source);updateBusy.store(false);
                juce::MessageManager::callAsync([this]{status.setText("You're up to date.",juce::dontSendNotification);juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::NoIcon,"Smax Loop","You're using the latest available Beta version.");}); return;
            }
            if(result!=UPDATE_AVAILABLE || !info || !info->TargetFullRelease) {
                const auto message=api.error();if(info)api.freeInfo(info);api.freeManager(manager);api.freeSource(source);updateBusy.store(false);
                juce::MessageManager::callAsync([this,message]{status.setText("Update check failed",juce::dontSendNotification);juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Update check failed",message);});return;
            }
            const std::string version=info->TargetFullRelease->Version?info->TargetFullRelease->Version:"new version";
            juce::MessageManager::callAsync([this,version]{status.setText("Update available: "+version,juce::dontSendNotification);});
            if(!api.download(manager,info,&Main::updateProgress,this)) {
                const auto message=api.error();api.freeInfo(info);api.freeManager(manager);api.freeSource(source);updateBusy.store(false);
                juce::MessageManager::callAsync([this,message]{status.setText("Download failed",juce::dontSendNotification);juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Update download failed",message);});return;
            }
            auto* target=info->TargetFullRelease;
            juce::MessageManager::callAsync([this,version]{status.setText("Applying "+version+" · restarting...",juce::dontSendNotification);juce::Timer::callAfterDelay(1200,[]{if(auto* app=juce::JUCEApplication::getInstance())app->systemRequestedQuit();});});
            const bool applied=api.apply(manager,target,false,true,nullptr,0);
            if(!applied){const auto message=api.error();juce::MessageManager::callAsync([message]{juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Could not apply update",message);});}
            api.freeInfo(info);api.freeManager(manager);api.freeSource(source);
        }).detach();
    }

    void audioSettings(){juce::DialogWindow::LaunchOptions o;o.dialogTitle="Audio settings";o.dialogBackgroundColour=bg;o.content.setOwned(new juce::AudioDeviceSelectorComponent(devices,0,2,1,2,false,false,true,false));o.content->setSize(560,420);o.launchAsync();}
    void timerCallback()override{status.setText("Windows audio  ·  "+juce::String(engine.sampleRate(),0)+" Hz  ·  "+(engine.currentRecording()>=0?"Recording":engine.isPlaying()?"Playing":"Ready")+"  ·  Playback monitoring only",juce::dontSendNotification);repaint();}
};
class App final:public juce::JUCEApplication{
public:const juce::String getApplicationName()override{return "Smax Loop";}const juce::String getApplicationVersion()override{return SMAX_VERSION;}bool moreThanOneInstanceAllowed()override{return true;}
void initialise(const juce::String&)override{VeloApi::instance().runStartupHook();window=std::make_unique<juce::DocumentWindow>("Smax Loop",bg,juce::DocumentWindow::allButtons);window->setUsingNativeTitleBar(true);window->setContentOwned(new Main(),true);window->centreWithSize(980,660);window->setResizable(true,true);window->setVisible(true);}
void shutdown()override{window.reset();}
private:std::unique_ptr<juce::DocumentWindow> window;
};
}
START_JUCE_APPLICATION(App)