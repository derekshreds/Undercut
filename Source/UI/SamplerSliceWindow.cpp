#include "SamplerSliceWindow.h"
#include "ProjectMediaWork.h"
#include "Theme.h"
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using Frame=std::int64_t;
struct Scratch
{
    File folder=File::getSpecialLocation(File::tempDirectory).getChildFile("Undercut slices-"+Uuid().toString());
    File wave()const{return folder.getChildFile("Clip.wav");}
    ~Scratch(){if(folder.isDirectory())folder.deleteRecursively();}
};
ThreadPool& workers(){static ThreadPool pool(2);return pool;}
class SliceWave final:public Component
{
public:
    SliceWave(AudioThumbnail& t,const samplerSlices::Plan& p):thumbnail(t),plan(p)
    {setWantsKeyboardFocus(true);setTitle("Slice waveform");}
    std::function<void(int)> select,audition,erase;std::function<void(Frame)> add;
    std::function<void(int,Frame)> move;
    void fit(){left=0;span=plan.frames;repaint();}
    void highlight(int i){current=i;repaint();}
    void paint(Graphics& g)override
    {
        g.setColour(Colour(0xff0e181d));g.fillRoundedRectangle(getLocalBounds().toFloat(),7.f);
        if(plan.frames<=0 || plan.rate<=0 || span<1)return;
        const auto area=getLocalBounds().reduced(2,3);
        const auto first=std::max<ptrdiff_t>(0,std::upper_bound(plan.boundaries.begin(),plan.boundaries.end(),left)-plan.boundaries.begin()-1);
        for(size_t i=size_t(first);i+1<plan.boundaries.size() && plan.boundaries[i]<left+span;++i){
            int a=x(plan.boundaries[i]),b=x(plan.boundaries[i+1]);
            if(i==size_t(current) || (i%2==1)){
                g.setColour(i==size_t(current)?Colour(0xff20413f):Colour(0xff18242e));
                g.fillRect(area.getIntersection({a,0,b-a,getHeight()}));
            }
        }
        g.setColour(Colour(0xff82dccc));
        thumbnail.drawChannels(g,area.withTrimmedTop(23).withTrimmedBottom(14),double(left)/plan.rate,double(left+span)/plan.rate,.94f);
        for(size_t i=size_t(first);i+1<plan.boundaries.size() && plan.boundaries[i]<left+span;++i){
            const int a=x(plan.boundaries[i]),b=x(plan.boundaries[i+1]);
            g.setColour(i==size_t(current)?Colour(0xffa1fae2):Colour(0xff667b8f));
            g.drawVerticalLine(a,3.f,float(getHeight()-3));
            if(b-a>23)ui::label(g,String(int(i+1)),{std::max(4,a+5),3,jmax(0,b-std::max(4,a+5)-2),20},12,ui::text,true);
        }
        if(drag>0){g.setColour(ui::pink);g.drawVerticalLine(x(preview),1.f,float(getHeight()-1));}
    }
    void mouseDown(const MouseEvent& e)override
    {
        grabKeyboardFocus();drag=-1;if(plan.boundaries.size()<2)return;
        if(e.mods.isPopupMenu()){if(erase)erase(hit(e.x));return;}
        if(e.getNumberOfClicks()>1)return;
        const auto index=hit(e.x);if(select)select(index);
        for(int i=jmax(1,index);i<=jmin(int(plan.boundaries.size())-2,index+1);++i)
            if(std::abs(x(plan.boundaries[size_t(i)])-e.x)<6){drag=i;preview=plan.boundaries[size_t(i)];break;}
    }
    void mouseDrag(const MouseEvent& e)override
    {
        if(drag>0){preview=jlimit(plan.boundaries[size_t(drag-1)]+1,plan.boundaries[size_t(drag+1)]-1,at(e.x));repaint();}
    }
    void mouseUp(const MouseEvent& e)override
    {
        if(e.mods.isPopupMenu() || plan.frames<=0 || e.getNumberOfClicks()>1)return;
        const int boundary=drag;drag=-1;
        if(boundary>0 && e.getDistanceFromDragStart()>2){if(move)move(boundary,preview);}
        else if(audition)audition(hit(e.x));
        repaint();
    }
    void mouseDoubleClick(const MouseEvent& e)override{if(add && plan.frames>1)add(at(e.x));}
    void mouseWheelMove(const MouseEvent& e,const MouseWheelDetails& w)override
    {
        if(plan.frames<1)return;
        if(e.mods.isShiftDown() || std::abs(w.deltaX)>std::abs(w.deltaY)){
            left=jlimit<Frame>(0,plan.frames-span,left-Frame(span*(w.deltaX!=0?w.deltaX:w.deltaY)*.6));
        }else{
            auto anchor=at(e.x);const auto f=jlimit(0.,1.,double(e.x)/jmax(1,getWidth()));
            span=jlimit<Frame>(jmin<Frame>(plan.frames,64),plan.frames,Frame(span*std::exp(-2.3*w.deltaY)));
            left=jlimit<Frame>(0,plan.frames-span,anchor-Frame(span*f));
        }
        repaint();
    }
    bool keyPressed(const KeyPress& k)override
    {
        if(plan.boundaries.size()<2)return false;
        if(k==KeyPress::spaceKey){if(audition)audition(current);return true;}
        if(k==KeyPress::deleteKey || k==KeyPress::backspaceKey){if(erase)erase(current);return true;}
        if(k==KeyPress::leftKey || k==KeyPress::rightKey){if(select)select(jlimit(0,int(plan.boundaries.size())-2,current+(k==KeyPress::rightKey?1:-1)));return true;}
        return false;
    }
private:
    AudioThumbnail& thumbnail;const samplerSlices::Plan& plan;Frame left=0,span=0,preview=0;int current=0,drag=-1;
    int x(Frame f)const{return roundToInt(jlimit(-100000.,100000.,double(f-left)*getWidth()/jmax<Frame>(1,span)));}
    Frame at(int px)const{return jlimit<Frame>(0,plan.frames,left+std::llround(double(px)*span/jmax(1,getWidth())));}
    int hit(int px)const{return jlimit(0,int(plan.boundaries.size())-2,int(std::upper_bound(plan.boundaries.begin(),plan.boundaries.end(),at(px))-plan.boundaries.begin())-1);}
};
}
class SamplerSliceWindow::Panel final:public Component,private ChangeListener
{
public:
    Panel(samplerConversion::Source s,AudioDeviceManager& d,SamplerSliceActions callbacks):source(std::move(s)),devices(d),actions(std::move(callbacks)),deck(d),thumb(128,formats,cache),wave(thumb,plan)
    {
        formats.registerBasicFormats();thumb.addChangeListener(this);setOpaque(true);
        for(Component* c:std::initializer_list<Component*>{&mode,&amount,&wave,&fit,&preview,&remove,&set,&position,&mute,&make,&status})addAndMakeVisible(c);
        mode.addItem("Transients",1);mode.addItem("Beat grid",2);mode.addItem("Equal divisions",3);mode.setSelectedId(1,dontSendNotification);mode.setTitle("Slice method");amount.setTitle("Slice density");
        position.setTitle("Selected slice start frame");position.setInputRestrictions(14,"0123456789");mute.setButtonText("Mute original clip");mute.setToggleState(source.trackId.isNotEmpty(),dontSendNotification);mute.setVisible(source.trackId.isNotEmpty());
        status.setFont(brand::font(13));status.setColour(Label::textColourId,ui::dim);make.primary=true;
        mode.onChange=[this]{choices();analyse(false);};amount.onChange=[this]{analyse(false);};choices();
        fit.onClick=[this]{wave.fit();};preview.onClick=[this]{play(selected);};
        remove.onClick=[this]{erase(selected);};set.onClick=[this]{move(selected,position.getText().getLargeIntValue());};
        position.onReturnKey=set.onClick;make.onClick=[this]{commit();};
        wave.select=[this](int i){selected=i;display();};wave.audition=[this](int i){play(i);};
        wave.move=[this](int i,Frame f){move(i,f);};wave.erase=[this](int i){erase(i);};
        wave.add=[this](Frame f){auto v=plan.boundaries;auto it=std::lower_bound(v.begin(),v.end(),f);if(it==v.end()||*it==f)return;
            const int idx=int(it-v.begin());v.insert(it,f);edit(std::move(v),idx);};
        setSize(840,432);analyse(true);
    }
    ~Panel()override{if(cancel)cancel->store(true);stop();thumb.removeChangeListener(this);}
    void stop(){++playId;deck.stop();}
    void hide(){stop();if(cancel)cancel->store(true);++workId;}
    void paint(Graphics& g)override
    {
        g.fillAll(Colour(0xff161b22));ui::label(g,source.name,{18,10,getWidth()-34,34},24,ui::text,true);
        ui::label(g,source.trackId.isEmpty()?"Collected take":"Edited source before channel processing",{19,45,getWidth()-38,20},13,ui::dim);
        ui::label(g,"Slice start frame",position.getBounds().translated(0,-21),12,ui::quiet);
        ui::label(g,"Double-click to split. Drag a boundary to trim. Scroll to zoom.",{18,wave.getBottom()+4,getWidth()-30,21},12.5f,ui::dim);
    }
    void resized()override
    {
        auto r=getLocalBounds().reduced(18,12);r.removeFromTop(62);auto controls=r.removeFromTop(30);
        mode.setBounds(controls.removeFromLeft(150));controls.removeFromLeft(6);amount.setBounds(controls.removeFromLeft(136));fit.setBounds(controls.removeFromRight(60));
        r.removeFromTop(10);auto foot=r.removeFromBottom(34);make.setBounds(foot.removeFromRight(make.preferredWidth()));status.setBounds(foot.withTrimmedRight(6));
        r.removeFromBottom(12);auto tools=r.removeFromBottom(30);
        preview.setBounds(tools.removeFromLeft(preview.preferredWidth()));tools.removeFromLeft(6);remove.setBounds(tools.removeFromLeft(remove.preferredWidth()));
        tools.removeFromLeft(14);position.setBounds(tools.removeFromLeft(106));tools.removeFromLeft(5);set.setBounds(tools.removeFromLeft(50));mute.setBounds(tools.removeFromRight(155));
        r.removeFromBottom(39);wave.setBounds(r);
    }
private:
    samplerConversion::Source source;AudioDeviceManager& devices;SamplerSliceActions actions;mediaWork::Audition deck;
    std::shared_ptr<Scratch> scratch=std::make_shared<Scratch>();std::shared_ptr<std::atomic<bool>> cancel;
    samplerSlices::Plan plan;AudioFormatManager formats;AudioThumbnailCache cache{2};AudioThumbnail thumb;SliceWave wave;
    ComboBox mode,amount;TextEditor position;ToggleButton mute;Label status;
    ui::Button fit{"Fit"},preview{"Listen",ui::Icon::play},remove{"Join left"},set{"Set"},make{"Create instrument",ui::Icon::add};
    bool ready=false,busy=false;int selected=0;uint64_t workId=0,playId=0;
    void changeListenerCallback(ChangeBroadcaster*)override{wave.repaint();}
    void note(String s){status.setText(s,dontSendNotification);}
    void choices(){
        amount.clear(dontSendNotification);
        if(mode.getSelectedId()==1){amount.addItem("Fewer onsets",1);amount.addItem("Normal",2);amount.addItem("More onsets",3);}
        else if(mode.getSelectedId()==2){amount.addItem("1/4 note",1);amount.addItem("1/8 note",2);amount.addItem("1/16 note",3);amount.addItem("1/8 triplet",4);}
        else for(int i:{4,8,16,32,64})amount.addItem(String(i)+" divisions",i);
        amount.setSelectedId(mode.getSelectedId()==3?16:2,dontSendNotification);
    }
    void display(){
        const bool on=!busy&&ready && plan.boundaries.size()>1;make.setEnabled(on);preview.setEnabled(on);mode.setEnabled(!busy&&ready);amount.setEnabled(!busy&&ready);wave.setEnabled(on);
        selected=jlimit(0,jmax(0,int(plan.boundaries.size())-2),selected);wave.highlight(selected);position.setEnabled(on&&selected>0);set.setEnabled(on&&selected>0);remove.setEnabled(on&&selected>0);
        if(on){position.setText(String(int64(plan.boundaries[size_t(selected)])),false);samplerSlices::Layout layout;
            if(samplerSlices::layout(plan,layout).wasOk())note(String(layout.pads)+" slices  /  "+String(layout.tracks)+" instrument "+(layout.tracks==1?"track":"tracks"));}
    }
    void edit(std::vector<Frame> marks,int index){auto r=samplerSlices::setBoundaries(plan,std::move(marks));if(r.failed()){note(r.getErrorMessage());return;}stop();selected=index;display();}
    void move(int i,Frame f){if(i<=0||i+1>=int(plan.boundaries.size()))return;auto v=plan.boundaries;v[size_t(i)]=f;edit(std::move(v),i);}
    void erase(int i){if(i<=0||i+1>=int(plan.boundaries.size()))return;auto v=plan.boundaries;v.erase(v.begin()+i);edit(std::move(v),i-1);}
    void analyse(bool first){
        stop();if(cancel)cancel->store(true);cancel=std::make_shared<std::atomic<bool>>(false);const auto ticket=++workId;
        samplerSlices::Options o;const int n=amount.getSelectedId();
        if(mode.getSelectedId()==1)o.sensitivity=n==1?.24f:n==3?.80f:.52f;
        else if(mode.getSelectedId()==2){o.mode=samplerSlices::Mode::grid;o.gridBeats=n==1?1.:n==2?.5:n==3?.25:1./3.;}
        else{o.mode=samplerSlices::Mode::even;o.divisions=n;}
        busy=true;display();note(first?"Preparing the edited audio...":"Finding slice boundaries...");
        workers().addJob([safe=SafePointer<Panel>(this),src=source,files=scratch,stopFlag=cancel,first,o,ticket]{
            auto cancelled=[&]{return stopFlag->load();};Result r=Result::ok();samplerSlices::Plan result;
            if(first){r=files->folder.createDirectory();if(r.wasOk())r=samplerConversion::print(src,files->wave(),cancelled);}
            if(r.wasOk()&&!cancelled())r=samplerSlices::analyse(files->wave(),ConductorMap(src.clock),src.clip.beat,src.clip.beat+src.clip.length,o,result,cancelled);
            MessageManager::callAsync([safe,r,result=std::move(result),ticket,first]()mutable{
                if(!safe||safe->workId!=ticket)return;safe->busy=false;
                if(r.failed()){safe->display();safe->note(r.getErrorMessage());return;}
                safe->plan=std::move(result);safe->ready=true;safe->selected=0;if(first)safe->thumb.setSource(new FileInputSource(safe->scratch->wave()));
                safe->wave.fit();safe->display();
            });
        });
    }
    void play(int i){
        if(busy||i<0||i+1>=int(plan.boundaries.size()))return;
        auto* hw=devices.getCurrentAudioDevice();if(!hw){note("Select an audio output to audition slices.");return;}
        stop();const auto id=playId;reference::Source info;info.file=scratch->wave();info.sampleRate=plan.rate;info.samples=plan.frames;info.channels=plan.channels;
        info.bytes=info.file.getSize();info.modified=info.file.getLastModificationTime().toMilliseconds();
        const double a=plan.boundaries[size_t(i)]/plan.rate,b=plan.boundaries[size_t(i+1)]/plan.rate,rate=hw->getCurrentSampleRate();
        auto result=std::make_shared<std::unique_ptr<reference::Player>>();
        workers().addJob([safe=SafePointer<Panel>(this),keep=scratch,result,info,a,b,rate,id]{
            String err;*result=reference::Player::openEncoded(info,rate,{a,b,a,false},err);
            MessageManager::callAsync([safe,result,id,err]{
                if(!safe||safe->playId!=id)return;
                if(!*result){safe->note(err);return;}auto player=std::move(*result);
                if(safe->actions.beginAudition && !safe->actions.beginAudition())return;
                player->setMonitor(-5.f);if(!safe->deck.start(std::move(player)))safe->note("The audio output changed.");
            });
        });
    }
    void commit(){
        if(busy||!ready || !actions.snapshot || !actions.install || (actions.canCommit&&!actions.canCommit()))return;
        stop();auto s=std::make_shared<Session>(actions.snapshot());const auto revision=actions.revision();const auto ticket=++workId;
        busy=true;display();note("Collecting source audio and MIDI...");
        workers().addJob([safe=SafePointer<Panel>(this),s,src=source,files=scratch,p=plan,m=mute.getToggleState(),revision,ticket,stopFlag=cancel]{
            std::vector<Track> pages;int first=-1;File output;
            auto r=samplerSlices::buildTracks(files->wave(),ConductorMap(src.clock),p,src.name,pages,[&]{return stopFlag->load();});
            if(r.wasOk()&&!stopFlag->load())r=samplerConversion::insert(*s,src,files->wave(),p,std::move(pages),m,first,output);
            MessageManager::callAsync([safe,s,r,first,revision,ticket,output]{
                if(!safe||safe->workId!=ticket)return;safe->busy=false;safe->display();
                if(r.failed()){safe->note(r.getErrorMessage());return;}
                if(safe->actions.revision()!=revision || !safe->actions.canCommit()){safe->note("Session changed; collection retained in "+output.getFileName());return;}
                safe->actions.install(std::move(*s),first);
            });
        });
    }
};
SamplerSliceWindow::SamplerSliceWindow(samplerConversion::Source s,AudioDeviceManager& dev,Component& owner,SamplerSliceActions a):
    DocumentWindow("Slice to Meridian",ui::panel,closeButton|maximiseButton)
{
    setUsingNativeTitleBar(true);panel=new Panel(std::move(s),dev,std::move(a));setContentOwned(panel,true);
    setResizable(true,false);setResizeLimits(680,335,1800,1100);centreAroundComponent(&owner,840,432);setVisible(true);
}
SamplerSliceWindow::~SamplerSliceWindow(){panel->hide();}
void SamplerSliceWindow::stopAudition(){panel->stop();}
void SamplerSliceWindow::closeButtonPressed(){panel->hide();setVisible(false);}
}
