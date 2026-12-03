#include "InstrumentOutputsWindow.h"
#include <algorithm>
#include <juce_audio_basics/juce_audio_basics.h>

namespace studio
{
using namespace juce;
namespace
{
const Colour base{0xff12171c},card{0xff1c232a},line{0xff34404a},ink{0xffeff3f0},soft{0xffb7c1c5},muted{0xff8e9da6};
String channels(int n)
{
    return n==1?"Mono":n==2?"Stereo":n>2?String(n)+" channels":"Layout unavailable";
}
void title(Component& c,const String& name){c.setName(name);c.setTitle(name);}
void label(Graphics& g,const String& s,Rectangle<int> r,float size,Colour col,bool bold=false)
{
    g.setFont(brand::font(size,bold));g.setColour(col);g.drawText(s,r,Justification::centredLeft,true);
}
}
class InstrumentOutputsWindow::Panel final:public Component,private ListBoxModel,private Timer
{
    class BusRow final:public Component
    {
      public:
        explicit BusRow(Panel& p):owner(p)
        {
            for(auto* b:{&open,&more}){b->setWantsKeyboardFocus(true);addAndMakeVisible(*b);}
            more.setTooltip("Rename or remove this output strip.");
            open.onClick=[this]{
                const auto row=model;auto safe=Component::SafePointer<Panel>(&owner);
                if(row.stripId.isNotEmpty() && safe->actions.showStrip)safe->actions.showStrip(row.stripId);
                else if(safe->actions.create){auto r=safe->actions.create(row.bus);if(safe)safe->result(r);}
                if(safe)safe->refresh();
            };
            more.onClick=[this]{
                if(model.stripId.isEmpty() || model.bus==0)return;
                PopupMenu menu;menu.addItem(1,"Rename mixer strip...");menu.addItem(2,"Remove mixer strip...");
                const auto id=model.stripId;menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&more),
                    [safe=Component::SafePointer<Panel>(&owner),id](int action){
                        if(!safe)return;
                        if(action==1&&safe->actions.rename)safe->actions.rename(id);
                        if(action==2&&safe->actions.remove)safe->actions.remove(id);
                    });
            };
        }
        void set(InstrumentOutputRow row)
        {
            model=std::move(row);const bool present=model.stripId.isNotEmpty();
            open.setButtonText(present?"Show strip":"Create strip");open.primary=!present&&model.canCreate;
            title(open,(present?"Show ":"Create ")+model.name+" mixer strip");
            open.setEnabled(present || (model.available&&model.canCreate));
            open.setTooltip(present?"Select "+model.stripName+" in the arrangement, mixer and rack.":owner.data.frozen?"Thaw the instrument to add an unprinted output.":"Create a mixer strip for "+model.name+".");
            more.setVisible(present&&model.bus>0);title(more,"Options for "+model.name+" mixer strip");
            setTitle(model.name+" / "+channels(model.channels));setDescription(present?model.stripName:"No mixer strip");
            resized();repaint();
        }
        void resized()override
        {
            auto r=getLocalBounds().reduced(9,6);
            more.setBounds(r.removeFromRight(34).reduced(0,4));r.removeFromRight(5);
            open.setBounds(r.removeFromRight(98).reduced(0,4));
            textArea=r.withTrimmedLeft(36).withTrimmedRight(5);
        }
        void paint(Graphics& g)override
        {
            auto r=getLocalBounds().reduced(1,1);const auto col=owner.data.colour;
            g.setColour(model.bus==owner.focused?card.brighter(.09f):card);g.fillRoundedRectangle(r.toFloat(),5);
            g.setColour(line);g.drawRoundedRectangle(r.toFloat().reduced(.5f),5,1);
            if(model.bus==owner.focused){g.setColour(col);g.fillRoundedRectangle(float(r.getX()),float(r.getY()+6),2.7f,float(r.getHeight()-12),1.3f);}
            auto icon=Rectangle<float>(17.f,17.f).withCentre({23.f,float(r.getCentreY())});
            if(model.channels==1){g.setColour(col);g.drawEllipse(icon.reduced(3),1.6f);}
            else{g.setColour(col);g.drawEllipse(icon.withWidth(10).reduced(0,2.5f),1.5f);g.drawEllipse(icon.withWidth(10).translated(6,0).reduced(0,2.5f),1.5f);}
            auto t=textArea;auto a=t.removeFromTop(t.getHeight()/2+2);label(g,model.name,a,15.2f,ink,true);
            auto info=channels(model.channels)+(model.available?String():"  /  unavailable");
            if(model.stripId.isNotEmpty())info+="  /  "+model.stripName;
            else info+="  /  no mixer strip";
            label(g,info,t,12.3f,soft);
        }
        void mouseDown(const MouseEvent&)override{owner.focused=model.bus;owner.list.repaint();repaint();}
        std::unique_ptr<AccessibilityHandler> createAccessibilityHandler()override
        {return std::make_unique<AccessibilityHandler>(*this,AccessibilityRole::group);}
      private:
        Panel& owner;InstrumentOutputRow model;Rectangle<int> textArea;
        ui::Button open{"Show strip"},more{"..."};
    };
  public:
    Panel(InstrumentOutputActions a,int initial):actions(std::move(a)),focused(initial),list("Output buses",this)
    {
        setOpaque(true);title(list,"Instrument output buses");list.setRowHeight(56);list.setOutlineThickness(0);
        list.setColour(ListBox::backgroundColourId,base);list.getVerticalScrollBar().setColour(ScrollBar::thumbColourId,line);
        title(editor,"Open source instrument editor");editor.setTooltip("Open the live instrument that produces these buses.");
        title(source,"Show source MIDI strip");source.setTooltip("Select the owning MIDI channel in the arrangement, mixer and rack.");
        title(reload,"Refresh instrument outputs");reload.setTooltip("Read the current plug-in bus layout and pad assignments.");
        source.onClick=[this]{if(actions.showStrip&&!data.id.isEmpty())actions.showStrip(data.id);};editor.onClick=[this]{if(actions.openInstrument)actions.openInstrument();};
        reload.onClick=[this]{refresh();};
        title(pad,"Meridian pad");title(target,"Pad destination bus");title(assign,"Assign Meridian pad output");
        pad.setTooltip("Select a Meridian pad to change its output bus.");target.setTooltip("Create a strip for an auxiliary bus before assigning pads to it.");
        for(int i=0;i<16;++i)pad.addItem("Pad "+String(i+1).paddedLeft('0',2)+"  /  "+MidiMessage::getMidiNoteName(36+i,true,true,3),i+1);
        pad.setSelectedId(1,dontSendNotification);pad.onChange=[this]{setPad();};target.onChange=[this]{padButtons();};
        assign.onClick=[this]{if(actions.assignPad)result(actions.assignPad(pad.getSelectedId()-1,target.getSelectedId()-1));refresh();};
        for(Component* c:std::initializer_list<Component*>{&list,&source,&editor,&reload,&pad,&target,&assign,&feedback})addAndMakeVisible(c);
        title(feedback,"Instrument output status");feedback.setBorderSize({});feedback.setFont(brand::font(13));feedback.setColour(Label::textColourId,soft);
        refresh();startTimerHz(4);
    }
    ~Panel()override{stopTimer();list.setModel(nullptr);}
    int getNumRows()override{return int(data.buses.size());}
    String getNameForRow(int n)override{return isPositiveAndBelow(n,getNumRows())?data.buses[size_t(n)].name:String{};}
    void paintListBoxItem(int,Graphics&,int,int,bool)override{}
    Component* refreshComponentForRow(int n,bool,Component* existing)override
    {
        std::unique_ptr<BusRow> row(dynamic_cast<BusRow*>(existing));
        if(!isPositiveAndBelow(n,getNumRows()))return nullptr;
        if(!row)row=std::make_unique<BusRow>(*this);row->set(data.buses[size_t(n)]);return row.release();
    }
    void refresh()
    {
        if(!actions.read)return;
        data=actions.read();if(actions.revision)lastRevision=actions.revision();
        const bool available=data.id.isNotEmpty();source.setEnabled(available);editor.setEnabled(available&&!data.frozen);list.updateContent();list.repaint();
        const bool hasPads=data.padOutputs.size()==16;
        for(Component* c:std::initializer_list<Component*>{&pad,&target,&assign})c->setVisible(hasPads);
        target.clear(dontSendNotification);
        if(hasPads)for(const auto& row:data.buses)if(row.bus>=0 && row.bus<4)
        {
            const int id=row.bus+1;target.addItem(row.name+(row.stripId.isEmpty()?" (create strip)":String{}),id);
            target.setItemEnabled(id,row.available&&row.stripId.isNotEmpty());
        }
        setPad();if(data.issue.isNotEmpty())message(data.issue);else if(data.frozen)message("The instrument is frozen. Printed output strips keep their own mix.");
        else if(!available)message("The source instrument is no longer in this project.");
        resized();repaint();
    }
    void resized()override
    {
        auto r=getLocalBounds().reduced(16,11);
        auto header=r.removeFromTop(56);reload.setBounds(header.removeFromRight(72).withSizeKeepingCentre(72,29));
        header.removeFromRight(6);editor.setBounds(header.removeFromRight(117).withSizeKeepingCentre(117,29));header.removeFromRight(6);
        source.setBounds(header.removeFromRight(94).withSizeKeepingCentre(94,29));head=header;r.removeFromTop(8);
        feedback.setBounds(r.removeFromBottom(22));r.removeFromBottom(6);
        if(pad.isVisible())
        {
            padArea=r.removeFromBottom(83);r.removeFromBottom(10);
            auto row=padArea.reduced(12,8).removeFromBottom(29);
            assign.setBounds(row.removeFromRight(103));row.removeFromRight(8);pad.setBounds(row.removeFromLeft(jmin(184,row.getWidth()/2)));row.removeFromLeft(8);target.setBounds(row);
        }
        else padArea={};
        list.setBounds(r);
    }
    void paint(Graphics& g)override
    {
        g.fillAll(base);auto h=head;g.setColour(data.colour);g.fillRoundedRectangle(float(h.getX()),float(h.getY()+6),3,float(h.getHeight()-12),1.5f);
        h.removeFromLeft(12);label(g,data.source.isEmpty()?"Instrument outputs":data.source,h.removeFromTop(31),22,ink,true);
        label(g,data.instrument,h,13.5f,soft);
        if(!padArea.isEmpty()){g.setColour(card);g.fillRoundedRectangle(padArea.toFloat(),5);g.setColour(line);g.drawRoundedRectangle(padArea.toFloat().reduced(.5f),5,1);
            label(g,"Meridian pad routing",padArea.reduced(12,6).removeFromTop(24),15,ink,true);}
    }
  private:
    void result(const Result& r){if(r.failed())message(r.getErrorMessage());else message({});}
    void message(const String& s){feedback.setText(s,dontSendNotification);feedback.setTooltip(s);}
    void setPad()
    {
        auto i=pad.getSelectedId()-1;
        if(isPositiveAndBelow(i,int(data.padOutputs.size())))target.setSelectedId(data.padOutputs[size_t(i)]+1,dontSendNotification);
        padButtons();
    }
    void padButtons()
    {
        auto i=pad.getSelectedId()-1,b=target.getSelectedId()-1;
        const auto found=std::find_if(data.buses.begin(),data.buses.end(),[b](const auto& row){return row.bus==b&&row.available&&row.stripId.isNotEmpty();});
        assign.setEnabled(!data.frozen&&isPositiveAndBelow(i,int(data.padOutputs.size()))&&found!=data.buses.end()&&data.padOutputs[size_t(i)]!=b);
    }
    void timerCallback()override{if(isShowing()&&actions.revision&&actions.revision()!=lastRevision)refresh();}
    InstrumentOutputActions actions;InstrumentOutputView data;std::uint64_t lastRevision=0;int focused=0;
    ListBox list;ui::Button source{"Show source"},editor{"Open instrument"},reload{"Refresh"},assign{"Assign pad"};
    ComboBox pad,target;Label feedback;Rectangle<int> head,padArea;
};
InstrumentOutputsWindow::InstrumentOutputsWindow(Component& owner,InstrumentOutputActions actions,int initialBus):
    DocumentWindow("Instrument outputs",base,closeButton)
{
    setUsingNativeTitleBar(true);panel=new Panel(std::move(actions),initialBus);setContentOwned(panel,true);
    setResizable(true,false);setResizeLimits(560,360,1100,940);
    centreAroundComponent(&owner,jlimit(560,720,owner.getWidth()-30),jlimit(360,506,owner.getHeight()-45));
}
InstrumentOutputsWindow::~InstrumentOutputsWindow(){clearContentComponent();}
void InstrumentOutputsWindow::refresh(){if(panel)panel->refresh();}
void InstrumentOutputsWindow::closeButtonPressed(){setVisible(false);}
}
