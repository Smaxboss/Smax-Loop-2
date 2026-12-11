#pragma once
// Build channel: beta releases are versioned automatically for each desktop update.
#include "SamplerEngine.h"
#include <functional>
#include <set>

class SamplerWaveform final : public juce::Component, private juce::Timer {
public:
    SamplerWaveform(SamplerEngine& e,int t,int p):engine(e),track(t),pad(p){startTimerHz(30);}
    ~SamplerWaveform() override {stopTimer();}
    void timerCallback() override {if(engine.isGate(track,pad))repaint();}
    void setPad(int p){pad=p;repaint();}
    void paint(juce::Graphics& g) override {
        auto r=getLocalBounds().toFloat();g.setColour(juce::Colour(0xfff2eff8));g.fillRoundedRectangle(r,9.0f);
        auto* b=engine.getSampleBuffer(track,pad);
        if(!b||b->getNumSamples()==0){g.setColour(juce::Colour(0xff91899f));g.drawText("Load a sample to edit its start and end",getLocalBounds(),juce::Justification::centred);return;}
        const int n=juce::jmax(1,engine.sampleLength(track,pad));const float mid=r.getCentreY();const float sx=engine.getTrimStart(track,pad),ex=engine.getTrimEnd(track,pad);
        g.setColour(juce::Colour(0xffb9a8dc));
        const int columns=juce::jmax(1,getWidth()-20);
        for(int x=0;x<columns;++x){int a=x*n/columns,z=juce::jmax(a+1,(x+1)*n/columns);float peak=0;
            for(int i=a;i<z&&i<n;++i)peak=juce::jmax(peak,std::abs(b->getSample(0,i)));
            float px=10.0f+static_cast<float>(x);g.drawLine(px,mid-peak*(r.getHeight()*0.42f),px,mid+peak*(r.getHeight()*0.42f),1.0f);
        }
        const float left=10.0f+sx*columns,right=10.0f+ex*columns;
        g.setColour(juce::Colours::black.withAlpha(0.32f));g.fillRect(10.0f,0.0f,left-10.0f,r.getHeight());g.fillRect(right,0.0f,r.getRight()-right,r.getHeight());
        g.setColour(juce::Colour(0xff8065bd));g.drawLine(left,2.0f,left,r.getBottom()-2.0f,2.0f);g.drawLine(right,2.0f,right,r.getBottom()-2.0f,2.0f);
        if(engine.isGate(track,pad)){
            const float progress=engine.playbackProgress(track,pad);
            const float playX=left+(right-left)*progress;
            g.setColour(juce::Colour(0xff5b3e9a).withAlpha(0.22f));g.fillRect(left,0.0f,juce::jmax(0.0f,playX-left),r.getHeight());
            g.setColour(juce::Colour(0xff5b3e9a));g.drawLine(playX,1.0f,playX,r.getBottom()-1.0f,2.5f);
        }
    }
    void mouseDown(const juce::MouseEvent& e) override {dragging=std::abs(e.x-position(engine.getTrimStart(track,pad)))<std::abs(e.x-position(engine.getTrimEnd(track,pad)))?1:2;update(e.x);}
    void mouseDrag(const juce::MouseEvent& e) override {update(e.x);}
    void mouseUp(const juce::MouseEvent&) override {dragging=0;}
private:
    SamplerEngine& engine;int track,pad,dragging=0;
    float position(float v)const{return 10.0f+v*static_cast<float>(juce::jmax(1,getWidth()-20));}
    void update(int x){if(!dragging)return;float v=juce::jlimit(0.0f,1.0f,(static_cast<float>(x)-10.0f)/static_cast<float>(juce::jmax(1,getWidth()-20)));float s=engine.getTrimStart(track,pad),e=engine.getTrimEnd(track,pad);if(dragging==1)s=juce::jmin(v,e-0.002f);else e=juce::jmax(v,s+0.002f);engine.setTrim(track,pad,s,e);repaint();}
};

class SamplerPadButton final : public juce::TextButton {
public:
    SamplerPadButton(int p,std::function<int()> pos,std::function<void(int,bool,int)> callback)
        :pad(p),position(std::move(pos)),send(std::move(callback)){}
    void mouseDown(const juce::MouseEvent& e) override {juce::TextButton::mouseDown(e);send(pad,true,position());}
    void mouseUp(const juce::MouseEvent& e) override {send(pad,false,position());juce::TextButton::mouseUp(e);}
private:
    int pad;std::function<int()> position;std::function<void(int,bool,int)> send;
};

class SamplerPianoRoll final : public juce::Component, private juce::Timer {
public:
    SamplerPianoRoll(SamplerEngine& e,int t,std::function<int()> length,std::function<int()> bars,std::function<int()> position,std::function<void()> toggle,std::function<bool()> isPlaying)
        :engine(e),track(t),loopLength(std::move(length)),projectBars(std::move(bars)),playPosition(std::move(position)),togglePlayback(std::move(toggle)),transportPlaying(std::move(isPlaying)){
        setSize(900,470);setWantsKeyboardFocus(true);playButton.setButtonText("PLAY");playButton.onClick=[this]{if(togglePlayback)togglePlayback();};playButton.setColour(juce::TextButton::buttonColourId,juce::Colour(0xff9880d1));playButton.setColour(juce::TextButton::textColourOffId,juce::Colours::white);addAndMakeVisible(playButton);startTimerHz(30);
    }
    ~SamplerPianoRoll() override {stopTimer();}
    void resized() override {playButton.setBounds(8,2,72,20);}
    void timerCallback() override {playButton.setButtonText(transportPlaying&&transportPlaying()?"PAUSE":"PLAY");repaint();}
    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xfffbfaff));auto area=getLocalBounds().toFloat();const float keyW=64.0f,top=28.0f,bottom=24.0f;
        auto grid=area.withTrimmedLeft(keyW).withTrimmedTop(top).withTrimmedBottom(bottom);
        g.setColour(juce::Colour(0xffeeeaf5));g.fillRect(grid);
        for(int row=0;row<8;++row){float y=grid.getY()+row*grid.getHeight()/8.0f;g.setColour(row%2?juce::Colour(0xfff5f2fa):juce::Colour(0xffeeeaf6));g.fillRect(grid.getX(),y,grid.getWidth(),grid.getHeight()/8.0f);g.setColour(juce::Colour(0xffd8d1e5));g.drawLine(grid.getX(),y,grid.getRight(),y);g.setColour(juce::Colour(0xff5f586d));g.drawText("PAD "+juce::String(8-row),0,(int)y,(int)keyW,(int)(grid.getHeight()/8.0f),juce::Justification::centred);}
        const int divisions=juce::jmax(16,(projectBars?projectBars():4)*16);for(int i=0;i<=divisions;++i){float x=grid.getX()+grid.getWidth()*i/divisions;g.setColour(i%16==0?juce::Colour(0xffb5a5d5):i%4==0?juce::Colour(0xffd3cbe1):juce::Colour(0xffe8e3ef));g.drawLine(x,grid.getY(),x,grid.getBottom(),i%16==0?1.4f:0.7f);}
        g.setColour(juce::Colour(0xff81798f));g.drawText("BAR / BEAT",grid.toNearestInt().withY(0).withHeight(26).withX(88),juce::Justification::centredLeft);
        if(loopLength&&loopLength()>0&&playPosition){float px=grid.getX()+grid.getWidth()*static_cast<float>(playPosition())/static_cast<float>(loopLength());g.setColour(juce::Colour(0xff7250b5));g.drawLine(px,grid.getY(),px,grid.getBottom(),2.0f);}
        const int count=engine.eventCount(track);for(int i=0;i<count;++i){auto ev=engine.eventAt(track,i);if(!ev.active)continue;auto r=noteRect(ev,grid);g.setColour(selected.contains(i)?juce::Colour(0xff6d50ac):juce::Colour(0xff9b83d0));g.fillRoundedRectangle(r,4.0f);g.setColour(juce::Colours::white.withAlpha(0.85f));g.drawRoundedRectangle(r,4.0f,1.0f);}
        if(selecting){g.setColour(juce::Colour(0xff8065bd).withAlpha(0.15f));g.fillRect(selectionRect);g.setColour(juce::Colour(0xff8065bd));g.drawRect(selectionRect,1.0f);}
    }
    void mouseDown(const juce::MouseEvent& e) override {
        auto grid=gridArea();if(!grid.contains(e.position))return;
        if(e.mods.isRightButtonDown()){int hit=findNote(e.position);if(hit>=0){auto v=engine.eventAt(track,hit);engine.editEvent(track,hit,v.pad,v.start,v.end,false);selected.erase(hit);repaint();}return;}
        if(e.mods.isCtrlDown()){selecting=true;selectionStart=e.position;selectionRect={static_cast<float>(e.x),static_cast<float>(e.y),0.0f,0.0f};selected.clear();repaint();return;}
        int hit=findNote(e.position);if(hit>=0){activeNote=hit;auto ev=engine.eventAt(track,hit);auto r=noteRect(ev,grid);resizing=e.x>r.getRight()-8.0f;dragOrigin=e.position;original=ev;if(!selected.contains(hit)){selected.clear();selected.insert(hit);}groupDragging=selected.size()>1&&!resizing;selectedOriginal.clear();if(groupDragging)for(int index:selected)selectedOriginal.push_back({index,engine.eventAt(track,index)});repaint();return;}
        int pad=juce::jlimit(0,7,7-(int)((e.y-grid.getY())/(grid.getHeight()/8.0f)));int start=frameAt(e.x,grid);int len=juce::jmax(1,loopLength());int duration=juce::jmax(1,len/64);engine.addEvent(track,pad,start,juce::jmin(len,start+duration));selected.clear();activeNote=engine.eventCount(track)-1;original=engine.eventAt(track,activeNote);dragOrigin=e.position;resizing=true;repaint();
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        auto grid=gridArea();if(selecting){selectionRect={juce::jmin(selectionStart.x,static_cast<float>(e.x)),juce::jmin(selectionStart.y,static_cast<float>(e.y)),std::abs(static_cast<float>(e.x)-selectionStart.x),std::abs(static_cast<float>(e.y)-selectionStart.y)};repaint();return;}
        if(activeNote<0)return;auto ev=engine.eventAt(track,activeNote);if(!ev.active)return;
        const int delta=frameAt(e.x,grid)-frameAt(dragOrigin.x,grid);const int rowDelta=juce::roundToInt((e.y-dragOrigin.y)/(grid.getHeight()/8.0f));
        if(groupDragging){const int len=juce::jmax(1,loopLength());for(const auto& item:selectedOriginal){const auto& old=item.second;int start=juce::jlimit(0,juce::jmax(0,len-1),old.start+delta);int end=juce::jmin(len,start+juce::jmax(1,old.end-old.start));engine.editEvent(track,item.first,juce::jlimit(0,7,old.pad-rowDelta),start,end,true);}repaint();return;}
        if(resizing){int end=juce::jmax(ev.start+1,original.end+delta);engine.editEvent(track,activeNote,ev.pad,ev.start,juce::jmin(juce::jmax(1,loopLength()),end),true);}
        else {engine.editEvent(track,activeNote,juce::jlimit(0,7,original.pad-rowDelta),juce::jlimit(0,juce::jmax(0,loopLength()-1),original.start+delta),juce::jmax(1,original.end+delta),true);}
        repaint();
    }
    void mouseUp(const juce::MouseEvent&) override {if(selecting){selected.clear();const auto grid=gridArea();for(int i=0;i<engine.eventCount(track);++i){auto ev=engine.eventAt(track,i);if(ev.active&&selectionRect.intersects(noteRect(ev,grid)))selected.insert(i);}selecting=false;repaint();}activeNote=-1;resizing=false;groupDragging=false;selectedOriginal.clear();}
private:
    SamplerEngine& engine;int track;std::function<int()> loopLength,projectBars,playPosition;std::function<void()> togglePlayback;std::function<bool()> transportPlaying;juce::TextButton playButton;std::set<int> selected;int activeNote=-1;bool resizing=false,selecting=false,groupDragging=false;juce::Point<float> dragOrigin,selectionStart;SamplerEngine::EventView original;std::vector<std::pair<int,SamplerEngine::EventView>> selectedOriginal;juce::Rectangle<float> selectionRect;
    juce::Rectangle<float> gridArea()const{return getLocalBounds().toFloat().withTrimmedLeft(64).withTrimmedTop(28).withTrimmedBottom(24);}
    juce::Rectangle<float> noteRect(const SamplerEngine::EventView& e,juce::Rectangle<float> grid)const{const float len=static_cast<float>(juce::jmax(1,loopLength()));float x=grid.getX()+grid.getWidth()*e.start/len;float w=juce::jmax(7.0f,grid.getWidth()*(e.end-e.start)/len);float h=grid.getHeight()/8.0f;return {x,grid.getY()+(7-e.pad)*h+2,w,h-4};}
    int frameAt(float x,juce::Rectangle<float> grid)const{int len=juce::jmax(1,loopLength());int raw=juce::roundToInt((x-grid.getX())/grid.getWidth()*len);int step=juce::jmax(1,len/64);return juce::jlimit(0,len-1,juce::roundToInt(static_cast<double>(raw)/step)*step);}
    int findNote(juce::Point<float> p)const{auto grid=gridArea();for(int i=engine.eventCount(track)-1;i>=0;--i){auto ev=engine.eventAt(track,i);if(ev.active&&noteRect(ev,grid).contains(p))return i;}return -1;}
};

class SamplerPanel final : public juce::Component {
public:
    SamplerPanel(SamplerEngine& e,int t,std::function<int()> position,std::function<int()> length,double rate,std::function<int()> bars,std::function<void()> togglePlayback,std::function<bool()> isPlaying)
        :engine(e),track(t),playPosition(std::move(position)),loopLength(std::move(length)),sampleRate(rate),wave(e,t,0) {
        setWantsKeyboardFocus(true);
        heading.setText("TRACK "+juce::String(track+1)+"  ·  SAMPLER",juce::dontSendNotification);heading.setFont(juce::Font(juce::FontOptions(21,juce::Font::bold)));heading.setColour(juce::Label::textColourId,juce::Colour(0xff292533));addAndMakeVisible(heading);
        for(int i=0;i<8;++i){pads[static_cast<size_t>(i)]=std::make_unique<SamplerPadButton>(i,playPosition,[this](int p,bool down,int pos){if(down){selectedPad=p;wave.setPad(p);refreshEditor();engine.padDown(track,p,pos);}else engine.padUp(track,p,pos);});pads[i]->setButtonText(juce::String::charToString("QWERASDF"[i])+"  ·  PAD "+juce::String(i+1));pads[i]->setColour(juce::TextButton::buttonColourId,juce::Colour(0xffeee8fa));pads[i]->setColour(juce::TextButton::textColourOffId,juce::Colour(0xff4f426a));pads[i]->setWantsKeyboardFocus(false);addAndMakeVisible(*pads[i]);}
        addButton(load,"LOAD SAMPLE",[this]{loadSelected();});addButton(mode,"MODE: ONE-SHOT",[this]{bool gate=!engine.isGate(track,selectedPad);engine.setGate(track,selectedPad,gate);refreshEditor();});
        addButton(record,"REC",[this]{recording=!recording;engine.setRecordingTrack(recording?track:-1);record.setButtonText(recording?"STOP":"REC");});
        addButton(sampleRec,"REC SAMPLE",[this]{if(engine.isSampleRecording()){engine.stopSampleRecording();sampleRec.setButtonText("REC SAMPLE");}else if(engine.startSampleRecording(track,selectedPad,sampleRate))sampleRec.setButtonText("STOP SAMPLE");});
        addButton(piano,"PIANO ROLL",[this]{showPianoRoll();});
        addButton(saveCut,"SAVE CUT",[this]{saveTrimmedSample();});
        addAndMakeVisible(wave);
        pianoRoll=std::make_unique<SamplerPianoRoll>(engine,track,loopLength,std::move(bars),playPosition,std::move(togglePlayback),std::move(isPlaying));
        addChildComponent(*pianoRoll);
        addButton(back,"BACK TO SAMPLER",[this]{showSampler();});
        back.setVisible(false);
        startLabel.setText("START",juce::dontSendNotification);endLabel.setText("END",juce::dontSendNotification);addAndMakeVisible(startLabel);addAndMakeVisible(endLabel);
        startSlider.setRange(0,0.999,0.001);endSlider.setRange(0.001,1,0.001);startSlider.setTextBoxStyle(juce::Slider::TextBoxRight,false,58,22);endSlider.setTextBoxStyle(juce::Slider::TextBoxRight,false,58,22);
        startSlider.onValueChange=[this]{engine.setTrim(track,selectedPad,(float)startSlider.getValue(),(float)endSlider.getValue());wave.repaint();};endSlider.onValueChange=[this]{engine.setTrim(track,selectedPad,(float)startSlider.getValue(),(float)endSlider.getValue());wave.repaint();};
        addAndMakeVisible(startSlider);addAndMakeVisible(endSlider);
        refreshEditor();
        // setSize() may synchronously call resized(), so wait until every child pad has been created.
        setSize(680,560);
    }
    ~SamplerPanel() override {releaseAllKeys();if(recording)engine.setRecordingTrack(-1);if(engine.isSampleRecording())engine.stopSampleRecording();}
    void visibilityChanged() override { if(isVisible()) grabKeyboardFocus(); }
    bool keyPressed(const juce::KeyPress& key) override {
        const auto ch=juce::CharacterFunctions::toLowerCase(key.getTextCharacter());
        const juce::String keys="qwerasdf";
        const int pad=keys.indexOfChar(ch);
        if(pad<0)return false;
        if(!keyboardHeld[static_cast<size_t>(pad)]) {
            keyboardHeld[static_cast<size_t>(pad)]=true;
            engine.padDown(track,pad,playPosition());
            selectedPad=pad;wave.setPad(pad);refreshEditor();
            pads[static_cast<size_t>(pad)]->setToggleState(true,juce::dontSendNotification);
        }
        return true;
    }
    bool keyStateChanged(bool isKeyDown) override {
        if(isKeyDown)return false;
        const juce::String keys="qwerasdf";
        for(int i=0;i<8;++i) {
            const int code=static_cast<int>(keys[i]);
            if(keyboardHeld[static_cast<size_t>(i)]&&!juce::KeyPress::isKeyCurrentlyDown(code)) {
                keyboardHeld[static_cast<size_t>(i)]=false;
                engine.padUp(track,i,playPosition());
                pads[static_cast<size_t>(i)]->setToggleState(false,juce::dontSendNotification);
            }
        }
        return true;
    }
    void resized() override {
        auto a=getLocalBounds().reduced(20);
        heading.setBounds(a.removeFromTop(36));a.removeFromTop(8);
        if(pianoRoll&&pianoRoll->isVisible()){
            back.setBounds(a.removeFromTop(36).removeFromLeft(150));
            pianoRoll->setBounds(a);
            return;
        }
        auto grid=a.removeFromTop(190);
        for(int i=0;i<8;++i){int row=i/4,col=i%4;int w=grid.getWidth()/4;pads[i]->setBounds(grid.getX()+col*w+4,grid.getY()+row*92+4,w-8,82);}
        a.removeFromTop(12);auto tools=a.removeFromTop(34);
        load.setBounds(tools.removeFromLeft(100));mode.setBounds(tools.removeFromLeft(120));record.setBounds(tools.removeFromLeft(76));sampleRec.setBounds(tools.removeFromLeft(108));piano.setBounds(tools.removeFromLeft(110));saveCut.setBounds(tools.removeFromLeft(100));
        a.removeFromTop(10);wave.setBounds(a.removeFromTop(145));a.removeFromTop(8);auto sliders=a.removeFromTop(28);
        startLabel.setBounds(sliders.removeFromLeft(48));startSlider.setBounds(sliders.removeFromLeft((sliders.getWidth()-60)/2));endLabel.setBounds(sliders.removeFromLeft(42));endSlider.setBounds(sliders);
    }
private:
    SamplerEngine& engine;int track,selectedPad=0;std::array<bool,8> keyboardHeld{};std::function<int()> playPosition,loopLength;double sampleRate;bool recording=false;
    juce::Label heading,startLabel,endLabel;std::array<std::unique_ptr<SamplerPadButton>,8> pads;juce::TextButton load,mode,record,sampleRec,piano,saveCut,back;juce::Slider startSlider,endSlider;SamplerWaveform wave;std::unique_ptr<SamplerPianoRoll> pianoRoll;
    void releaseAllKeys(){for(int i=0;i<8;++i)if(keyboardHeld[static_cast<size_t>(i)]){keyboardHeld[static_cast<size_t>(i)]=false;engine.padUp(track,i,playPosition());}}
    void addButton(juce::TextButton& b,const juce::String& text,std::function<void()> fn){b.setButtonText(text);b.setColour(juce::TextButton::buttonColourId,juce::Colour(0xff9880d1));b.setColour(juce::TextButton::textColourOffId,juce::Colours::white);b.onClick=std::move(fn);b.setWantsKeyboardFocus(false);addAndMakeVisible(b);}
    void refreshEditor(){startSlider.setValue(engine.getTrimStart(track,selectedPad),juce::dontSendNotification);endSlider.setValue(engine.getTrimEnd(track,selectedPad),juce::dontSendNotification);mode.setButtonText(engine.isGate(track,selectedPad)?"MODE: GATE":"MODE: ONE-SHOT");for(int i=0;i<8;++i)pads[i]->setButtonText((engine.hasSample(track,i)?"● ":"")+juce::String::charToString("QWERASDF"[i]));}
    void loadSelected(){auto chooser=std::make_shared<juce::FileChooser>("Choose a sample",juce::File{},"*.wav;*.aiff;*.aif;*.flac;*.mp3");chooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,[this,chooser](const juce::FileChooser& fc){auto f=fc.getResult();if(f.existsAsFile()){if(engine.loadSample(track,selectedPad,f,sampleRate)){engine.setSampleName(track,selectedPad,f.getFileName());refreshEditor();wave.repaint();}}});}
    void showPianoRoll(){releaseAllKeys();heading.setText("TRACK "+juce::String(track+1)+"  ·  PIANO ROLL",juce::dontSendNotification);for(auto& p:pads)p->setVisible(false);load.setVisible(false);mode.setVisible(false);record.setVisible(false);sampleRec.setVisible(false);piano.setVisible(false);saveCut.setVisible(false);wave.setVisible(false);startLabel.setVisible(false);endLabel.setVisible(false);startSlider.setVisible(false);endSlider.setVisible(false);back.setVisible(true);pianoRoll->setVisible(true);resized();repaint();}
    void showSampler(){pianoRoll->setVisible(false);back.setVisible(false);heading.setText("TRACK "+juce::String(track+1)+"  ·  SAMPLER",juce::dontSendNotification);for(auto& p:pads)p->setVisible(true);load.setVisible(true);mode.setVisible(true);record.setVisible(true);sampleRec.setVisible(true);piano.setVisible(true);saveCut.setVisible(true);wave.setVisible(true);startLabel.setVisible(true);endLabel.setVisible(true);startSlider.setVisible(true);endSlider.setVisible(true);resized();repaint();}
    void saveTrimmedSample(){
        const auto* source=engine.getSampleBuffer(track,selectedPad);const int total=engine.sampleLength(track,selectedPad);
        if(!source||total<=0){juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,"No sample","Record or load a sample before saving.");return;}
        const int begin=juce::jlimit(0,total-1,juce::roundToInt(engine.getTrimStart(track,selectedPad)*total));
        const int end=juce::jlimit(begin+1,total,juce::roundToInt(engine.getTrimEnd(track,selectedPad)*total));
        auto chooser=std::make_shared<juce::FileChooser>("Save trimmed sample",juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Smax Loop sample.wav"),"*.wav");
        chooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles|juce::FileBrowserComponent::warnAboutOverwriting,[this,chooser,begin,end](const juce::FileChooser& fc){
            auto file=fc.getResult();if(file==juce::File{})return;if(file.getFileExtension().isEmpty())file=juce::File(file.getFullPathName()+".wav");
            juce::WavAudioFormat wav;auto stream=file.createOutputStream();if(!stream){juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Save failed","Could not create the output file.");return;}
            std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(),sampleRate,2,24,{},0));
            if(!writer){juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Save failed","Could not create a WAV writer.");return;}
            stream.release();juce::AudioBuffer<float> cut(2,end-begin);const auto* src=engine.getSampleBuffer(track,selectedPad);
            if(!src)return;for(int c=0;c<2;++c)cut.copyFrom(c,0,*src,c,begin,end-begin);
            const bool ok=writer->writeFromAudioSampleBuffer(cut,0,cut.getNumSamples());writer->flush();
            if(!ok)juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Save failed","Could not write the trimmed sample.");
        });
    }
};
