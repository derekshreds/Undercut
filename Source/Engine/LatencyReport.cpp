#include "LatencyReport.h"
#include "../Model/PublishFile.h"

namespace studio
{
juce::var LatencyReport::toJson(const Session &s) const
{
    using namespace juce;
    DynamicObject::Ptr root = new DynamicObject;
    root->setProperty("schema", 1);
    root->setProperty("sampleRate", rate);
    root->setProperty("blockFrames", block);
    root->setProperty("mixLatencySamples", total);
    root->setProperty("mixLatencyMs", total * 1000. / rate);
    const auto nameFor = [&](const String &id) -> String {
        if (id.isEmpty())
            return "Master";
        for (const auto &t : s.tracks)
            if (t.id == id)
                return t.name;
        return id;
    };
    Array<var> rows;
    for (const auto &ch : channels)
    {
        DynamicObject::Ptr row = new DynamicObject;
        row->setProperty("id", ch.id);
        row->setProperty("name", nameFor(ch.id));
        row->setProperty("master", ch.id.isEmpty());
        if (ch.id.isNotEmpty())
            row->setProperty("outputName", nameFor(ch.outputId));
        row->setProperty("inputSamples", ch.input);
        row->setProperty("preFaderSamples", ch.preFader);
        row->setProperty("outputSamples", ch.output);
        row->setProperty("outputWaitSamples", ch.outputWait);
        Array<var> devices, sends;
        for (const auto &fx : ch.devices)
        {
            DynamicObject::Ptr d = new DynamicObject;
            d->setProperty("id", fx.instanceId);
            d->setProperty("name", fx.name);
            d->setProperty("stage", fx.slot == -1         ? "Instrument"
                                    : isPostSlot(fx.slot) ? "Post FX"
                                                          : "Insert");
            d->setProperty("slot", fx.slot);
            d->setProperty("bypassed", fx.bypass);
            d->setProperty("inputSamples", fx.incoming);
            d->setProperty("processorSamples", fx.processing);
            d->setProperty("mainAlignmentSamples", fx.inputWait);
            if (fx.keyId.isNotEmpty())
            {
                d->setProperty("keyId", fx.keyId);
                d->setProperty("keyName", nameFor(fx.keyId));
                d->setProperty("keyAlignmentSamples", fx.keyWait);
            }
            devices.add(var(d.get()));
        }
        for (const auto &send : ch.sends)
        {
            DynamicObject::Ptr d = new DynamicObject;
            d->setProperty("target", nameFor(send.targetId));
            d->setProperty("targetId", send.targetId);
            d->setProperty("preFaderWaitSamples", send.preWait);
            d->setProperty("postFaderWaitSamples", send.postWait);
            sends.add(var(d.get()));
        }
        row->setProperty("devices", var(devices));
        row->setProperty("sends", var(sends));
        rows.add(var(row.get()));
    }
    root->setProperty("channels", var(rows));
    return var(root.get());
}
juce::Result LatencyReport::write(const Session &s, const juce::File &file) const
{
    if (file == juce::File{} || file.exists() || !file.hasFileExtension("json"))
        return juce::Result::fail("Choose a new JSON report path.");
    if (auto made = file.getParentDirectory().createDirectory(); made.failed())
        return made;
    studio::StagingFile tmp(file);
    if (!tmp.getFile().replaceWithText(juce::JSON::toString(toJson(s))) ||
        !publishNewFile(tmp.getFile(), file))
        return juce::Result::fail("Could not publish the delay report.");
    return juce::Result::ok();
}

} // namespace studio
