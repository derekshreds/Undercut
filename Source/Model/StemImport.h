#pragma once

#include "ProjectMedia.h"
#include "ProjectRecovery.h"

namespace studio::stemImport
{
struct Print;
struct ExternalReview
{
    std::vector<projectRecovery::FileState> files;
    double sampleRate = 0.;
    juce::int64 frames = 0;
};

juce::Result inspectExternal(const juce::Array<juce::File>&, ExternalReview&,
                             const projectMedia::Cancel& = {});

struct Prepared
{
    Prepared() = default;
    ~Prepared();
    Prepared(const Prepared&) = delete;
    Prepared& operator=(const Prepared&) = delete;

    Session arrangement;
    int firstTrack = -1, stemCount = 0, referenceTrack = -1;
    bool masterInputs = false;

    juce::Result publish();
    void keep() { staging = juce::File{}; }

private:
    friend juce::Result prepare(Session, const juce::File&, double, Prepared&,
                                const projectMedia::Cancel&, const projectMedia::Progress&);
    friend juce::Result prepareExternal(Session, const ExternalReview&, int, const juce::String&, double, Prepared&,
                                        const projectMedia::Cancel&, const projectMedia::Progress&);
    juce::Result collect(Session, const std::vector<Print>&, int stems, const projectRecovery::FileState* map,
                         const juce::String& groupName, bool audible, double beat, double sourceSeconds,
                         const projectMedia::Cancel&, const projectMedia::Progress&);
    juce::File staging, destination;
};

juce::Result prepare(Session, const juce::File& manifest, double beat, Prepared&,
                     const projectMedia::Cancel& = {}, const projectMedia::Progress& = {});
juce::Result prepareExternal(Session, const ExternalReview&, int reference, const juce::String& groupName, double beat,
                             Prepared&, const projectMedia::Cancel& = {}, const projectMedia::Progress& = {});
} // namespace studio::stemImport
