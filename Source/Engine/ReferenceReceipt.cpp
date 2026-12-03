#include "ReferenceAudition.h"
#include "../Model/PublishFile.h"
#include <cmath>

namespace studio::reference
{
namespace
{
using namespace juce;
var object(std::initializer_list<std::pair<Identifier, var>> fields)
{
    auto *result = new DynamicObject();
    for (const auto &field : fields)
        result->setProperty(field.first, field.second);
    return result;
}
} // namespace

juce::Result saveTrialReceipt(const juce::File &file, const Pair &pair, const Trial &trial,
                              const TrialDecision &choice)
{
    using namespace juce;
    if (!trial.blind || !trial.revealed || !isPositiveAndBelow(trial.preference, 2) ||
        !(choice.listenedSeconds[0] > 0) || !(choice.listenedSeconds[1] > 0) ||
        !std::isfinite(choice.listenedSeconds[0]) || !std::isfinite(choice.listenedSeconds[1]))
        return Result::fail(
            "Audition both blind slots, record a preference and reveal the sources before saving.");
    if (file == File() || file.exists())
        return Result::fail("Choose a new receipt filename. Existing files are preserved.");
    if (choice.chosenAt.toMilliseconds() <= 0 || !std::isfinite(choice.monitorDb) ||
        !std::isfinite(choice.conversionHeadroomDb) || !std::isfinite(choice.section.start) ||
        !std::isfinite(choice.section.end) || !std::isfinite(choice.section.cursor) ||
        !std::isfinite(pair.matchedLufs) || !std::isfinite(choice.outputRate) || choice.outputRate <= 0 ||
        choice.section.start < 0 || choice.section.end > pair.seconds ||
        choice.section.end <= choice.section.start)
        return Result::fail("The comparison measurements or audition interval are unavailable.");
    if (auto result = file.getParentDirectory().createDirectory(); result.failed())
        return result;
    auto name = [](int source) { return source == 0 ? "A" : "B"; };
    Array<var> sources;
    for (int i = 0; i < 2; ++i)
    {
        const auto &s = pair.sources[size_t(i)];
        sources.add(object({{"id", name(i)},
                            {"file", s.file.getFullPathName()},
                            {"fileBytes", s.bytes},
                            {"modifiedUnixMs", s.modified},
                            {"sourceFrames", s.samples},
                            {"sourceSampleRate", s.sampleRate},
                            {"sourceChannels", s.channels},
                            {"decodedStartOffsetSeconds", 0.0},
                            {"integratedLUFS", s.integrated},
                            {"samplePeakDBFS", Decibels::gainToDecibels(s.samplePeak)},
                            {"truePeakDBTP", Decibels::gainToDecibels(s.truePeak)},
                            {"matchTrimDB", Decibels::gainToDecibels(s.gain)},
                            {"presentedSeconds", choice.listenedSeconds[size_t(i)]}}));
    }
    auto report =
        object({{"format", "Undercut blind reference trial"},
                {"version", 1},
                {"matchingMethod", "undercut-stereo-shared-lufs-tp8/v1"},
                {"chosenAt", choice.chosenAt.toISO8601(true)},
                {"savedAt", Time::getCurrentTime().toISO8601(true)},
                {"sources", var(sources)},
                {"mapping", object({{"X", name(trial.sourceFor(0))}, {"Y", name(trial.sourceFor(1))}})},
                {"preference", object({{"slot", trial.preference == 0 ? "X" : "Y"},
                                       {"source", name(trial.sourceFor(trial.preference))}})},
                {"measurement", object({{"sharedStartSeconds", 0.0},
                                        {"sharedEndSeconds", pair.seconds},
                                        {"matchedLUFS", pair.matchedLufs},
                                        {"commonHeadroomDB", pair.commonHeadroomDb},
                                        {"truePeakCeilingDBTP", -6.0},
                                        {"truePeakOversampling", 8}})},
                {"auditionAtChoice", object({{"sectionStartSeconds", choice.section.start},
                                             {"sectionEndSeconds", choice.section.end},
                                             {"positionSeconds", choice.section.cursor},
                                             {"loop", choice.section.loop},
                                             {"monitorTrimDB", choice.monitorDb},
                                             {"speakerMode", choice.speakerMode},
                                             {"speakerDim", choice.speakerDim},
                                             {"speakerBand", choice.speakerBand},
                                             {"conversionHeadroomDB", choice.conversionHeadroomDb},
                                             {"deviceSampleRate", choice.outputRate},
                                             {"switchFadeMilliseconds", 12}})}});
    TemporaryFile pending(file);
    auto stream = pending.getFile().createOutputStream();
    if (!stream || !stream->setPosition(0) || stream->truncate().failed() ||
        !stream->writeText(JSON::toString(report), false, false, "\n"))
        return Result::fail("Could not write the trial receipt.");
    stream->flush();
    const auto status = stream->getStatus();
    stream.reset();
    if (status.failed())
        return status;
    return publishNewFile(pending.getFile(), file)
               ? Result::ok()
               : Result::fail("Could not publish the trial receipt at a new filename.");
}
} // namespace studio::reference
