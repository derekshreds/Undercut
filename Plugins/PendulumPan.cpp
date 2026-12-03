#include "PendulumPan.h"
#include "VectorClock.h"
#include "../Source/UI/BrandFonts.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace studio::devices
{
namespace
{
using namespace juce;
enum Control { rate, shape, depth, center, offset, trim, division, lock, anchor, anchorHz, swing, sourceWidth, count };
constexpr size_t smoothed = trim + 1;
constexpr std::array<const char*,count> ids{"rate","shape","depth","center","phaseOffset","trim",
                                           "syncDivision","phaseLock","anchor","anchorHz","swing","keepSourceWidth"};
constexpr std::array<const char*,3> shapes{"Sine","Triangle","Soft square"};
struct Dial
{
    Control id;
    const char *label, *unit, *tooltip;
    float low, high, step, skew;
};
constexpr Dial swingDial{swing,"Swing","%",
    "Length of the first half of the cycle. At 50% both halves are equal. Phase rotates the movement.",50.f,75.f,.1f,0.f};
constexpr Dial anchorDial{anchorHz,"Anchor cutoff","Hz",
    "Frequencies below this point move less when Low anchor is on.",40.f,500.f,1.f,160.f};
constexpr Dial widthDial{sourceWidth,"Keep source width","%",
    "At 100%, pan the Mid signal and keep the source's original Side contribution.",0.f,100.f,.1f,0.f};
constexpr std::array<Dial,8> dials{{
    {rate,"Rate","Hz","Cycles per second in Free mode.",.025f,16.f,.001f,.55f},
    {depth,"Depth","%","Move around Center within the available stereo range.",0.f,100.f,.1f,0.f},
    {center,"Center","%","Shift the middle of the motion toward either speaker.",-100.f,100.f,.1f,0.f},
    {offset,"Phase","deg","Rotate the movement around the cycle. 180 degrees flips left and right.",0.f,360.f,.1f,0.f},
    {trim,"Trim","dB","Adjust stereo output level after the pan movement.",-18.f,6.f,.1f,0.f},
    swingDial,
    anchorDial,
    widthDial
}};
struct Program { const char *name; std::array<float,count> values; };
constexpr std::array<Program,5> bank{{
    {"Pocket drift",  {.28f,0,42,0,  0,-.5f, 0,0, 0,160,50}},
    {"Quarter sway",  {.40f,0,66,0,  0,-1.f, 8,1, 0,160,50}},
    {"Offbeat steps", {.46f,2,54,0, 90,-1.f, 6,1, 0,160,50}},
    {"Slow orbit",    {.18f,1,58,-8,180,-.5f,11,1, 0,160,50}},
    {"Hat chase",     {.43f,1,42,9,270,-.6f, 5,1, 0,160,50}}
}};

AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    AudioProcessorValueTreeState::ParameterLayout layout;
    const auto add = [&](const Dial& dial,int version)
    {
        NormalisableRange<float> range(dial.low,dial.high,dial.step);
        if (dial.skew > 0.f) range.setSkewForCentre(dial.skew);
        layout.add(std::make_unique<AudioParameterFloat>(ParameterID{ids[dial.id],version},dial.label,range,
            bank[0].values[dial.id],AudioParameterFloatAttributes().withLabel(dial.unit)));
    };
    for (const auto& dial : dials)
        if (dial.id <= trim)
            add(dial,1);
    StringArray choices;
    for (auto* form : shapes) choices.add(form);
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[shape],1},"Shape",choices,0));
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[division],1},"Rate division",
                                                       vectorClock::divisions(),0));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID{ids[lock],1},"Phase Lock",false));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID{ids[anchor],2},"Low anchor",false));
    add(anchorDial,2);
    add(swingDial,3);
    add(widthDial,4);
    return layout;
}

double wrap(double cycles) noexcept { return cycles - std::floor(cycles); }
float ease(float x) noexcept { return x*x*(3.f-2.f*x); }

// Cascade two Butterworth high-pass sections. Subtracting this output from
// dry gives the complementary anchor without delaying either output channel.
struct HighPass
{
    static constexpr double damping = MathConstants<double>::sqrt2;
    double s1 = 0., s2 = 0.;
    double process(double input,double a1,double a2,double a3) noexcept
    {
        const auto delta = input-s2;
        const auto middle = a1*s1+a2*delta;
        const auto low = s2+a2*s1+a3*delta;
        s1 = 2.*middle-s1;
        s2 = 2.*low-s2;
        return input-damping*middle-low;
    }
};

class Pendulum final : public AudioProcessor
{
public:
    Pendulum() : AudioProcessor(BusesProperties().withInput("In",AudioChannelSet::stereo(),true)
                                                 .withOutput("Out",AudioChannelSet::stereo(),true)),
                 state(*this,nullptr,"PendulumPan",makeLayout())
    {
        for (size_t i = 0; i < raw.size(); ++i) raw[i] = state.getRawParameterValue(ids[i]);
    }
    const String getName() const override { return "Pendulum Pan"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    bool hasEditor() const override { return true; }
    AudioProcessorEditor* createEditor() override;
    double getTailLengthSeconds() const override { return 0.; }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override
    {
        const auto in = layout.getMainInputChannelSet();
        return (in == AudioChannelSet::stereo() || in == AudioChannelSet::mono()) && in == layout.getMainOutputChannelSet();
    }
    int getNumPrograms() override { return int(bank.size()); }
    int getCurrentProgram() override { return program.load(std::memory_order_relaxed); }
    const String getProgramName(int index) override
    {
        return isPositiveAndBelow(index,getNumPrograms()) ? String(bank[size_t(index)].name) : String();
    }
    void setCurrentProgram(int index) override
    {
        if (!isPositiveAndBelow(index,getNumPrograms())) return;
        for (size_t i = 0; i < ids.size(); ++i)
            if (auto* parameter = state.getParameter(ids[i]))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(bank[size_t(index)].values[i]));
        program.store(index,std::memory_order_relaxed);
    }
    void changeProgramName(int,const String&) override {}
    void getStateInformation(MemoryBlock& output) override
    {
        auto copy = state.copyState();
        copy.setProperty("factoryProgram",getCurrentProgram(),nullptr);
        if (auto xml = copy.createXml()) copyXmlToBinary(*xml,output);
    }
    void setStateInformation(const void* data,int bytes) override
    {
        const auto xml = getXmlFromBinary(data,bytes);
        if (!xml || !xml->hasTagName("PendulumPan")) return;
        auto copy = ValueTree::fromXml(*xml);
        for (const auto control : {anchor,anchorHz,swing,sourceWidth})
            if (!copy.getChildWithProperty("id",ids[control]).isValid())
            {
                ValueTree item("PARAM");
                item.setProperty("id",ids[control],nullptr);
                item.setProperty("value",bank[0].values[control],nullptr);
                copy.appendChild(item,nullptr);
            }
        program.store(jlimit(0,getNumPrograms()-1,int(copy.getProperty("factoryProgram",0))),std::memory_order_relaxed);
        state.replaceState(copy);
    }
    void prepareToPlay(double sampleRate,int) override
    {
        sampleHz = std::isfinite(sampleRate) ? jlimit(1000.,768000.,sampleRate) : 48000.;
        fadeLength = jmax(1,roundToInt(.024*sampleHz));
        panCoeff = float(1.-std::exp(-1./(.00045*sampleHz)));
        for (auto& control : settings) control.reset(sampleHz,.018);
        active.reset(sampleHz,.012);
        anchorMix.reset(sampleHz,.024);
        anchorCutoff.reset(sampleHz,.030);
        swingHalf.reset(sampleHz,.024);
        widthProtection.reset(sampleHz,.024);
        anchorMix.setCurrentAndTargetValue(0.f);
        anchorRunning = false;
        anchorFilters = {};
        for (size_t i = 0; i < sine.size(); ++i)
            sine[i] = std::sin(MathConstants<float>::twoPi*float(i)/float(sine.size()));
        pan = last = 0.f;
        first = true;
        fadeRemaining = 0;
        setLatencySamples(0);
        reset();
    }
    void releaseResources() override {}
    void reset() override
    {
        transport = {};
        phase = 0.;
        priorDivision = 0;
        hadGrid = false;
        if (!first) startFade();
    }
    void processBlock(AudioBuffer<float>& audio,MidiBuffer&) override { render(audio,false); }
    void processBlockBypassed(AudioBuffer<float>& audio,MidiBuffer&) override { render(audio,true); }

    enum Status { free, tempo, locked, fallback, mono, bypassed };
    AudioProcessorValueTreeState state;
    std::atomic<float> position{0.f};
    std::atomic<int> status{free};

private:
    float read(size_t index) const noexcept
    {
        const auto value = raw[index]->load(std::memory_order_relaxed);
        return std::isfinite(value) ? value : bank[0].values[index];
    }
    void startFade() noexcept
    {
        fadeStart = last;
        fadeRemaining = fadeLength;
    }
    float waveform(double cycles,float form) const noexcept
    {
        const float p = float(wrap(cycles));
        const float table = p*float(sine.size());
        const auto n = int(table);
        const float a = sine[size_t(n)&(sine.size()-1)], b = sine[size_t(n+1)&(sine.size()-1)];
        const auto harmonic = a+(table-float(n))*(b-a);
        const auto triangle = 1.f-4.f*std::abs(float(wrap(double(p)+.25))-.5f);
        if (form <= 1.f) return harmonic+form*(triangle-harmonic);
        const auto edge = jlimit(-1.f,1.f,harmonic*2.35f);
        const auto square = edge*(1.5f-.5f*edge*edge);
        // Round the square shape's edges to avoid hard channel switches.
        return triangle+(form-1.f)*(square-triangle);
    }
    void render(AudioBuffer<float>& audio,bool bypass)
    {
        ScopedNoDenormals denormals;
        const auto frames = audio.getNumSamples();
        const auto channels = std::min(getMainBusNumOutputChannels(),audio.getNumChannels());
        if (frames <= 0 || channels == 0) return;
        if (channels == 1)
        {
            position.store(0.f,std::memory_order_relaxed);
            status.store(mono,std::memory_order_relaxed);
            return;
        }

        const int note = jlimit(0,vectorClock::Clock::barDivision,roundToInt(read(division)));
        const bool wantsGrid = note > 0 && read(lock) >= .5f;
        bool grid = false;
        double advance = 0., growth = 1.;
        if (note > 0)
        {
            if (priorDivision == 0) transport = {};
            const auto predicted = transport.nextBeat;
            const auto oldPeriod = transport.period(priorDivision);
            auto* host = getPlayHead();
            const auto timeline = host ? host->getPosition() : Optional<AudioPlayHead::PositionInfo>{};
            transport.update(timeline,frames,sampleHz);
            const auto period = transport.period(note);
            const auto bpm = timeline ? timeline->getBpm() : Optional<double>{};
            grid = wantsGrid && transport.grid && bpm && std::isfinite(*bpm) && *bpm > 0.;
            if (grid)
            {
                const auto origin = note == vectorClock::Clock::barDivision ? transport.bar : 0.;
                const auto aligned = wrap((transport.beat-origin)/period);
                if (!first && (!hadGrid || transport.discontinuity || note != priorDivision ||
                               (note == vectorClock::Clock::barDivision && transport.meterChanged) ||
                               std::abs(std::remainder(aligned-phase,1.)) > .001))
                    startFade();
                phase = aligned;
            }
            else if (note == priorDivision && oldPeriod == period && transport.grid && !transport.discontinuity)
                phase = wrap(phase+(transport.beat-predicted)/period);
            advance = transport.beatsPerSample/period;
            if (transport.slope != 0.)
            {
                const auto exponent = transport.slope/(60.*sampleHz);
                growth = std::exp(exponent);
                advance *= std::expm1(exponent)/exponent;
            }
        }
        priorDivision = note;
        hadGrid = grid;

        const std::array<float,smoothed> targets{read(rate),read(shape),read(depth)*.01f,read(center)*.01f,
                                                 read(offset)/360.f,Decibels::decibelsToGain(read(trim))};
        for (size_t i = 0; i < targets.size(); ++i)
        {
            auto& smooth = settings[i];
            if (first) smooth.setCurrentAndTargetValue(targets[i]);
            else
            {
                const auto base = smooth.getTargetValue();
                smooth.setTargetValue(i == offset ? base + std::remainder(targets[i]-base,1.f) : targets[i]);
            }
        }
        if (first) active.setCurrentAndTargetValue(bypass ? 0.f : 1.f);
        else active.setTargetValue(bypass ? 0.f : 1.f);
        const auto firstHalf = jlimit(.5f,.75f,read(swing)/100.f);
        if (first) swingHalf.setCurrentAndTargetValue(firstHalf);
        else swingHalf.setTargetValue(firstHalf);
        const auto preserveWidth = jlimit(0.f,1.f,read(sourceWidth)*.01f);
        if (first) widthProtection.setCurrentAndTargetValue(preserveWidth);
        else widthProtection.setTargetValue(preserveWidth);
        const auto usingAnchor = read(anchor) >= .5f;
        const bool runAnchor = usingAnchor || anchorMix.getCurrentValue() > 0.f;
        if (runAnchor)
        {
            const auto hz = jlimit(double(anchorDial.low),double(anchorDial.high),double(read(anchorHz)));
            const auto coefficient = std::tan(MathConstants<double>::pi*std::min(hz/sampleHz,.45));
            if (!anchorRunning)
            {
                anchorFilters = {};
                anchorCutoff.setCurrentAndTargetValue(coefficient);
            }
            else anchorCutoff.setTargetValue(coefficient);
            if (first) anchorMix.setCurrentAndTargetValue(usingAnchor ? 1.f : 0.f);
            else anchorMix.setTargetValue(usingAnchor ? 1.f : 0.f);
        }
        anchorRunning = runAnchor;
        auto* left = audio.getWritePointer(0);
        auto* right = audio.getWritePointer(1);

        for (int i = 0; i < frames; ++i)
        {
            const auto freeRate = double(settings[rate].getNextValue())/sampleHz;
            const auto form = settings[shape].getNextValue();
            const auto amount = settings[depth].getNextValue();
            const auto middle = settings[center].getNextValue();
            const auto rotation = settings[offset].getNextValue();
            const auto gain = settings[trim].getNextValue();
            const auto live = active.getNextValue();
            const double half = swingHalf.getNextValue();
            double swingPhase = phase;
            if (half != .5)
            {
                // Stretch the first half and compress the second without moving the cycle boundary.
                // Rotate after the warp so adding half a turn still reverses the stereo motion.
                swingPhase = phase < half ? .5*phase/half : .5+.5*(phase-half)/(1.-half);
            }
            const float wanted = middle+amount*(1.f-std::abs(middle))*waveform(swingPhase+rotation,form);
            if (first)
            {
                pan = wanted;
                first = false;
            }
            else
            {
                const auto error = wanted-pan;
                pan = std::abs(error) < 1.e-7f ? wanted : pan+panCoeff*error;
            }
            last = pan;
            if (fadeRemaining > 0)
            {
                const float progress = 1.f-float(fadeRemaining)/float(fadeLength);
                last = fadeStart+ease(progress)*(pan-fadeStart);
                --fadeRemaining;
            }

            // Transfer signal from the departing side into the other side.
            // At unity trim L + R is invariant, including uncorrelated stereo.
            const float l = std::isfinite(left[i]) ? left[i] : 0.f;
            const float r = std::isfinite(right[i]) ? right[i] : 0.f;
            const auto balance = last*live;
            const bool toRight = balance >= 0.f;
            const auto width = widthProtection.getNextValue();
            const auto donor = [toRight,width](float leftSample,float rightSample)
            {
                const auto channel = toRight ? leftSample : rightSample;
                if (width == 0.f) return channel;
                const auto mid = .5f*leftSample + .5f*rightSample;
                return width == 1.f ? mid : channel + width*(mid-channel);
            };
            auto moved = donor(l,r);
            if (anchorRunning)
            {
                const auto g = anchorCutoff.getNextValue();
                const auto a1 = 1. / (1. + g*(HighPass::damping+g)), a2 = a1*g, a3 = a2*g;
                const auto high = [&](size_t channel,float input)
                {
                    auto& filters = anchorFilters[channel];
                    return float(filters[1].process(filters[0].process(input,a1,a2,a3),a1,a2,a3));
                };
                const auto lHigh = high(0,l), rHigh = high(1,r);
                const auto upper = donor(lHigh,rHigh);
                const auto blend = anchorMix.getNextValue();
                if (blend > 0.f)
                    moved = blend == 1.f ? upper : moved + blend*(upper-moved);
                else if (!usingAnchor)
                    anchorRunning = false;
            }
            const auto transfer = balance*moved;
            const auto level = 1.f+live*(gain-1.f);
            left[i] = (l-transfer)*level;
            right[i] = (r+transfer)*level;

            phase += note == 0 ? freeRate : advance;
            if (phase >= 1.) phase -= 1.;
            advance *= growth;
        }
        position.store(last*active.getCurrentValue(),std::memory_order_relaxed);
        status.store(bypass ? bypassed : grid ? locked : wantsGrid ? fallback : note > 0 ? tempo : free,
                     std::memory_order_relaxed);
    }

    std::array<std::atomic<float>*,count> raw{};
    std::array<SmoothedValue<float>,smoothed> settings;
    SmoothedValue<float> active{1.f};
    SmoothedValue<float> anchorMix{0.f};
    SmoothedValue<float> swingHalf{.5f};
    SmoothedValue<float> widthProtection{0.f};
    SmoothedValue<double> anchorCutoff;
    std::array<std::array<HighPass,2>,2> anchorFilters;
    std::array<float,2048> sine{};
    vectorClock::Clock transport;
    std::atomic<int> program{0};
    double sampleHz = 48000., phase = 0.;
    float pan = 0.f, last = 0.f, fadeStart = 0.f, panCoeff = .045f;
    int priorDivision = 0, fadeLength = 1152, fadeRemaining = 0;
    bool first = true, hadGrid = false, anchorRunning = false;
};

const Colour surface{0xff121824}, well{0xff1b2433}, border{0xff3a465e}, paper{0xffe9effb},
             quiet{0xffacbaca}, sky{0xff95c8ff}, rose{0xffffa7ab};

class PendulumEditor final : public AudioProcessorEditor, private Timer
{
public:
    explicit PendulumEditor(Pendulum& owner) : AudioProcessorEditor(owner), effect(owner)
    {
        for (int i = 0; i < effect.getNumPrograms(); ++i) preset.addItem(effect.getProgramName(i),i+1);
        preset.setTitle("Factory preset");
        preset.setSelectedId(effect.getCurrentProgram()+1,dontSendNotification);
        preset.onChange = [this] { effect.setCurrentProgram(preset.getSelectedId()-1); };
        addAndMakeVisible(preset);
        clock.addItemList(vectorClock::divisions(),1);
        clock.setTitle("Rate division");
        clock.setTooltip("Select Free for a rate in hertz or a musical division per full cycle.");
        for (int i = 0; i < int(shapes.size()); ++i) wave.addItem(shapes[size_t(i)],i+1);
        wave.setTitle("Shape");
        addAndMakeVisible(clock);
        addAndMakeVisible(wave);
        phaseLock.setTitle("Phase Lock");
        phaseLock.setTooltip("Align synced cycles to the host playhead while it supplies tempo and position.");
        addAndMakeVisible(phaseLock);
        lowAnchor.setTitle("Low anchor");
        lowAnchor.setTooltip("Keep the lows in their original channels while panning the upper signal.");
        addAndMakeVisible(lowAnchor);
        clockLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(effect.state,ids[division],clock);
        waveLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(effect.state,ids[shape],wave);
        phaseLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(effect.state,ids[lock],phaseLock);
        anchorLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(effect.state,ids[anchor],lowAnchor);
        for (size_t i = 0; i < knobs.size(); ++i)
        {
            const auto& def = dials[i];
            auto& knob = knobs[i];
            knob.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
            knob.setTextBoxStyle(Slider::TextBoxBelow,false,78,23);
            knob.setTitle(def.label);
            knob.setTooltip(def.tooltip);
            knob.setTextValueSuffix(" "+String(def.unit));
            knob.setColour(Slider::rotarySliderFillColourId,i == 2 ? rose : sky);
            knob.setColour(Slider::rotarySliderOutlineColourId,border);
            knob.setColour(Slider::thumbColourId,paper);
            knob.setColour(Slider::textBoxTextColourId,paper);
            knob.setColour(Slider::textBoxBackgroundColourId,surface);
            knob.setColour(Slider::textBoxOutlineColourId,border);
            addAndMakeVisible(knob);
            links[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(effect.state,ids[def.id],knob);
        }
        clock.onChange = [this] { refreshMode(); };
        lowAnchor.onClick = [this] { refreshMode(); };
        refreshMode();
        setSize(791,401);
        startTimerHz(30);
    }

    void resized() override
    {
        preset.setBounds(getWidth()-211,18,190,30);
        clock.setBounds(20,59,121,29);
        wave.setBounds(151,59,116,29);
        phaseLock.setBounds(277,59,119,29);
        lowAnchor.setBounds(405,59,122,29);
        auto content = getLocalBounds().reduced(20,0).withTrimmedTop(104).withTrimmedBottom(17);
        trace = content.removeFromTop(161);
        content.removeFromTop(10);
        for (size_t i = 0; i < labels.size(); ++i)
        {
            auto cell = content.removeFromLeft(content.getWidth()/int(labels.size()-i));
            labels[i] = cell.removeFromTop(25);
            knobs[i].setBounds(cell.reduced(6,3));
        }
    }

    int getControlParameterIndex(Component& component) override
    {
        return &component == &knobs.back() ? effect.state.getParameter(ids[sourceWidth])->getParameterIndex() : -1;
    }

    void paint(Graphics& g) override
    {
        g.fillAll(surface);
        draw(g,"Pendulum Pan",{19,12,330,39},25,paper,true);
        for (size_t i = 0; i < labels.size(); ++i)
            draw(g,dials[i].label,labels[i],13,knobs[i].isEnabled() ? paper : quiet,true,Justification::centred);
        g.setColour(well);
        g.fillRoundedRectangle(trace.toFloat(),8.f);
        g.setColour(border);
        g.drawRoundedRectangle(trace.toFloat().reduced(.5f),8.f,1.f);
        auto area = trace.reduced(13,8);
        auto heading = area.removeFromTop(25);
        draw(g,"Stereo pan",heading,14,paper,true);
        const auto mode = effect.status.load(std::memory_order_relaxed);
        const auto name = mode == Pendulum::locked ? "Following host phase" : mode == Pendulum::tempo ? "Tempo sync" :
            mode == Pendulum::fallback ? "Tempo sync / waiting for host phase" : mode == Pendulum::mono ? "Mono pass-through" :
            mode == Pendulum::bypassed ? "Bypassed" : "Free rate";
        draw(g,name,heading,11.5f,quiet,false,Justification::centredRight);

        const auto footer = area.removeFromBottom(23);
        auto guides = area.removeFromLeft(22);
        const auto plot = area.reduced(2,5).toFloat();
        const auto y = [&](float x) { return plot.getCentreY()+x*.5f*plot.getHeight(); };
        for (const auto sign : {-1.f,0.f,1.f})
        {
            const auto row = roundToInt(y(sign));
            g.setColour(border.withAlpha(sign == 0.f ? 1.f : .54f));
            g.drawHorizontalLine(row,plot.getX(),plot.getRight());
            if (sign != 0.f) draw(g,sign < 0.f ? "L" : "R",{guides.getX(),row-8,18,16},11.5f,quiet);
        }
        Path path;
        for (size_t i = 0; i < history.size(); ++i)
        {
            const auto x = plot.getX()+float(i)*plot.getWidth()/float(history.size()-1);
            const auto row = y(history[(cursor+i)%history.size()]);
            if (i == 0) path.startNewSubPath(x,row);
            else path.lineTo(x,row);
        }
        g.setColour(sky);
        g.strokePath(path,PathStrokeType(1.7f));
        const auto last = history[(cursor+history.size()-1)%history.size()];
        const auto v = roundToInt(std::abs(last)*100.f);
        draw(g,v == 0 ? "Centered" : String(v)+"% "+(last < 0.f ? "left" : "right"),footer,12,sky,true);
        draw(g,"Mono fold preserved at 0 dB trim",footer,11.5f,quiet,false,Justification::centredRight);
    }

private:
    static void draw(Graphics& g,const String& text,Rectangle<int> where,float size,Colour tint,bool heavy = false,
                     Justification align = Justification::centredLeft)
    {
        g.setFont(brand::font(size,heavy));
        g.setColour(tint);
        g.drawFittedText(text,where,align,1,.88f);
    }
    void refreshMode()
    {
        const auto synced = clock.getSelectedId() > 1;
        knobs.front().setEnabled(!synced);
        phaseLock.setEnabled(synced);
        const auto stereo = effect.getMainBusNumOutputChannels() > 1;
        lowAnchor.setEnabled(stereo);
        knobs[5].setEnabled(stereo);
        knobs[6].setEnabled(stereo && lowAnchor.getToggleState());
        knobs[7].setEnabled(stereo);
    }
    void timerCallback() override
    {
        if (effect.getCurrentProgram()+1 != preset.getSelectedId())
            preset.setSelectedId(effect.getCurrentProgram()+1,dontSendNotification);
        refreshMode();
        history[cursor] = effect.position.load(std::memory_order_relaxed);
        cursor = (cursor+1)%history.size();
        repaint(trace);
    }
    Pendulum& effect;
    ComboBox preset, clock, wave;
    ToggleButton phaseLock{"Phase Lock"}, lowAnchor{"Low anchor"};
    TooltipWindow tips{this};
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> clockLink,waveLink;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> phaseLink, anchorLink;
    std::array<Slider,dials.size()> knobs;
    std::array<Rectangle<int>,dials.size()> labels;
    std::array<std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment>,dials.size()> links;
    Rectangle<int> trace;
    std::array<float,120> history{};
    size_t cursor = 0;
};

AudioProcessorEditor* Pendulum::createEditor() { return new PendulumEditor(*this); }
}

std::unique_ptr<juce::AudioProcessor> makePendulumPan()
{
    return std::make_unique<Pendulum>();
}
}
