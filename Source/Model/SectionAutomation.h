#pragma once
#include "Session.h"

namespace studio::sectionAutomation
{
struct Span
{
    double sourceStart = 0, sourceEnd = 0, destinationStart = 0;
};
// Spans are chronological on the destination, contiguous from zero and half-open in quarter notes.
juce::Result splice(const Session &source, const std::vector<Span> &spans, Session &edited);

struct Fragment
{
    juce::Range<double> relativeBeats;
    std::vector<Point> points;
};

// Clipboard ranges are half-open, ordered, and disjoint. Fragments have
// beats relative to a shared clip-selection anchor.
juce::Result captureFragments(const std::vector<Point> &, float initial, Interpolation firstShape, float limit,
                              const std::vector<juce::Range<double>> &, double anchor, std::vector<Fragment> &);
juce::Result overlayFragments(const std::vector<Point> &, float initial, Interpolation firstShape, float limit,
                              const std::vector<Fragment> &, double destination, std::vector<Point> &);
// Fits a copied phrase to an exact range. The returned fragments are relative to beat zero.
juce::Result fitFragments(const std::vector<Fragment>&, double copiedLength, juce::Range<double> destination,
                          std::vector<Fragment>&);
enum class RampShape { linear, easeIn, easeOut, sCurve };
Point rampStart(Point, RampShape) noexcept;
juce::Result writeRamp(std::vector<Point>&, float initial, Interpolation firstShape, float limit,
                       Point first, Point last, RampShape);
juce::Result moveFragments(const std::vector<Point>&, float initial, Interpolation firstShape, float limit,
                           const std::vector<Fragment>&, double source, double destination, bool discrete,
                           std::vector<Point>&);
enum class TrimUnit { decibels, normalized };
juce::Result trimRange(std::vector<Point>&, float initial, Interpolation firstShape, float limit,
                       juce::Range<double>, TrimUnit, double amount);
juce::Result writeSendWindows(std::vector<Point> &, float initial, std::vector<juce::Range<double>>, float gain);
juce::Result writeSendBalanceWindows(std::vector<Point>&, float initial, std::vector<juce::Range<double>>,
                                     float first);
juce::Result mirrorPan(Track &, juce::Range<double>);
bool validIncoming(const Session &) noexcept;
bool usesIncoming(const Session &) noexcept;
bool validPanAutomation(const Session &) noexcept;
bool validSendBalance(const Session&) noexcept;
} // namespace studio::sectionAutomation
