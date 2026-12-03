#pragma once

#include "RenderAnalysis.h"
#include <unordered_map>

namespace studio::masterDelivery
{
struct Settings
{
    double targetLufs = -14., ceilingDbtp = -1.;
    int bits = 24;
    bool dither = true;
    double maxPeakReductionDb = 0.;
};

struct Receipt
{
    Settings settings;
    float inputLufs = LoudnessMeter::unavailable, inputDbtp = LoudnessMeter::unavailable;
    double gainDb = 0.;
    bool peakConstrained = false;
    RenderReport output;
    float verifiedOutputDbtp = LoudnessMeter::unavailable;
    float peakReductionDb = 0.f;
    juce::String summary() const;
};

struct Variant
{
    juce::String name;
    Settings settings;
};
struct BatchReceipt
{
    std::vector<Receipt> outputs;
    juce::String summary() const;
};

class AuditionSource final
{
public:
    explicit AuditionSource(std::unordered_map<juce::String, juce::String> cues);
    ~AuditionSource();
    AuditionSource(const AuditionSource&) = delete;
    AuditionSource& operator=(const AuditionSource&) = delete;

    juce::Result begin();
    juce::Result seal();
    juce::File audio() const;

private:
    friend class Audition;
    bool unchanged() const;
    juce::File directory;
    const std::unordered_map<juce::String, juce::String> metadata;
    juce::String fingerprint;
};

class Audition final
{
public:
    explicit Audition(std::shared_ptr<AuditionSource>);
    ~Audition();
    Audition(const Audition&) = delete;
    Audition& operator=(const Audition&) = delete;

    juce::Result encode(const Settings&, const AnalysisCancel& = {});
    juce::Result stageVerifiedCopy(const juce::File &newStagingFile) const;
    const juce::File& audio() const { return wav; }
    const Receipt& measurements() const { return receipt; }

private:
    std::shared_ptr<AuditionSource> source;
    juce::File wav;
    Receipt receipt;
    juce::String fingerprint;
};

juce::Result readSettings(const juce::String& target, const juce::String& ceiling, int bits,
                          bool dither, Settings&, const juce::String& maxPeakReduction = "0");
juce::Result write(const juce::File& floatMaster, const juce::File& destination, const Settings&,
                   const std::unordered_map<juce::String,juce::String>& metadata, Receipt&,
                   const AnalysisCancel& = {});
juce::Result validateVariants(const std::vector<Variant> &);
juce::Result readVariants(const juce::File &, std::vector<Variant> &);
juce::Result writeVariants(const juce::File& floatMaster, const juce::File& destination,
                           const std::vector<Variant> &, const std::unordered_map<juce::String,juce::String>& metadata,
                           BatchReceipt&, const AnalysisCancel& = {});
}
