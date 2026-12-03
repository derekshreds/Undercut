// Included in the standalone VST3 host. No Vector DSP implementation is linked.
struct LiftInputs
{
    static constexpr int release = 14400, frames = 43648;
    static MidiBuffer score(int velocity, bool damper, bool sost, bool extra)
    {
        MidiBuffer events;
        events.addEvent(MidiMessage::noteOn(3, 69, uint8(101)), 8);
        if (damper || sost)
            events.addEvent(MidiMessage::controllerEvent(3, sost ? 66 : 64, 127), 3400);
        if (extra)
            events.addEvent(MidiMessage::noteOn(sost ? 3 : 8, 76, uint8(86)), 4400);
        events.addEvent(MidiMessage::noteOff(3, 69, uint8(velocity)), damper || sost ? 8000 : release);
        if (extra)
            events.addEvent(MidiMessage::noteOff(sost ? 3 : 8, 76, uint8(66)), sost ? 9600 : 33000);
        if (damper || sost)
            events.addEvent(MidiMessage::controllerEvent(3, sost ? 66 : 64, 0), release);
        return events;
    }
    static double power(const Signal &data, int start, int count)
    {
        double acc = 0;
        for (int i = start; i < start + count; ++i)
            acc += double(data[2 * i]) * data[2 * i];
        return std::sqrt(acc / count);
    }
    static double rateConstant(const Signal &data)
    {
        auto a = power(data, release + 1200, 1200), b = power(data, release + 6000, 1200);
        check(a > 1.e-7 && b > 1.e-7 && a > b, "Release energy measurement outside useful windows");
        return std::log(a / b) * 10.;
    }
};
void liftPatch(AudioProcessor &p, bool filtered = false)
{
    vectorBase(p);
    normalized(p, "Layer A filter bypass", filtered ? 0.f : 1.f);
    physical(p, "Filter cutoff", 320.f);
    physical(p, "Filter envelope amount", 48.f);
    physical(p, "Filter sustain", 100.f);
    physical(p, "Filter release", 600.f);
    physical(p, "Amplitude attack", 5.f);
    physical(p, "Amplitude release", 800.f);
    normalized(p, "Amplitude sustain", 1.f);
    physical(p, "Key lift to amplitude release", 0);
    physical(p, "Key lift to filter release", 0);
}
Signal liftPrint(Rig &r, int velocity, bool damper = false, bool sost = false, bool extra = false)
{
    prime(r);
    return render(r, LiftInputs::frames, LiftInputs::score(velocity, damper, sost, extra));
}

// Surge XT exposes Release Velocity as source 30 in its documented 1.3.4 modulation-source order.
// Use its own returned VST3 component state and edit the scene A amplitude release XML route.
// The native sub3 header records the UTF-8 XML size; any appended wavetable bytes stay intact.
float surgeRoute(Rig &r, float depth, bool apply)
{
    auto &p = r.p();
    MemoryBlock wrapper;
    p.getStateInformation(wrapper);
    auto outer = AudioProcessor::getXmlFromBinary(wrapper.getData(), int(wrapper.getSize()));
    check(outer && outer->hasTagName("VST3PluginState"), "Cannot read Surge VST3 host state");
    auto *node = outer->getChildByName("IComponent");
    check(node != nullptr, "No Surge component state");
    MemoryBlock raw;
    check(raw.fromBase64Encoding(node->getAllSubText()) && raw.getSize() > 32, "Missing Surge sub3 preset");
    auto *bytes = static_cast<const char *>(raw.getData());
    check(std::memcmp(bytes, "sub3", 4) == 0, "Unsupported Surge component preset");
    const size_t oldSize = ByteOrder::littleEndianInt(bytes + 4);
    check(oldSize <= raw.getSize() - 32, "Bad Surge XML length");
    auto patch = parseXML(String::fromUTF8(bytes + 32, int(oldSize)));
    check(patch && patch->hasTagName("patch"), "Missing Surge patch XML");
    auto *parameters = patch->getChildByName("parameters");
    check(parameters != nullptr, "Missing Surge parameters");
    auto *release = parameters->getChildByName("a_env1_release");
    check(release != nullptr, "Missing Surge scene A amplitude release");
    XmlElement *route = nullptr;
    for (auto *e : release->getChildIterator())
        if (e->hasTagName("modrouting") && e->getIntAttribute("source") == 30)
        {
            route = e;
            break;
        }
    if (!apply)
    {
        check(route && route->hasTagName("modrouting"), "Surge did not recall the release-velocity route");
        return float(route->getDoubleAttribute("depth"));
    }
    if (!route)
        route = release->createNewChildElement("modrouting");
    route->setAttribute("source", 30);
    route->setAttribute("depth", double(depth));
    route->setAttribute("source_index", 0);
    route->setAttribute("muted", 0);
    auto xml = patch->toString(XmlElement::TextFormat{}.singleLine());
    const auto size = xml.getNumBytesAsUTF8();
    MemoryOutputStream stream;
    stream.write(bytes, 4);
    stream.writeInt(int(size));
    stream.write(bytes + 8, 24);
    stream.write(xml.toRawUTF8(), size);
    stream.write(bytes + 32 + oldSize, raw.getSize() - 32 - oldSize);
    node->deleteAllChildElements();
    node->addTextElement(stream.getMemoryBlock().toBase64Encoding());
    AudioProcessor::copyXmlToBinary(*outer, wrapper);
    p.setStateInformation(wrapper.getData(), int(wrapper.getSize()));
    prime(r);
    return depth;
}
double minus12ms(const Signal &data)
{
    constexpr int n = 1200, half = n / 2, step = 24;
    const auto noteOff = LiftInputs::release;
    double before = 0;
    for (int i = noteOff - 3600; i < noteOff - 2400; ++i)
        before += double(data[size_t(i) * 2]) * data[size_t(i) * 2];
    const double target = before * std::pow(10., -12. / 10.);
    std::vector<double> sum(data.size() / 2 + 1);
    for (size_t i = 0; i < data.size() / 2; ++i)
        sum[i + 1] = sum[i] + double(data[2 * i]) * data[2 * i];
    double previous = before;
    for (int i = noteOff; i + half < int(sum.size()); i += step)
    {
        const double e = sum[size_t(i + half)] - sum[size_t(i - half)];
        if (e < target)
        {
            const auto fraction = std::clamp((previous - target) / std::max(1.e-18, previous - e), 0., 1.);
            return 1000. * (i - noteOff - step + fraction * step) / rate;
        }
        previous = e;
    }
    throw std::runtime_error("The release did not reach -12 dB inside the measurement window");
}
void musicalRelease(Rig &r, const File &dir, const String &tag)
{
    MidiBuffer notes;
    const int pitches[]{57, 64, 60, 67, 55, 62, 65, 69}, lifts[]{0, 127, 48, 96, 20, 110, 64, 127};
    for (int i = 0; i < 8; ++i)
    {
        int at = i * 36000 + 43;
        notes.addEvent(MidiMessage::noteOn(1, pitches[i], uint8(101)), at);
        notes.addEvent(MidiMessage::noteOff(1, pitches[i], uint8(lifts[i])), at + 12000);
    }
    prime(r);
    save(dir.getChildFile(tag + ".f32"), render(r, rate * 9, notes));
}
void shapeComparison(Rig &r, const File &dir, bool surge)
{
    auto &p = r.p();
    if (surge)
    {
        surgeBase(p);
        choice(p, "A Filter 1 Type", "Off");
        choice(p, "A Filter 2 Type", "Off");
        physical(p, "A Amp EG Release", 800.f);
        prime(r);
    }
    else
        liftPatch(p);
    std::cout << "processor,depthOct,velocity,expectedReleaseScale,minus12dBms,relativeTimeScale\n";
    for (float depth : {-2.f, 2.f})
    {
        if (surge)
        {
            surgeRoute(r, depth, true);
            const float observed = surgeRoute(r, 0, false);
            check(std::abs(observed - depth) < .0001f, "Surge route depth readback");
            std::cout << "# Surge preset re-read source=30 target=a_env1_release depth=" << observed
                      << " base="
                      << param(p, "A Amp EG Release").getText(param(p, "A Amp EG Release").getValue(), 80)
                      << "\n";
        }
        else
            physical(p, "Key lift to amplitude release", depth);
        double baseline = 0;
        for (int v : {0, 32, 64, 96, 127})
        {
            prime(r);
            auto audio = render(r, rate * 4, LiftInputs::score(v, false, false, false));
            const double ms = minus12ms(audio);
            if (!v)
                baseline = ms;
            std::cout << (surge ? "Surge XT" : "Vector Poly") << "," << depth << "," << v << ","
                      << std::exp2(depth * v / 127.f) << "," << ms << "," << ms / baseline << "\n";
        }
    }
    musicalRelease(r, dir, surge ? "Surge release" : "Vector release");
}
void checkLift(Rig &r, const File &dir, const String &mode)
{
    if (mode == "lift-surge" || mode == "lift-shape")
    {
        shapeComparison(r, dir, mode == "lift-surge");
        return;
    }
    auto &p = r.p();
    liftPatch(p);
    if (mode == "lift-sostenuto")
    {
        physical(p, "Key lift to amplitude release", 2.f);
        auto plain = liftPrint(r, 107), held = liftPrint(r, 107, false, true);
        auto d = difference(held, plain);
        check(d.worst < 1.e-6, "Sostenuto lost the release velocity or released the prior note prematurely");
        auto both = liftPrint(r, 107, false, true, true);
        // The second note starts after CC66 went down: its real release should sound before pedal-up.
        MidiBuffer plainScore = LiftInputs::score(107, false, false, false);
        plainScore.addEvent(MidiMessage::noteOn(3, 76, uint8(86)), 4400);
        plainScore.addEvent(MidiMessage::noteOff(3, 76, uint8(66)), 9600);
        prime(r);
        auto expected = render(r, LiftInputs::frames, plainScore);
        auto exclusion = difference(both, expected);
        check(exclusion.worst < 1.e-6, "Sostenuto captured a note struck after the pedal");
        std::cout << "singleSostenutoMaxFS=" << d.worst << " eligibleAndLaterMaxFS=" << exclusion.worst
                  << "\n";
        for (int manager : {1, 16})
        {
            int member = manager == 1 ? 2 : 15, other = manager == 1 ? 3 : 14;
            auto score = [&](bool usePedal)
            {
                MidiBuffer m;
                m.addEvent(MidiMessage::controllerEvent(manager, 101, 0), 0);
                m.addEvent(MidiMessage::controllerEvent(manager, 100, 6), 128);
                m.addEvent(MidiMessage::controllerEvent(manager, 6, 3), 256);
                m.addEvent(MidiMessage::controllerEvent(manager, 101, 127), 384);
                m.addEvent(MidiMessage::controllerEvent(manager, 100, 127), 512);
                m.addEvent(MidiMessage::noteOn(member, 69, uint8(101)), 768);
                if (usePedal)
                    m.addEvent(MidiMessage::controllerEvent(manager, 66, 127), 3400);
                m.addEvent(MidiMessage::noteOn(other, 76, uint8(86)), 4400);
                m.addEvent(MidiMessage::noteOff(other, 76, uint8(66)), 9600);
                m.addEvent(MidiMessage::noteOff(member, 69, uint8(107)), usePedal ? 8000 : 14400);
                if (usePedal)
                    m.addEvent(MidiMessage::controllerEvent(manager, 66, 0), 14400);
                return m;
            };
            prime(r);
            auto heldMember = render(r, LiftInputs::frames, score(true));
            prime(r);
            auto expectedMember = render(r, LiftInputs::frames, score(false));
            auto e = difference(heldMember, expectedMember);
            check(e.worst < 1.e-6, "Manager sostenuto channel "+String(manager)+" output differs "+String(e.worst,12));
            std::cout << "managerChannel=" << manager << " memberChannel=" << member
                      << " laterMember=" << other << " maxFS=" << e.worst << "\n";
        }
        return;
    }
    auto base = liftPrint(r, 0);
    const auto initial = LiftInputs::rateConstant(base);
    std::cout << "program,mode,depthOct,velocity,expectedScale,measuredScale,beforeOffMaxFS\n";
    for (auto voiceMode : {"Poly", "Mono", "Legato"})
    {
        choice(p, "Playing mode", voiceMode);
        for (float depth : {-2.f, 0.f, 2.f})
        {
            physical(p, "Key lift to amplitude release", depth);
            auto zero = liftPrint(r, 0);
            double neutral = LiftInputs::rateConstant(zero);
            for (int velocity : {0, 32, 64, 96, 127})
            {
                auto audio = liftPrint(r, velocity);
                double measured = neutral / LiftInputs::rateConstant(audio),
                       target = std::exp2(depth * float(velocity) / 127.f);
                double before = 0;
                for (int i = 0; i < 2 * LiftInputs::release; i++)
                    before = std::max(before, std::abs(double(audio[size_t(i)] - zero[size_t(i)])));
                std::cout << "calibration," << voiceMode << "," << depth << "," << velocity << "," << target
                          << "," << measured << "," << before << "\n";
                check(before < 1.e-7 && std::abs(measured / target - 1.) < .045,
                      "Release law or held-note isolation");
                if (depth == 0.f)
                    check(audio == zero, "Neutral release changed with key-off velocity");
            }
        }
    }
    for (auto m : {"Mono", "Legato"})
    {
        choice(p, "Playing mode", m);
        physical(p, "Key lift to amplitude release", 2.f);
        auto two = [&](int lifted)
        {
            MidiBuffer notes;
            notes.addEvent(MidiMessage::noteOn(3, 57, uint8(96)), 16);
            notes.addEvent(MidiMessage::noteOn(3, 64, uint8(88)), 4500);
            notes.addEvent(MidiMessage::noteOff(3, 57, uint8(lifted)), 8500);
            notes.addEvent(MidiMessage::noteOff(3, 64, uint8(91)), 14400);
            prime(r);
            return render(r, LiftInputs::frames, notes);
        };
        auto first = two(0), second = two(127);
        auto d = difference(first, second);
        check(d.worst < 1.e-6, "Lifting a non-priority held key changed the continuing mono voice.");
        std::cout << "# " << m << " nonpriorityLiftMaxFS=" << d.worst << "\n";
    }
    choice(p, "Playing mode", "Poly");
    physical(p, "Key lift to amplitude release", 2.f);
    auto fast = liftPrint(r, 0), slow = liftPrint(r, 127), pedal = liftPrint(r, 127, true);
    check(slow == pedal, "Sustain must preserve actual release velocity");
    auto combinedSoft = liftPrint(r, 0, false, false, true),
         combinedFirm = liftPrint(r, 127, false, false, true);
    double collateral = 0.;
    for (size_t i = 0; i < fast.size(); ++i)
        collateral = std::max(
            collateral, std::abs(double(combinedFirm[i]) - combinedSoft[i] - double(slow[i]) + fast[i]));
    check(collateral < 2.e-6, "Release articulation changed another channel's note");
    liftPatch(p, true);
    physical(p, "Key lift to filter release", 2.f);
    auto dark = liftPrint(r, 0), bright = liftPrint(r, 127);
    auto fd = difference(bright, dark);
    check(fd.worst > .001, "Independent filter release has no audible effect");
    double leak = 0;
    for (int i = 0; i < 2 * LiftInputs::release; ++i)
        leak = std::max(leak, std::abs(double(bright[size_t(i)] - dark[size_t(i)])));
    check(leak == 0, "Velocity affected the filter before release");
    auto state = dir.getChildFile("Edited release.state");
    capture(p, state);
    p.setCurrentProgram(0);
    prime(r);
    restore(p, state);
    auto recalled = liftPrint(r, 127);
    auto recall = difference(recalled, bright);
    check(recall.worst < 2.e-6, "External state recall lost the edited filter release");
    std::cout << "# baselineDecayPerSecond=" << initial << " sustainMaxFS=0 crossChannelMaxFS=" << collateral
              << " filterDifferenceMaxFS=" << fd.worst << " filterHeldMaxFS=" << leak
              << " opaqueRecallMaxFS=" << recall.worst << "\n";
    for (int i = 26; i < 28; ++i)
    {
        p.setCurrentProgram(i);
        auto lo = liftPrint(r, 0), hi = liftPrint(r, 127);
        auto d = difference(hi, lo);
        check(d.worst > .001, "Factory lift patch lacks release movement");
        auto factoryState = dir.getChildFile("Touch-" + String(i) + ".state");
        capture(p, factoryState);
        p.setCurrentProgram(0);
        prime(r);
        restore(p, factoryState);
        auto recalledPatch = liftPrint(r, 127);
        check(difference(recalledPatch, hi).worst < 2.e-6, "Factory lift opaque recall changed its tail");
        std::cout << "# " << p.getProgramName(i) << " releaseDifferenceDb=" << d.relative << "\n";
    }
}
