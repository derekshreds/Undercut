#include "../Plugins/PulseDuck.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr double sampleRate = 48000.;
constexpr float leftLevel = .61f, rightLevel = -.37f;

void check(bool ok, const String& message)
{
    if (!ok) throw std::runtime_error(("Pulse Duck: " + message).toStdString());
}
RangedAudioParameter& parameter(AudioProcessor& processor, const String& id)
{
    for (auto* param : processor.getParameters())
        if (auto* p = dynamic_cast<RangedAudioParameter*>(param); p && p->getParameterID() == id)
            return *p;
    throw std::runtime_error(("Missing Pulse Duck parameter " + id).toStdString());
}
void set(AudioProcessor& processor, const String& id, float value)
{
    auto& param = parameter(processor,id);
    param.setValueNotifyingHost(param.convertTo0to1(value));
}
float value(AudioProcessor& processor, const String& id)
{
    auto& param = parameter(processor,id);
    return param.convertFrom0to1(param.getValue());
}
void setup(AudioProcessor& processor, bool sidechain, float curve = 0.f, int div = 3)
{
    set(processor,"mode",sidechain ? 1.f : 0.f);
    set(processor,"division",float(div));
    set(processor,"depth",12.f);
    set(processor,"attack",5.f);
    set(processor,"hold",30.f);
    set(processor,"recovery",100.f);
    set(processor,"shape",curve);
    set(processor,"threshold",-16.f);
}

AudioBuffer<float> programme(int channels, int samples)
{
    AudioBuffer<float> buffer(channels,samples);
    buffer.clear();
    for (int n = 0; n < samples; ++n)
    {
        buffer.setSample(0,n,leftLevel);
        if (channels > 1) buffer.setSample(1,n,rightLevel);
    }
    return buffer;
}

struct Playhead final : AudioPlayHead
{
    Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying(playing);
        if (timing)
        {
            const auto pos = start + (slope == 0. ? frame * bpm / (sampleRate * 60.)
                : bpm * std::expm1(slope * frame / (sampleRate * 60.)) / slope);
            const auto bar = 4.*meter.numerator/meter.denominator;
            info.setBpm(bpm + slope * (pos - start));
            info.setPpqPosition(pos);
            info.setTimeSignature(meter);
            info.setPpqPositionOfLastBarStart(anchor + std::floor((pos-anchor)/bar)*bar);
        }
        return info;
    }
    int frame = 0;
    double bpm = 120., start = 0., anchor = 0., slope = 0.;
    TimeSignature meter{4,4};
    bool playing = true, timing = true;
};

void render(AudioProcessor& processor, AudioBuffer<float>& audio, bool irregular,
            Playhead* clock = nullptr, int startFrame = 0, bool bypassed = false)
{
    constexpr int chunks[]{1, 57, 255, 129, 512, 13, 77};
    MidiBuffer midi;
    for (int first = 0, n = 0; first < audio.getNumSamples();)
    {
        const auto size = std::min(audio.getNumSamples()-first,irregular ? chunks[n++%7] : 128);
        if (clock) clock->frame = startFrame+first;
        AudioBuffer<float> block(audio.getArrayOfWritePointers(),audio.getNumChannels(),first,size);
        if (bypassed) processor.processBlockBypassed(block,midi);
        else processor.processBlock(block,midi);
        first += size;
    }
}

AudioBuffer<float> bandFixture(double rate)
{
    AudioBuffer<float> audio(4, roundToInt(rate * .35));
    audio.clear();
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        audio.setSample(0, i, .32f * float(std::sin(MathConstants<double>::twoPi * 48. * i / rate)));
        audio.setSample(1, i, .21f * float(std::sin(MathConstants<double>::twoPi * 2400. * i / rate)));
    }
    // Only the right key channel triggers so the test also detects loss of the linked detector.
    audio.setSample(3, roundToInt(rate * .035), .88f);
    return audio;
}

void prepareBand(AudioProcessor& processor)
{
    auto routing = processor.getBusesLayout();
    routing.inputBuses.set(1, AudioChannelSet::stereo());
    check(processor.setBusesLayout(routing), "duck band fixture could not enable its key");
    setup(processor, true);
    set(processor, "attack", 2.f);
    set(processor, "hold", 157.f);
    set(processor, "recovery", 86.f);
}

bool identical(const AudioBuffer<float>& a, const AudioBuffer<float>& b)
{
    if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples()) return false;
    for (int c = 0; c < a.getNumChannels(); ++c)
        if (!std::equal(a.getReadPointer(c), a.getReadPointer(c) + a.getNumSamples(), b.getReadPointer(c))) return false;
    return true;
}

void checkGridTempoRamp()
{
    auto effect = devices::makePulseDuck();
    setup(*effect, false, 0.f, 1);
    set(*effect, "attack", 2.f);
    set(*effect, "recovery", 290.f);
    for (const auto slope : {12.5, -9.})
    {
        Playhead clock;
        clock.bpm = slope > 0. ? 98. : 152.;
        clock.start = .25;
        clock.slope = slope;
        effect->setPlayHead(&clock);
        const auto print = [&](const std::vector<int>& sizes) {
            effect->prepareToPlay(sampleRate, 4096);
            auto audio = programme(2, int(sampleRate * 2));
            MidiBuffer midi;
            for (int at = 0, block = 0; at < audio.getNumSamples(); ++block)
            {
                const auto frames = std::min(audio.getNumSamples() - at, sizes[size_t(block) % sizes.size()]);
                AudioBuffer<float> range(audio.getArrayOfWritePointers(), 2, at, frames);
                clock.frame = at;
                effect->processBlock(range, midi);
                at += frames;
            }
            return audio;
        };
        const auto early = print({97, 128, 215, 51}), offline = print({4096});
        for (int i = int(sampleRate / 3); i < early.getNumSamples(); ++i)
            check(std::abs(early.getSample(0, i) - offline.getSample(0, i)) < 5.e-5f,
                  "Tempo-ramp bass ducking shifted between playback and render block sizes");
        effect->setPlayHead(nullptr);
    }
}

void checkBand()
{
    auto unit = devices::makePulseDuck();
    auto& control = parameter(*unit, "duckBelowHz");
    check(unit->getParameters().size() == 13 && unit->getParameters()[8] == &control &&
          control.getName(128) == "Duck below" && control.isAutomatable() && control.getDefaultValue() == 0.f &&
          control.getText(0.f, 64) == "Full band" && value(*unit, "duckBelowHz") == 0.f,
          "duck band moved older parameters or lost its neutral automation value");

    prepareBand(*unit);
    MemoryBlock neutral;
    unit->getStateInformation(neutral);
    auto legacy = AudioProcessor::getXmlFromBinary(neutral.getData(), int(neutral.getSize()));
    check(legacy != nullptr, "could not inspect the neutral state");
    const auto archivedBand = [&]() -> XmlElement* {
        for (auto* child : legacy->getChildIterator())
            if (child->getStringAttribute("id") == "duckBelowHz") return child;
        return nullptr;
    }();
    check(archivedBand != nullptr, "current state omitted duck band");
    legacy->removeChildElement(archivedBand, true);
    MemoryBlock archive;
    AudioProcessor::copyXmlToBinary(*legacy, archive);
    for (double rate : {48000., 96000.})
    {
        const auto source = bandFixture(rate);
        const auto first = roundToInt(rate * .0625), window = roundToInt(rate * .0625);
        auto print = [&](float hz, bool irregular, bool bypass = false) {
            set(*unit, "duckBelowHz", hz);
            unit->prepareToPlay(rate, 512);
            auto audio = source;
            render(*unit, audio, irregular, nullptr, 0, bypass);
            return audio;
        };
        const auto full = print(0.f, false);
        const auto band = print(165.f, true);
        check(unit->getLatencySamples() == 0 && unit->getTailLengthSeconds() > 0.,
              "the active band lost zero-latency routing or its filter tail");
        check(identical(band, print(165.f, false)), "keyed band render depends on callback partition");
        const auto low = band.getRMSLevel(0, first, window) / source.getRMSLevel(0, first, window);
        const auto high = band.getRMSLevel(1, first, window) / source.getRMSLevel(1, first, window);
        check(low > .30f && low < .40f && high > .996f && high <= 1.0001f &&
              full.getRMSLevel(1, first, window) < .26f * source.getRMSLevel(1, first, window),
              "165 Hz band did not attenuate the 48 Hz bass and protect the 2.4 kHz program");
        for (int c = 0; c < 4; ++c)
        {
            const auto beforeKey = c >= 2 ? source.getNumSamples() : roundToInt(rate * .035);
            for (int i = 0; i < beforeKey; ++i)
                check(band.getSample(c, i) == source.getSample(c, i), "band colored program before the key or edited key audio");
            for (int i = roundToInt(rate * .33); i < source.getNumSamples(); ++i)
                if (band.getSample(c, i) != source.getSample(c, i))
                    check(false, "inactive envelope changed the signal after recovery at " + String(rate) + " Hz, channel " +
                          String(c) + ", frame " + String(i) + ", residual " +
                          String(band.getSample(c, i) - source.getSample(c, i), 10));
        }
        check(identical(source, print(165.f, false, true)), "active band changed host bypass on a fresh graph");
        auto automate = [&](bool irregular) {
            set(*unit, "duckBelowHz", 0.f);
            unit->prepareToPlay(rate, 512);
            auto audio = source;
            const int edges[]{0, roundToInt(rate * .049), roundToInt(rate * .107), roundToInt(rate * .161),
                              source.getNumSamples()};
            constexpr float bandValues[]{0.f, 165.f, 360.f, 0.f};
            for (size_t i = 0; i < std::size(bandValues); ++i)
            {
                set(*unit, "duckBelowHz", bandValues[i]);
                AudioBuffer<float> piece(audio.getArrayOfWritePointers(), audio.getNumChannels(),
                                         edges[i], edges[i + 1] - edges[i]);
                render(*unit, piece, irregular);
            }
            return audio;
        };
        const auto moved = automate(true);
        check(identical(moved, automate(false)) &&
              moved.getRMSLevel(1, first, window) > .98f * source.getRMSLevel(1, first, window),
              "automated band shifted the key or depends on callback partition");
        for (int i = roundToInt(rate * .167); i < source.getNumSamples(); ++i)
            check(moved.getSample(0, i) == full.getSample(0, i) && moved.getSample(1, i) == full.getSample(1, i),
                  "returning to Full band did not restore the original envelope");

        set(*unit, "duckBelowHz", 165.f);
        MemoryBlock active;
        unit->getStateInformation(active);
        unit->setStateInformation(archive.getData(), int(archive.getSize()));
        check(value(*unit, "duckBelowHz") == 0.f && unit->getTailLengthSeconds() == 0.,
              "archived state retained the active band");
        unit->setStateInformation(active.getData(), int(active.getSize()));
        check(value(*unit, "duckBelowHz") == 165.f && identical(band, print(165.f, true)),
              "active duck band changed on recall");
    }
}

constexpr double firstHit = .051, rebound = .068, beat = 60./126.;

AudioBuffer<float> keyLockoutFixture(double rate, unsigned echoes = 3)
{
    AudioBuffer<float> audio(4,roundToInt(.91*rate));
    audio.clear();
    constexpr auto tau = MathConstants<double>::twoPi;
    for (int i=0;i<audio.getNumSamples();++i)
    {
        const auto t=i/rate;
        audio.setSample(0,i,.32f*float(std::sin(tau*55.*t)));
        audio.setSample(1,i,.16f*float(std::sin(tau*2400.*t)+.34*std::sin(tau*3600.*t)));
    }
    const auto keyHit=[&](double seconds,float level,double frequency) {
        const auto onset=roundToInt(seconds*rate);
        for (int i=0; i<roundToInt(.014*rate); ++i)
        {
            const auto t=i/rate;
            const auto sample=level*float(std::cos(tau*frequency*t)*std::exp(-280.*t));
            audio.addSample(3,onset+i,sample);
        }
    };
    for (unsigned i=0;i<2;++i)
    {
        const auto position=firstHit+i*beat;
        keyHit(position,.88f,84.);
        if (echoes & (1u<<i)) keyHit(position+rebound,.49f,450.);
    }
    return audio;
}

void lockoutSettings(AudioProcessor& unit,float milliseconds,float below)
{
    prepareBand(unit);
    set(unit,"attack",2.f);
    set(unit,"hold",15.f);
    set(unit,"recovery",92.f);
    set(unit,"keyLockout",milliseconds);
    set(unit,"duckBelowHz",below);
}

AudioBuffer<float> printLockout(AudioProcessor& unit,double rate,unsigned echoes,bool irregular,bool edit=false)
{
    auto audio=keyLockoutFixture(rate,echoes);
    unit.setRateAndBufferSizeDetails(rate,512);
    unit.prepareToPlay(rate,512);
    if (!edit)
        render(unit,audio,irregular);
    else
    {
        const int at=roundToInt((firstHit+.023)*rate);
        AudioBuffer<float> before(audio.getArrayOfWritePointers(),4,0,at);
        render(unit,before,irregular);
        set(unit,"keyLockout",12.f);
        AudioBuffer<float> after(audio.getArrayOfWritePointers(),4,at,audio.getNumSamples()-at);
        render(unit,after,irregular);
    }
    return audio;
}

bool sameMain(const AudioBuffer<float>& a,const AudioBuffer<float>& b)
{
    for (int c=0;c<2;++c)
        for (int i=0;i<a.getNumSamples();++i)
            if (a.getSample(c,i)!=b.getSample(c,i)) return false;
    return true;
}

double windowGain(const AudioBuffer<float>& dry,const AudioBuffer<float>& wet,int channel,double start,double rate)
{
    const auto at=roundToInt(start*rate), count=roundToInt(.014*rate);
    return Decibels::gainToDecibels(double(wet.getRMSLevel(channel,at,count))/dry.getRMSLevel(channel,at,count));
}

void checkLockout()
{
    auto unit=devices::makePulseDuck();
    auto& control=parameter(*unit,"keyLockout");
    check(control.getParameterIndex()==9 && control.getVersionHint()==3 && control.isAutomatable() &&
          control.convertFrom0to1(control.getDefaultValue())==12.f &&
          control.convertFrom0to1(0.f)==0.f && control.convertFrom0to1(1.f)==250.f,
          "Key lockout host mapping changed");
    for (double rate : {44100.,48000.,96000.})
    {
        const auto dry=keyLockoutFixture(rate);
        lockoutSettings(*unit,12.f,145.f);
        const auto legacy=printLockout(*unit,rate,3,true);
        const auto clean=printLockout(*unit,rate,0,false);
        lockoutSettings(*unit,113.f,145.f);
        const auto locked=printLockout(*unit,rate,3,true);
        check(sameMain(locked,clean) && identical(locked,printLockout(*unit,rate,3,false)),
              "Rejected reflections changed the clean trigger timing or callback partitions");
        const auto age=firstHit+.097;
        const auto change=windowGain(dry,locked,0,age,rate)-windowGain(dry,legacy,0,age,rate);
        const auto low=windowGain(dry,locked,0,firstHit+beat+.007,rate);
        const auto high=windowGain(dry,locked,1,firstHit+beat+.007,rate);
        check(change>6. && low < -6. && std::abs(high)<.10 &&
              unit->getLatencySamples()==0,
              "Rebound inserted extra low ducking or the next real hit moved: "
                  +String(change,3)+" dB rebound, "+String(low,3)+"/"+String(high,3)+" dB split");
        for (int c:{2,3})
            for (int i=0;i<dry.getNumSamples();++i)
                check(dry.getSample(c,i)==locked.getSample(c,i),"Key lockout modified the source key channel");
        const auto automated=printLockout(*unit,rate,3,true,true);
        const auto secondOnly=printLockout(*unit,rate,2,false);
        check(sameMain(automated,secondOnly),
              "Changing lockout rearmed a running window or missed the next captured duration");
    }
    lockoutSettings(*unit,113.f,145.f);
    const auto stereo=printLockout(*unit,sampleRate,3,true);
    auto routing=unit->getBusesLayout();
    routing.inputBuses.set(0,AudioChannelSet::mono());
    routing.inputBuses.set(1,AudioChannelSet::mono());
    routing.outputBuses.set(0,AudioChannelSet::mono());
    check(unit->setBusesLayout(routing),"Mono lockout layout refused");
    const auto keyed=keyLockoutFixture(sampleRate);
    AudioBuffer<float> mono(2,keyed.getNumSamples());
    mono.copyFrom(0,0,keyed,0,0,keyed.getNumSamples());
    mono.copyFrom(1,0,keyed,3,0,keyed.getNumSamples());
    unit->prepareToPlay(sampleRate,128);
    render(*unit,mono,true);
    for (int i=0;i<mono.getNumSamples();++i)
        check(mono.getSample(0,i)==stereo.getSample(0,i) && mono.getSample(1,i)==keyed.getSample(3,i),
              "Changing to a mono program and key moved the lockout or changed sidechain audio");

    Playhead head;
    head.bpm=126.;
    unit->setPlayHead(&head);
    set(*unit,"mode",0.f);
    const auto grid = [&](float lockout) {
        auto input=programme(1,30720);
        set(*unit,"keyLockout",lockout);
        unit->prepareToPlay(sampleRate,128);
        render(*unit,input,true,&head);
        return input;
    };
    check(identical(grid(0.f),grid(250.f)),"Sidechain lockout altered the host-grid envelope");
    unit->setPlayHead(nullptr);
    set(*unit,"mode",1.f);
    MemoryBlock active;
    set(*unit,"keyLockout",113.f);
    unit->getStateInformation(active);
    const auto xml=AudioProcessor::getXmlFromBinary(active.getData(),int(active.getSize()));
    check(xml!=nullptr,"Could not store Key lockout state");
    auto old=ValueTree::fromXml(*xml);
    old.removeChild(old.getChildWithProperty("id","keyLockout"),nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*old.createXml(),legacy);
    unit->setStateInformation(legacy.getData(),int(legacy.getSize()));
    check(value(*unit,"keyLockout")==12.f,"Old presets did not recall the original debounce");
    unit->setStateInformation(active.getData(),int(active.getSize()));
    check(value(*unit,"keyLockout")==113.f,"Key lockout was lost in the active state");
    unit->setCurrentProgram(3);
    check(value(*unit,"keyLockout")==12.f,"Factory preset inherited a different lockout");
}

void checkKeyCuts()
{
    auto unit = devices::makePulseDuck();
    const String cuts[]{"keyLowCutHz", "keyHighCutHz"};
    for (int i = 0; i < 2; ++i)
    {
        auto& cut = parameter(*unit, cuts[i]);
        check(cut.getParameterIndex() == 10+i && cut.getVersionHint() == 4 && cut.isAutomatable() &&
              cut.getDefaultValue() == 0.f && cut.getText(0.f, 32) == "Off" && value(*unit, cuts[i]) == 0.f,
              "Key cut changed a prior host parameter or lost its Off detent");
    }
    auto routing = unit->getBusesLayout();
    routing.inputBuses.set(1, AudioChannelSet::stereo());
    check(unit->setBusesLayout(routing), "Could not enable both key channels");
    setup(*unit, true);
    set(*unit, "attack", 1.5f);
    set(*unit, "hold", 19.f);
    set(*unit, "recovery", 56.f);
    set(*unit, "duckBelowHz", 145.f);
    for (const auto rate : {44100., 48000., 96000.})
    {
        auto input = programme(4, roundToInt(rate * .60));
        const auto keyBurst = [&](double start, double duration, double hz, int channel) {
            for (int i = 0; i < roundToInt(duration * rate); ++i)
            {
                const auto t = i / rate;
                const auto envelope = std::sin(MathConstants<double>::pi * t / duration);
                input.setSample(channel, roundToInt(start * rate) + i,
                    float(.75 * envelope * envelope * std::sin(MathConstants<double>::twoPi * hz * t)));
            }
        };
        keyBurst(.015, .105, 8., 2);   // Rumble in the left key.
        keyBurst(.235, .038, 3900., 2); // Hat in that same channel.
        keyBurst(.410, .071, 57., 3);   // Kick only on the right key.
        const auto print = [&](float low, float high, bool irregular, bool bypass = false) {
            set(*unit, cuts[0], low);
            set(*unit, cuts[1], high);
            unit->prepareToPlay(rate, 512);
            auto audio = input;
            render(*unit, audio, irregular, nullptr, 0, bypass);
            return audio;
        };
        const auto dryKey = print(0.f,0.f,true);
        const auto focused = print(32.f,148.f,true);
        check(identical(focused,print(32.f,148.f,false)) && identical(input,print(32.f,148.f,true,true)) &&
              unit->getLatencySamples() == 0, "Detector cuts depend on callback size, affect bypass or add latency");
        for (int i = 0; i < roundToInt(.410 * rate); ++i)
            check(focused.getSample(0,i) == leftLevel && focused.getSample(1,i) == rightLevel,
                  "Rumble or hats triggered the filtered detector");
        for (const int c : {2, 3})
            for (int i = 0; i < input.getNumSamples(); ++i)
                check(input.getSample(c,i) == focused.getSample(c,i), "Detector cuts wrote into the key bus");
        const auto rumble = windowGain(input,dryKey,0,.059,rate);
        const auto hat = windowGain(input,dryKey,0,.257,rate);
        const auto kick = windowGain(input,focused,0,.442,rate);
        const auto rightKick = windowGain(input,focused,1,.442,rate);
        check(rumble < -5. && hat < -5. && kick < -7. && rightKick < -7.,
              "Detector cuts missed the kick or the unfiltered control at " + String(rate) + " Hz: " +
              String(rumble,2) + " / " + String(hat,2) + " / " + String(kick,2) + " / " + String(rightKick,2) + " dB");
    }
    MemoryBlock filtered;
    set(*unit, cuts[0], 32.f);
    set(*unit, cuts[1], 148.f);
    unit->getStateInformation(filtered);
    const auto xml = AudioProcessor::getXmlFromBinary(filtered.getData(),int(filtered.getSize()));
    check(xml != nullptr, "Could not store the detector cuts");
    auto archive = ValueTree::fromXml(*xml);
    for (const auto& id : cuts) archive.removeChild(archive.getChildWithProperty("id", id), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*archive.createXml(), legacy);
    unit->setStateInformation(legacy.getData(),int(legacy.getSize()));
    check(value(*unit,cuts[0]) == 0.f && value(*unit,cuts[1]) == 0.f, "An older preset kept an active detector cut");
    unit->setStateInformation(filtered.getData(),int(filtered.getSize()));
    check(value(*unit,cuts[0]) == 32.f && value(*unit,cuts[1]) == 148.f, "Detector cuts did not survive recall");
    unit->setCurrentProgram(3);
    check(value(*unit,cuts[0]) == 0.f && value(*unit,cuts[1]) == 0.f, "An existing factory program inherited detector cuts");
}

constexpr double gentleHit = .05, strongHit = .28, risingHit = .51;

AudioBuffer<float> keyDynamicsFixture(double rate, bool risingAccent = true, bool latePeak = false)
{
    auto audio = programme(4, roundToInt(rate * .74));
    audio.setSample(2, roundToInt(rate * .025), .045f);
    audio.setSample(3, roundToInt(rate * gentleHit), .08f);
    audio.setSample(2, roundToInt(rate * strongHit), .83f);
    audio.setSample(3, roundToInt(rate * risingHit), .08f);
    if (risingAccent) audio.setSample(3, roundToInt(rate * (risingHit + .0025)), .83f);
    if (latePeak) audio.setSample(3, roundToInt(rate * (gentleHit + .013)), .83f);
    return audio;
}

void prepareDynamics(AudioProcessor& unit)
{
    auto routing = unit.getBusesLayout();
    routing.inputBuses.set(1, AudioChannelSet::stereo());
    check(unit.setBusesLayout(routing), "Could not route key dynamics test");
    setup(unit, true);
    set(unit, "threshold", -24.f);
}

void checkKeyDynamics()
{
    auto unit = devices::makePulseDuck();
    auto& amount = parameter(*unit, "keyDynamics");
    check(amount.getParameterIndex() == 12 && amount.getVersionHint() == 5 && amount.isAutomatable() &&
          amount.getDefaultValue() == 0.f && value(*unit, "keyDynamics") == 0.f,
          "Key dynamics changed earlier automation positions or the neutral default");
    prepareDynamics(*unit);
    for (double rate : {44100., 48000., 96000.})
    {
        const auto source = keyDynamicsFixture(rate);
        const auto print = [&](float dynamics, const AudioBuffer<float>& programmeAudio, bool unusual) {
            set(*unit, "keyDynamics", dynamics);
            unit->prepareToPlay(rate, 512);
            auto audio = programmeAudio;
            render(*unit, audio, unusual);
            return audio;
        };
        const auto fixed = print(0.f, source, false);
        const auto follows = print(100.f, source, true);
        const auto blended = print(50.f, source, false);
        const auto falls = print(100.f, keyDynamicsFixture(rate, false, true), false);
        check(identical(follows, print(100.f, source, false)) && unit->getLatencySamples() == 0,
              "Key dynamics depends on block size or adds latency");
        const auto attenuation = [&](const auto& audio, int channel, double seconds) {
            return windowGain(source, audio, channel, seconds + .020, rate);
        };
        const auto gentle = attenuation(follows, 0, gentleHit);
        check(gentle > -3.9 && gentle < -1.5 &&
              attenuation(blended, 0, gentleHit) > -8.4 && attenuation(blended, 0, gentleHit) < gentle - 1.5 &&
              attenuation(fixed, 0, gentleHit) < -11.9 &&
              std::abs(attenuation(follows, 0, strongHit) - attenuation(fixed, 0, strongHit)) < .002 &&
              attenuation(follows, 0, risingHit) < -11.9 &&
              std::abs(attenuation(falls, 0, risingHit) - gentle) < .002 &&
              std::abs(attenuation(falls, 0, gentleHit) - gentle) < .002 &&
              std::abs(attenuation(follows, 1, gentleHit) - gentle) < .002,
              "A filtered key peak did not set the intended linked depth during Attack");
        for (int i = 0; i < roundToInt(gentleHit * rate); ++i)
            check(follows.getSample(0, i) == leftLevel && follows.getSample(1, i) == rightLevel,
                  "A below-threshold key or a future peak changed program before the onset");
        for (int ch : {2, 3})
            check(std::equal(source.getReadPointer(ch), source.getReadPointer(ch) + source.getNumSamples(),
                             follows.getReadPointer(ch)), "Key dynamics changed the detector bus");

        set(*unit, "keyDynamics", 100.f);
        unit->prepareToPlay(rate, 512);
        auto automated = keyDynamicsFixture(rate, false);
        const auto switchFrame = roundToInt((gentleHit + .012) * rate);
        AudioBuffer<float> first(automated.getArrayOfWritePointers(), 4, 0, switchFrame);
        AudioBuffer<float> rest(automated.getArrayOfWritePointers(), 4, switchFrame, source.getNumSamples() - switchFrame);
        render(*unit, first, true);
        set(*unit, "keyDynamics", 0.f);
        render(*unit, rest, false);
        check(std::abs(attenuation(automated, 0, gentleHit) - gentle) < .002 &&
              std::abs(attenuation(automated, 0, risingHit) - attenuation(fixed, 0, risingHit)) < .002,
              "Key dynamics automation changed a held hit or missed the next trigger");
    }

    set(*unit, "keyDynamics", 81.f);
    MemoryBlock active;
    unit->getStateInformation(active);
    auto xml = AudioProcessor::getXmlFromBinary(active.getData(), int(active.getSize()));
    check(xml != nullptr, "Could not inspect key dynamics state");
    auto tree = ValueTree::fromXml(*xml);
    tree.removeChild(tree.getChildWithProperty("id", "keyDynamics"), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*tree.createXml(), legacy);
    unit->setStateInformation(legacy.getData(), int(legacy.getSize()));
    check(value(*unit, "keyDynamics") == 0.f, "A legacy preset kept active key dynamics");
    unit->setStateInformation(active.getData(), int(active.getSize()));
    check(value(*unit, "keyDynamics") == 81.f, "Active key dynamics was lost on recall");

    const auto dry = programme(2, 23000);
    Playhead clock;
    unit->setPlayHead(&clock);
    setup(*unit, false);
    const auto printGrid = [&](float dynamics) {
        set(*unit, "keyDynamics", dynamics);
        unit->prepareToPlay(sampleRate, 512);
        auto audio = dry;
        render(*unit, audio, true, &clock);
        return audio;
    };
    check(identical(printGrid(0.f), printGrid(100.f)), "Key dynamics affected Tempo grid");
    unit->setCurrentProgram(3);
    check(value(*unit, "keyDynamics") == 0.f, "An older factory program inherited key dynamics");
}
}

void checkPulseDuck()
{
    checkGridTempoRamp();
    checkLockout();
    checkKeyCuts();
    checkKeyDynamics();
    using namespace juce;
    auto unit = devices::makePulseDuck();
    check(unit && unit->getName() == "Pulse Duck" && unit->getNumPrograms() == 5, "factory identity");
    check(unit->getBusCount(true) == 2 && unit->getChannelCountOfBus(true,1) == 0,
          "sidechain does not start disabled");
    unit->setCurrentProgram(3);
    check(unit->getProgramName(3) == "Kick Room" && value(*unit,"mode") == 1.f &&
          std::abs(value(*unit,"threshold") + 27.f) < .001f, "sidechain preset did not recall");
    set(*unit,"shape",-63.f);
    MemoryBlock state;
    unit->getStateInformation(state);
    const auto xml = AudioProcessor::getXmlFromBinary(state.getData(),int(state.getSize()));
    check(xml && xml->hasTagName("PulseDuck"),"preset XML root");
    auto restored = devices::makePulseDuck();
    restored->setStateInformation(state.getData(),int(state.getSize()));
    check(restored->getCurrentProgram() == 3 && std::abs(value(*restored,"shape") + 63.f) < .001f,
          "preset or custom recovery shape did not survive restore");

    unit->prepareToPlay(sampleRate,128);
    check(unit->getLatencySamples() == 0,"gain envelope introduced latency");
    setup(*unit,true);
    auto noKey = programme(2,1200);
    render(*unit,noKey,true);
    check(noKey.getSample(0,800) == leftLevel && noKey.getSample(1,800) == rightLevel,
          "key mode listened to program audio without a sidechain");

    Playhead playhead;
    unit->setPlayHead(&playhead);
    setup(*unit,false);
    auto grid = programme(2,32000);
    render(*unit,grid,true,&playhead);
    const auto floor = Decibels::decibelsToGain(-12.f);
    check(grid.getSample(0,0) == leftLevel &&
          std::abs(grid.getSample(0,1000)-floor*leftLevel) < 3.e-5f &&
          grid.getSample(0,8000) == leftLevel &&
          std::abs(grid.getSample(0,25000)-floor*leftLevel) < 3.e-5f,
          "quarter grid did not place an attack, hold and recovery on both beats");
    for (int i = 0; i < grid.getNumSamples(); ++i)
        check(std::abs(grid.getSample(0,i)/leftLevel-grid.getSample(1,i)/rightLevel) < 2.e-6f,
              "grid gain is not stereo linked");

    unit->prepareToPlay(sampleRate,128);
    auto regular = programme(2,grid.getNumSamples());
    render(*unit,regular,false,&playhead);
    for (int i = 0; i < grid.getNumSamples(); ++i)
        check(std::abs(grid.getSample(0,i)-regular.getSample(0,i)) < 1.e-5f,"phase depends on host block size");

    unit->prepareToPlay(sampleRate,128);
    setup(*unit,false,80.f);
    auto early = programme(2,5000);
    render(*unit,early,true,&playhead);
    unit->prepareToPlay(sampleRate,128);
    setup(*unit,false,-80.f);
    auto late = programme(2,5000);
    render(*unit,late,true,&playhead);
    check(early.getSample(0,4080) > late.getSample(0,4080)+.16f,"recovery shape did not re-shape the envelope");

    unit->prepareToPlay(sampleRate,128);
    setup(*unit,false,0.f,5);
    playhead.meter = {7,8};
    playhead.start = playhead.anchor = 5.25;
    auto bars = programme(2,86000);
    render(*unit,bars,true,&playhead);
    check(bars.getSample(0,75000) == leftLevel &&
          std::abs(bars.getSample(0,85000)-floor*leftLevel) < 3.e-5f,
          "bar mode ignored the meter or last-bar anchor");

    playhead.meter = {4,4};
    playhead.start = playhead.anchor = 0.;
    for (bool bypass : {false,true})
    {
        unit->prepareToPlay(sampleRate,128);
        setup(*unit,false);
        auto before = programme(2,1200);
        render(*unit,before,true,&playhead);
        playhead.playing = bypass;
        unit->reset(); // A seek/transport reset must preserve the previous audible gain at the edge.
        auto released = programme(2,1200);
        render(*unit,released,true,&playhead,1200,bypass);
        check(std::abs(released.getSample(0,0)-before.getSample(0,1199)) < .025f &&
              released.getSample(0,1199) == leftLevel,
              "stop or host bypass snapped the gain");
        playhead.playing = true;
    }
    unit->prepareToPlay(sampleRate,128);
    playhead.timing = false;
    auto noTempo = programme(2,600);
    render(*unit,noTempo,true,&playhead);
    check(noTempo.getSample(0,500)==leftLevel,"missing PPQ started an unanchored pump");
    unit->setPlayHead(nullptr);

    auto routing = unit->getBusesLayout();
    routing.inputBuses.set(1,AudioChannelSet::stereo());
    check(unit->setBusesLayout(routing),"could not enable stereo key");
    unit->prepareToPlay(sampleRate,128);
    setup(*unit,true);
    set(*unit,"attack",2.f);
    set(*unit,"hold",10.f);
    set(*unit,"recovery",60.f);
    auto twoHits = programme(4,9500);
    twoHits.setSample(3,1000,.82f);
    twoHits.setSample(3,3400,.85f);
    const AudioBuffer<float> before(twoHits);
    render(*unit,twoHits,true);
    check(twoHits.getSample(0,999) == leftLevel &&
          twoHits.getSample(0,1200)/leftLevel < .27f &&
          twoHits.getSample(0,3300)/leftLevel > .67f &&
          std::abs(twoHits.getSample(0,3400)-twoHits.getSample(0,3399)) < .02f &&
          twoHits.getSample(0,3600)/leftLevel < .27f &&
          twoHits.getSample(0,9000) == leftLevel,
          "external transient did not trigger, recover and cleanly retrigger");
    for (int i = 0; i < twoHits.getNumSamples(); ++i)
    {
        check(twoHits.getSample(2,i) == before.getSample(2,i) && twoHits.getSample(3,i) == before.getSample(3,i),
              "processing modified the unrelated key input");
        check(std::abs(twoHits.getSample(0,i)/leftLevel - twoHits.getSample(1,i)/rightLevel) < 2.e-6f,
              "a right-channel key unlinked the program");
    }

    routing.inputBuses.set(0,AudioChannelSet::mono());
    routing.outputBuses.set(0,AudioChannelSet::mono());
    routing.inputBuses.set(1,AudioChannelSet::mono());
    check(unit->setBusesLayout(routing),"mono program or key layout refused");
    unit->prepareToPlay(sampleRate,128);
    auto latch = programme(2,10240);
    for (int i = 0; i < latch.getNumSamples(); ++i) latch.setSample(1,i,.8f);
    render(*unit,latch,true);
    check(latch.getSample(0,400)/leftLevel < .27f && latch.getSample(0,9000) == leftLevel &&
          latch.getSample(1,9000) == .8f,
          "sustained key repeatedly triggered or wrote into the mono sidechain");
    checkBand();
}
}
