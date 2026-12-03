#include "VectorSynth.h"
#include "VectorStack.h"
#include "VectorSaw.h"
#include "VectorSync.h"
#include "VectorDrift.h"
#include "ClubPatches.h"
#include "VectorMorph.h"
#include "VectorClock.h"
#include "VectorModulation.h"
#include "DiscreteSwitch.h"
#include "OscillatorTables.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <tuple>

namespace studio
{
namespace
{
using namespace juce;
constexpr int filterKeyReference = 60; // C4 in MIDI note numbering
constexpr float legacyFilterEnvelopeVelocity = 45.f;
constexpr int legacyVstPrograms = 41, sawCurrentProgram = legacyVstPrograms, lowRippleProgram = sawCurrentProgram + 1;
enum Param
{
    aShape,
    aTune,
    aLevel,
    aUnison,
    aDetune,
    aWidth,
    bShape,
    bTune,
    bLevel,
    bUnison,
    bDetune,
    bWidth,
    mode,
    cutoff,
    resonance,
    envAmount,
    ampA,
    ampD,
    ampS,
    ampR,
    filterA,
    filterD,
    filterS,
    filterR,
    lfoRate,
    lfoPitch,
    lfoFilter,
    delayTime,
    delayFeedback,
    delayMix,
    output,
    voiceMode,
    notePriority,
    glideTime,
    glideMode,
    arpMode,
    arpRate,
    arpOctaves,
    arpGate,
    arpLatch,
    arpSwing,
    wheelPitch,
    wheelFilter,
    gainLayerA,
    gainLayerB,
    aExtra,
    bExtra,
    cShape,
    cTune,
    cLevel,
    cUnison,
    cDetune,
    cWidth,
    dShape,
    dTune,
    dLevel,
    dUnison,
    dDetune,
    dWidth,
    layerBMode,
    layerBCutoff,
    layerBResonance,
    layerBAmount,
    layerBAmpA,
    layerBAmpD,
    layerBAmpS,
    layerBAmpR,
    layerBFilterA,
    layerBFilterD,
    layerBFilterS,
    layerBFilterR,
    bypassFilterA,
    bypassFilterB,
    bandwidth,
    voiceLfoRate,
    voiceLfoWave,
    firstRoute,
    globalSync = firstRoute + 3 * vectorMod::slots,
    perNoteSync,
    morphX, morphY, morphMix,
    liftAmp, liftFilter,
    voiceModel, stackMix, stackDetune, stackWidth, stackPhase, stackSub, stackPM, stackRatio, stackDrive,
    aPulseWidth, aPwmDepth, bPulseWidth, bPwmDepth, cPulseWidth, cPwmDepth, dPulseWidth, dPwmDepth,
    rippleSaw, rippleWheelDepth,
    stackWingIntervals, stackHarmonyMix,
    oscBSyncMix, oscBSyncPitch,
    stackHarmonySource, stackHarmonyDepth,
    arpStepPattern, firstArpStep,
    firstMacro = firstArpStep + 3 * VectorSynth::arpPatternSteps,
    firstMacroRoute = firstMacro + vectorMod::macros,
    layerANoise = firstMacroRoute + vectorMod::slots,
    layerBNoise, layerANoiseColour, layerBNoiseColour,
    voicePhase, voiceAnchor,
    firstMacroCurve,
    filterSlopeA = firstMacroCurve + vectorMod::macros,
    filterSlopeB,
    filterKeyTrackA,
    filterKeyTrackB,
    pitchDriftA,
    pitchDriftB,
    phaseScatterA,
    phaseScatterB,
    filterDriveA,
    filterDriveB,
    filterEnvVelocityA,
    filterEnvVelocityB,
    stackDetuneCurve,
    filterPoleMorphA,
    filterPoleMorphB,
    stereoKeyTrack,
    stereoKeyPivot,
    firstOscillatorRoute,
    aSawBlend = firstOscillatorRoute + vectorMod::slots,
    bSawBlend, cSawBlend, dSawBlend,
    glideCurve,
    legatoRetrigger,
    velocityDriveA,
    velocityDriveB,
    velocityDriveThreshold,
    velocityDriveDecay,
    deadNoteMode,
    deadNoteKey,
    deadNoteDecay,
    deadNoteColor,
    deadNoteLevel,
    lfoContour,
    voiceLfoFadeIn,
    firstRouteShape,
    filterDecayVelocityA = firstRouteShape + vectorMod::slots,
    filterDecayVelocityB,
    sawSpacingA,
    sawContourA,
    sawSpacingB,
    sawContourB,
    stackSubDirect,
    stackSubOctave,
    stackToneLowCut,
    stackSubFadeIn,
    stackSubStartPhase,
    stackWingFadeIn,
    velocityCutoffA,
    classicBassAnchor,
    numParams
};
enum ArpStepField { stepAccent, stepGate, stepRest };
struct Parameter
{
    const char *id, *name, *unit;
    float low, high, initial, step, centre;
};
constexpr Parameter parameters[numParams]{
    {"oscAShape", "Osc A wave", "", 0, 3, 0, 1, 0},
    {"oscATune", "Osc A tune", "st", -24, 24, 0, 1, 0},
    {"oscALevel", "Osc A level", "%", 0, 100, 74, .1f, 0},
    {"oscAUnison", "Osc A voices", "", 1, 4, 3, 1, 0},
    {"oscADetune", "Osc A detune", "ct", 0, 40, 13, .1f, 0},
    {"oscAWidth", "Osc A width", "%", 0, 100, 78, .1f, 0},
    {"oscBShape", "Osc B wave", "", 0, 3, 2, 1, 0},
    {"oscBTune", "Osc B tune", "st", -24, 24, 12, 1, 0},
    {"oscBLevel", "Osc B level", "%", 0, 100, 40, .1f, 0},
    {"oscBUnison", "Osc B voices", "", 1, 4, 2, 1, 0},
    {"oscBDetune", "Osc B detune", "ct", 0, 40, 7, .1f, 0},
    {"oscBWidth", "Osc B width", "%", 0, 100, 63, .1f, 0},
    {"filterMode", "Filter mode", "", 0, 2, 0, 1, 0},
    {"cutoff", "Filter cutoff", "Hz", 30, 20000, 2650, .1f, 1400},
    {"resonance", "Filter resonance", "%", 0, 100, 23, .1f, 0},
    {"envAmount", "Filter envelope amount", "st", -72, 72, 19, .1f, 0},
    {"ampAttack", "Amplitude attack", "ms", 1, 5000, 14, .1f, 140},
    {"ampDecay", "Amplitude decay", "ms", 2, 6000, 400, .1f, 240},
    {"ampSustain", "Amplitude sustain", "%", 0, 100, 66, .1f, 0},
    {"ampRelease", "Amplitude release", "ms", 3, 9000, 610, .1f, 400},
    {"filterAttack", "Filter attack", "ms", 1, 5000, 8, .1f, 140},
    {"filterDecay", "Filter decay", "ms", 2, 6000, 360, .1f, 240},
    {"filterSustain", "Filter sustain", "%", 0, 100, 35, .1f, 0},
    {"filterRelease", "Filter release", "ms", 3, 9000, 620, .1f, 400},
    {"lfoRate", "LFO rate", "Hz", .05f, 18, .35f, .01f, 1.5f},
    {"lfoPitch", "LFO pitch depth", "ct", 0, 100, 2.4f, .1f, 0},
    {"lfoFilter", "LFO filter depth", "st", 0, 36, 2.3f, .1f, 0},
    {"delayTime", "Delay time", "ms", 15, 1000, 278, .1f, 300},
    {"delayFeedback", "Delay feedback", "%", 0, 78, 30, .1f, 0},
    {"delayMix", "Delay mix", "%", 0, 65, 17, .1f, 0},
    {"output", "Output gain", "dB", -48, 0, -7, .1f, 0},
    {"voiceMode", "Playing mode", "", 0, 2, 0, 1, 0},
    {"notePriority", "Mono note priority", "", 0, 2, 0, 1, 0},
    {"glideTime", "Pitch glide", "ms", 0, 1500, 0, .1f, 140},
    {"glideMode", "Glide trigger", "", 0, 1, 0, 1, 0},
    {"arpMode", "Arpeggiator order", "", 0, 5, 0, 1, 0},
    {"arpRate", "Arpeggiator division", "", 0, 6, 3, 1, 0},
    {"arpOctaves", "Arpeggiator octave span", "", 1, 4, 1, 1, 0},
    {"arpGate", "Arpeggiator gate", "%", 5, 100, 72, .1f, 0},
    {"arpLatch", "Arpeggiator latch", "", 0, 1, 0, 1, 0},
    {"arpSwing", "Arpeggiator swing", "%", 50, 75, 50, .1f, 0},
    {"wheelPitch", "Wheel vibrato depth", "ct", 0, 120, 35, .1f, 0},
    {"wheelFilter", "Wheel filter depth", "st", -36, 36, 5, .1f, 0},
    {"layerALevel", "Layer A level", "%", 0, 100, 100, .1f, 0},
    {"layerBLevel", "Layer B level", "%", 0, 100, 0, .1f, 0},
    {"oscAExtra", "Osc A additional unison voices", "", 0, 4, 0, 1, 0},
    {"oscBExtra", "Osc B additional unison voices", "", 0, 4, 0, 1, 0},
    {"oscCShape", "Osc C wave", "", 0, 3, 0, 1, 0},
    {"oscCTune", "Osc C tune", "st", -24, 24, 0, 1, 0},
    {"oscCLevel", "Osc C level", "%", 0, 100, 65, .1f, 0},
    {"oscCUnison", "Osc C voices", "", 1, 8, 3, 1, 0},
    {"oscCDetune", "Osc C detune", "ct", 0, 40, 15, .1f, 0},
    {"oscCWidth", "Osc C width", "%", 0, 100, 88, .1f, 0},
    {"oscDShape", "Osc D wave", "", 0, 3, 3, 1, 0},
    {"oscDTune", "Osc D tune", "st", -24, 24, 12, 1, 0},
    {"oscDLevel", "Osc D level", "%", 0, 100, 39, .1f, 0},
    {"oscDUnison", "Osc D voices", "", 1, 8, 2, 1, 0},
    {"oscDDetune", "Osc D detune", "ct", 0, 40, 7, .1f, 0},
    {"oscDWidth", "Osc D width", "%", 0, 100, 75, .1f, 0},
    {"layerBFilterMode", "Layer B filter mode", "", 0, 2, 0, 1, 0},
    {"layerBCutoff", "Layer B cutoff", "Hz", 30, 20000, 2850, .1f, 1400},
    {"layerBResonance", "Layer B resonance", "%", 0, 100, 18, .1f, 0},
    {"layerBEnvAmount", "Layer B envelope amount", "st", -72, 72, 13, .1f, 0},
    {"layerBAmpAttack", "Layer B amplitude attack", "ms", 1, 5000, 75, .1f, 140},
    {"layerBAmpDecay", "Layer B amplitude decay", "ms", 2, 6000, 430, .1f, 240},
    {"layerBAmpSustain", "Layer B amplitude sustain", "%", 0, 100, 65, .1f, 0},
    {"layerBAmpRelease", "Layer B amplitude release", "ms", 3, 9000, 700, .1f, 400},
    {"layerBFilterAttack", "Layer B filter attack", "ms", 1, 5000, 85, .1f, 140},
    {"layerBFilterDecay", "Layer B filter decay", "ms", 2, 6000, 490, .1f, 240},
    {"layerBFilterSustain", "Layer B filter sustain", "%", 0, 100, 42, .1f, 0},
    {"layerBFilterRelease", "Layer B filter release", "ms", 3, 9000, 680, .1f, 400},
    {"layerAFilterBypass", "Layer A filter bypass", "", 0, 1, 0, 1, 0},
    {"layerBFilterBypass", "Layer B filter bypass", "", 0, 1, 0, 1, 0},
    {"oscillatorBandwidth", "Oscillator bandwidth", "", 0, 1, 0, 1, 0},
    {"voiceLfoRate", "Voice LFO 2 rate", "Hz", .05f, 30, 2, .01f, 2},
    {"voiceLfoWave", "Voice LFO 2 wave", "", 0, 3, 0, 1, 0},
    {"route1Source", "Route 1 source", "", 0, vectorMod::sourceCount - 1, 0, 1, 0},
    {"route1Target", "Route 1 destination", "", 0, 2 * vectorMod::targetCount - 1, 0, 1, 0},
    {"route1Depth", "Route 1 depth", "%", -100, 100, 0, .1f, 0},
    {"route2Source", "Route 2 source", "", 0, vectorMod::sourceCount - 1, 0, 1, 0},
    {"route2Target", "Route 2 destination", "", 0, 2 * vectorMod::targetCount - 1, 0, 1, 0},
    {"route2Depth", "Route 2 depth", "%", -100, 100, 0, .1f, 0},
    {"route3Source", "Route 3 source", "", 0, vectorMod::sourceCount - 1, 0, 1, 0},
    {"route3Target", "Route 3 destination", "", 0, 2 * vectorMod::targetCount - 1, 0, 1, 0},
    {"route3Depth", "Route 3 depth", "%", -100, 100, 0, .1f, 0},
    {"route4Source", "Route 4 source", "", 0, vectorMod::sourceCount - 1, 0, 1, 0},
    {"route4Target", "Route 4 destination", "", 0, 2 * vectorMod::targetCount - 1, 0, 1, 0},
    {"route4Depth", "Route 4 depth", "%", -100, 100, 0, .1f, 0},
    {"route5Source", "Route 5 source", "", 0, vectorMod::sourceCount - 1, 0, 1, 0},
    {"route5Target", "Route 5 destination", "", 0, 2 * vectorMod::targetCount - 1, 0, 1, 0},
    {"route5Depth", "Route 5 depth", "%", -100, 100, 0, .1f, 0},
    {"route6Source", "Route 6 source", "", 0, vectorMod::sourceCount - 1, 0, 1, 0},
    {"route6Target", "Route 6 destination", "", 0, 2 * vectorMod::targetCount - 1, 0, 1, 0},
    {"route6Depth", "Route 6 depth", "%", -100, 100, 0, .1f, 0},
    {"route7Source", "Route 7 source", "", 0, vectorMod::sourceCount - 1, 0, 1, 0},
    {"route7Target", "Route 7 destination", "", 0, 2 * vectorMod::targetCount - 1, 0, 1, 0},
    {"route7Depth", "Route 7 depth", "%", -100, 100, 0, .1f, 0},
    {"route8Source", "Route 8 source", "", 0, vectorMod::sourceCount - 1, 0, 1, 0},
    {"route8Target", "Route 8 destination", "", 0, 2 * vectorMod::targetCount - 1, 0, 1, 0},
    {"route8Depth", "Route 8 depth", "%", -100, 100, 0, .1f, 0},
    {"lfoSync", "LFO 1 clock division", "", 0, 11, 0, 1, 0},
    {"voiceLfoSync", "Voice LFO 2 clock division", "", 0, 11, 0, 1, 0},
    {"morphX", "Timbre morph X", "%", 0, 100, 0, .01f, 0},
    {"morphY", "Timbre morph Y", "%", 0, 100, 0, .01f, 0},
    {"morphMix", "Timbre morph amount", "%", 0, 100, 0, .01f, 0},
    {"liftAmp","Key lift to amplitude release","oct",-3,3,0,.01f,0},
    {"liftFilter","Key lift to filter release","oct",-3,3,0,.01f,0},
    {"voiceModel","Voice model","",0,1,0,1,0},
    {"stackMix","Stack mix","%",0,100,85,.1f,0},
    {"stackDetune","Stack detune","ct",0,70,23,.1f,0},
    {"stackWidth","Stack width","%",0,100,71,.1f,0},
    {"stackPhase","Stack phase","%",0,100,82,.1f,0},
    {"stackSub","Stack sub","%",0,100,15,.1f,0},
    {"stackPM","Stack PM","%",0,100,0,.1f,0},
    {"stackRatio","Stack PM ratio","",1,8,2,1,0},
    {"stackDrive","Stack drive","dB",0,24,6,.1f,0},
    {"oscAPulseWidth", "Osc A pulse width", "%", 5, 95, 50, .25f, 0},
    {"oscAPwmDepth", "Osc A PWM depth", "%", -45, 45, 0, .25f, 0},
    {"oscBPulseWidth", "Osc B pulse width", "%", 5, 95, 50, .25f, 0},
    {"oscBPwmDepth", "Osc B PWM depth", "%", -45, 45, 0, .25f, 0},
    {"oscCPulseWidth", "Osc C pulse width", "%", 5, 95, 50, .25f, 0},
    {"oscCPwmDepth", "Osc C PWM depth", "%", -45, 45, 0, .25f, 0},
    {"oscDPulseWidth", "Osc D pulse width", "%", 5, 95, 50, .25f, 0},
    {"oscDPwmDepth", "Osc D PWM depth", "%", -45, 45, 0, .25f, 0},
    {"rippleSaw", "Ripple Saw", "%", 0, 100, 0, .1f, 0},
    {"rippleWheelDepth", "Ripple Wheel Depth", "%", 0, 100, 0, .1f, 0},
    {"stackWingIntervals", "Stack Wing Intervals", "", 0, 2, 0, 1, 0},
    {"stackHarmonyMix", "Stack Harmony Mix", "%", 0, 100, 0, .1f, 0},
    {"oscBSyncMix", "Osc B Sync Mix", "%", 0, 100, 0, .1f, 0},
    {"oscBSyncPitch", "Osc B Sync Pitch", "st", 0, vectorSync::TableBank::pitchRange, 0, .1f, 0},
    {"stackHarmonySource", "Stack Harmony Source", "", 0, 5, 0, 1, 0},
    {"stackHarmonyDepth", "Stack Harmony Depth", "%", 0, 100, 0, .1f, 0},
    {"arpStepPattern", "Arp step pattern", "", 0, 1, 0, 1, 0},
    {"arpStep1Accent", "Arp step 1 Accent", "%", 25, 150, 100, 1, 0},
    {"arpStep1Gate", "Arp step 1 Gate", "%", 10, 150, 100, 1, 0},
    {"arpStep1Rest", "Arp step 1 Rest", "", 0, 1, 0, 1, 0},
    {"arpStep2Accent", "Arp step 2 Accent", "%", 25, 150, 100, 1, 0},
    {"arpStep2Gate", "Arp step 2 Gate", "%", 10, 150, 100, 1, 0},
    {"arpStep2Rest", "Arp step 2 Rest", "", 0, 1, 0, 1, 0},
    {"arpStep3Accent", "Arp step 3 Accent", "%", 25, 150, 100, 1, 0},
    {"arpStep3Gate", "Arp step 3 Gate", "%", 10, 150, 100, 1, 0},
    {"arpStep3Rest", "Arp step 3 Rest", "", 0, 1, 0, 1, 0},
    {"arpStep4Accent", "Arp step 4 Accent", "%", 25, 150, 100, 1, 0},
    {"arpStep4Gate", "Arp step 4 Gate", "%", 10, 150, 100, 1, 0},
    {"arpStep4Rest", "Arp step 4 Rest", "", 0, 1, 0, 1, 0},
    {"arpStep5Accent", "Arp step 5 Accent", "%", 25, 150, 100, 1, 0},
    {"arpStep5Gate", "Arp step 5 Gate", "%", 10, 150, 100, 1, 0},
    {"arpStep5Rest", "Arp step 5 Rest", "", 0, 1, 0, 1, 0},
    {"arpStep6Accent", "Arp step 6 Accent", "%", 25, 150, 100, 1, 0},
    {"arpStep6Gate", "Arp step 6 Gate", "%", 10, 150, 100, 1, 0},
    {"arpStep6Rest", "Arp step 6 Rest", "", 0, 1, 0, 1, 0},
    {"arpStep7Accent", "Arp step 7 Accent", "%", 25, 150, 100, 1, 0},
    {"arpStep7Gate", "Arp step 7 Gate", "%", 10, 150, 100, 1, 0},
    {"arpStep7Rest", "Arp step 7 Rest", "", 0, 1, 0, 1, 0},
    {"arpStep8Accent", "Arp step 8 Accent", "%", 25, 150, 100, 1, 0},
    {"arpStep8Gate", "Arp step 8 Gate", "%", 10, 150, 100, 1, 0},
    {"arpStep8Rest", "Arp step 8 Rest", "", 0, 1, 0, 1, 0},
    {"macro1", "Macro 1", "%", 0, 100, 0, .1f, 0},
    {"macro2", "Macro 2", "%", 0, 100, 0, .1f, 0},
    {"macro3", "Macro 3", "%", 0, 100, 0, .1f, 0},
    {"macro4", "Macro 4", "%", 0, 100, 0, .1f, 0},
    {"route1MacroSource", "Route 1 macro source", "", 0, vectorMod::macros, 0, 1, 0},
    {"route2MacroSource", "Route 2 macro source", "", 0, vectorMod::macros, 0, 1, 0},
    {"route3MacroSource", "Route 3 macro source", "", 0, vectorMod::macros, 0, 1, 0},
    {"route4MacroSource", "Route 4 macro source", "", 0, vectorMod::macros, 0, 1, 0},
    {"route5MacroSource", "Route 5 macro source", "", 0, vectorMod::macros, 0, 1, 0},
    {"route6MacroSource", "Route 6 macro source", "", 0, vectorMod::macros, 0, 1, 0},
    {"route7MacroSource", "Route 7 macro source", "", 0, vectorMod::macros, 0, 1, 0},
    {"route8MacroSource", "Route 8 macro source", "", 0, vectorMod::macros, 0, 1, 0},
    {"layerANoise", "Layer A Noise", "%", 0, 100, 0, .1f, 0},
    {"layerBNoise", "Layer B Noise", "%", 0, 100, 0, .1f, 0},
    {"layerANoiseColour", "Layer A Noise Color", "%", 0, 100, 30, .1f, 0},
    {"layerBNoiseColour", "Layer B Noise Color", "%", 0, 100, 30, .1f, 0},
    {"voiceLfoPhase", "Voice LFO 2 phase", "deg", 0, 360, 0, .1f, 0},
    {"voiceLfoAnchor", "Voice LFO 2 anchor", "", 0, 1, 0, 1, 0},
    {"macro1Curve", "Macro 1 response", "", -100, 100, 0, .25f, 0},
    {"macro2Curve", "Macro 2 response", "", -100, 100, 0, .25f, 0},
    {"macro3Curve", "Macro 3 response", "", -100, 100, 0, .25f, 0},
    {"macro4Curve", "Macro 4 response", "", -100, 100, 0, .25f, 0},
    {"layerAFilterSlope", "Layer A filter slope", "", 0, 1, 0, 1, 0},
    {"layerBFilterSlope", "Layer B filter slope", "", 0, 1, 0, 1, 0},
    {"layerAFilterKeyTrack", "Layer A filter key tracking", "%", -100, 100, 0, .25f, 0},
    {"layerBFilterKeyTrack", "Layer B filter key tracking", "%", -100, 100, 0, .25f, 0},
    {"layerAPitchDrift", "Layer A pitch drift", "ct", 0, vectorDrift::maximumCents, 0, .1f, 0},
    {"layerBPitchDrift", "Layer B pitch drift", "ct", 0, vectorDrift::maximumCents, 0, .1f, 0},
    {"layerAPhaseScatter", "Layer A phase scatter", "%", 0, 100, 0, 1, 0},
    {"layerBPhaseScatter", "Layer B phase scatter", "%", 0, 100, 0, 1, 0},
    {"layerAFilterDrive", "Layer A filter drive", "dB", 0, 18, 0, .1f, 0},
    {"layerBFilterDrive", "Layer B filter drive", "dB", 0, 18, 0, .1f, 0},
    {"layerAFilterEnvVelocity", "Layer A filter envelope velocity", "%", 0, 100, legacyFilterEnvelopeVelocity, 1, 0},
    {"layerBFilterEnvVelocity", "Layer B filter envelope velocity", "%", 0, 100, legacyFilterEnvelopeVelocity, 1, 0},
    {"stackDetuneCurve", "Stack detune curve", "%", -100, 100, 0, 1, 0},
    {"layerAFilterPoleMorph", "Layer A filter slope morph", "%", 0, 100, 0, .1f, 0},
    {"layerBFilterPoleMorph", "Layer B filter slope morph", "%", 0, 100, 0, .1f, 0},
    {"stereoKeyTrack", "Stereo key tracking", "%", 0, 100, 0, .1f, 0},
    {"stereoKeyPivot", "Width pivot", "MIDI", 24, 84, 48, 1, 0},
    {"route1TextureTarget", "Route 1 oscillator destination", "", 0, 4, 0, 1, 0},
    {"route2TextureTarget", "Route 2 oscillator destination", "", 0, 4, 0, 1, 0},
    {"route3TextureTarget", "Route 3 oscillator destination", "", 0, 4, 0, 1, 0},
    {"route4TextureTarget", "Route 4 oscillator destination", "", 0, 4, 0, 1, 0},
    {"route5TextureTarget", "Route 5 oscillator destination", "", 0, 4, 0, 1, 0},
    {"route6TextureTarget", "Route 6 oscillator destination", "", 0, 4, 0, 1, 0},
    {"route7TextureTarget", "Route 7 oscillator destination", "", 0, 4, 0, 1, 0},
    {"route8TextureTarget", "Route 8 oscillator destination", "", 0, 4, 0, 1, 0},
    {"oscASawBlend", "Osc A saw blend", "%", 0, 100, 0, .1f, 0},
    {"oscBSawBlend", "Osc B saw blend", "%", 0, 100, 0, .1f, 0},
    {"oscCSawBlend", "Osc C saw blend", "%", 0, 100, 0, .1f, 0},
    {"oscDSawBlend", "Osc D saw blend", "%", 0, 100, 0, .1f, 0},
    {"glideCurve", "Glide curve", "%", -100, 100, 0, .25f, 0},
    {"legatoRetrigger", "Legato retrigger", "", 0, 3, 0, 1, 0},
    {"layerAVelocityDrive", "Layer A velocity drive", "dB", -12, 12, 0, .1f, 0},
    {"layerBVelocityDrive", "Layer B velocity drive", "dB", -12, 12, 0, .1f, 0},
    {"velocityDriveThreshold", "Velocity drive threshold", "MIDI", 1, 120, 80, 1, 0},
    {"velocityDriveDecay", "Velocity drive decay", "ms", 20, 420, 110, 1, 110},
    {"deadNoteMode", "Dead notes", "", 0, 1, 0, 1, 0},
    {"deadNoteKey", "Dead-note key", "MIDI", 0, 127, 12, 1, 0},
    {"deadNoteDecay", "Dead-note decay", "ms", 8, 96, 32, 1, 32},
    {"deadNoteColor", "Dead-note color", "%", 0, 100, 42, .1f, 0},
    {"deadNoteLevel", "Dead-note level", "dB", -36, -3, -15, .1f, 0},
    {"lfoSkew", "LFO 1 contour", "%", -100, 100, 0, .25f, 0},
    {"voiceLfoFade", "Voice LFO 2 fade in", "ms", 0, 2000, 0, 1, 200},
    {"route1Shape", "Route 1 source shape", "", 0, 3, 0, 1, 0},
    {"route2Shape", "Route 2 source shape", "", 0, 3, 0, 1, 0},
    {"route3Shape", "Route 3 source shape", "", 0, 3, 0, 1, 0},
    {"route4Shape", "Route 4 source shape", "", 0, 3, 0, 1, 0},
    {"route5Shape", "Route 5 source shape", "", 0, 3, 0, 1, 0},
    {"route6Shape", "Route 6 source shape", "", 0, 3, 0, 1, 0},
    {"route7Shape", "Route 7 source shape", "", 0, 3, 0, 1, 0},
    {"route8Shape", "Route 8 source shape", "", 0, 3, 0, 1, 0},
    {"layerAFilterDecayVelocity", "Layer A filter decay velocity", "oct", -2, 2, 0, .01f, 0},
    {"layerBFilterDecayVelocity", "Layer B filter decay velocity", "oct", -2, 2, 0, .01f, 0},
    {"layerASawSpacing", "Layer A saw spacing", "deg", 0, vectorSaw::maxDegrees, 0, 1, 0},
    {"layerASawContour", "Layer A saw spacing envelope", "deg", -vectorSaw::maxDegrees, vectorSaw::maxDegrees, 0, 1, 0},
    {"layerBSawSpacing", "Layer B saw spacing", "deg", 0, vectorSaw::maxDegrees, 0, 1, 0},
    {"layerBSawContour", "Layer B saw spacing envelope", "deg", -vectorSaw::maxDegrees, vectorSaw::maxDegrees, 0, 1, 0},
    {"stackSubDirect", "Stack sub direct", "%", 0, 100, 0, .1f, 0},
    {"stackSubOctave", "Stack sub octave", "", 0, 1, 0, 1, 0},
    {"stackToneLowCutHz", "Stack tone low cut", "Hz", 0, 600, 0, 1, 105},
    {"stackSubFadeInMs", "Stack sub fade in", "ms", 0, 180, 0, 1, 40},
    {"stackSubStartPhase", "Stack sub start phase", "deg", 0, 359, 0, 1, 0},
    {"stackWingFadeInMs", "Wing fade in", "ms", 0, 300, 0, 1, 70},
    {"layerAAccentCutoff", "A cutoff accent", "st", 0, 24, 0, .5f, 0},
    {"classicBassAnchor", "Classic bass anchor", "%", 0, 100, 0, .1f, 0},
};
static_assert(parameters[numParams - 1].id != nullptr);
using Values = std::array<float, numParams>;
constexpr std::array<Param,vectorMorph::fields> timbreFields {
    aLevel,bLevel,cLevel,dLevel, aDetune,bDetune,cDetune,dDetune, aWidth,bWidth,cWidth,dWidth,
    gainLayerA,gainLayerB,cutoff,layerBCutoff,resonance,layerBResonance,envAmount,layerBAmount,
    ampA,ampD,ampS,ampR,layerBAmpA,layerBAmpD,layerBAmpS,layerBAmpR,
    filterA,filterR,layerBFilterA,layerBFilterR,lfoPitch,lfoFilter,delayMix,delayFeedback
};
static_assert(timbreFields.back()==delayFeedback);
constexpr std::pair<Param, Param> layerToneFields[]{
    {aShape, cShape}, {aTune, cTune}, {aLevel, cLevel}, {aUnison, cUnison}, {aDetune, cDetune}, {aWidth, cWidth},
    {bShape, dShape}, {bTune, dTune}, {bLevel, dLevel}, {bUnison, dUnison}, {bDetune, dDetune}, {bWidth, dWidth},
    {aPulseWidth, cPulseWidth}, {aPwmDepth, cPwmDepth}, {bPulseWidth, dPulseWidth}, {bPwmDepth, dPwmDepth},
    {mode, layerBMode}, {cutoff, layerBCutoff}, {resonance, layerBResonance}, {envAmount, layerBAmount},
    {bypassFilterA, bypassFilterB},
    {ampA, layerBAmpA}, {ampD, layerBAmpD}, {ampS, layerBAmpS}, {ampR, layerBAmpR},
    {filterA, layerBFilterA}, {filterD, layerBFilterD}, {filterS, layerBFilterS}, {filterR, layerBFilterR},
    {layerANoise, layerBNoise}, {layerANoiseColour, layerBNoiseColour},
    {filterSlopeA, filterSlopeB},
    {filterKeyTrackA, filterKeyTrackB},
    {pitchDriftA, pitchDriftB},
    {phaseScatterA, phaseScatterB},
    {filterDriveA, filterDriveB},
    {filterEnvVelocityA, filterEnvVelocityB},
    {filterDecayVelocityA, filterDecayVelocityB},
    {filterPoleMorphA, filterPoleMorphB},
    {aSawBlend, cSawBlend}, {bSawBlend, dSawBlend},
    {sawSpacingA, sawSpacingB}, {sawContourA, sawContourB},
};
bool logarithmicTimbre(Param p)
{
    return p==cutoff || p==layerBCutoff || p==ampA || p==ampD || p==ampR || p==layerBAmpA ||
           p==layerBAmpD || p==layerBAmpR || p==filterA || p==filterR || p==layerBFilterA || p==layerBFilterR;
}
vectorMorph::Tone captureTone(const Values& v)
{
    vectorMorph::Tone tone{};
    for(size_t j=0;j<tone.size();++j)tone[j]=v[timbreFields[j]];
    return tone;
}
bool validBank(const vectorMorph::Bank& bank)
{
    for(int i=0;i<4;++i)if(bank.mask&(1u<<i))
        for(size_t j=0;j<timbreFields.size();++j)
        {
            const auto& p=parameters[timbreFields[j]];const auto v=bank.tones[size_t(i)][j];
            if(!(v>=p.low && v<=p.high))return false;
        }
    return true;
}

struct ComparisonPatch
{
    int program = 0;
    Values normalised{};
    vectorMorph::Bank bank;
    vectorMorph::Store::Labels labels;
    VectorSynth::MacroNames macroNames;
};

static_assert(std::tuple_size_v<VectorSynth::MacroNames> == vectorMod::macros);
String cleanMacroName(int index, const String& text)
{
    auto name = text.replaceCharacters("\r\n\t", "   ").trim().substring(0, 28).trimEnd();
    return name == "Macro " + String(index + 1) ? String{} : name;
}
void writeMacroNames(ValueTree& tree, const VectorSynth::MacroNames& names, bool parked)
{
    for (int i = 0; i < vectorMod::macros; ++i)
    {
        const Identifier property((parked ? "parkedMacroLabel" : "macroLabel") + String(i + 1));
        if (names[size_t(i)].isEmpty()) tree.removeProperty(property, nullptr);
        else tree.setProperty(property, names[size_t(i)], nullptr);
    }
}
VectorSynth::MacroNames takeMacroNames(ValueTree& tree, bool parked)
{
    VectorSynth::MacroNames names;
    for (int i = 0; i < vectorMod::macros; ++i)
    {
        const Identifier property((parked ? "parkedMacroLabel" : "macroLabel") + String(i + 1));
        names[size_t(i)] = cleanMacroName(i, tree[property].toString());
        tree.removeProperty(property, nullptr);
    }
    return names;
}

constexpr auto comparisonProperty = "patchComparison";
// Parameter ordinals are stable and new parameters are appended. The count lets a
// later Vector build supply defaults for parameters absent from an earlier comparison.
constexpr int firstComparisonParameterCount = 116;
static_assert(numParams >= firstComparisonParameterCount);

String encodeComparison(int activeSlot, const ComparisonPatch &parked)
{
    MemoryOutputStream stream;
    stream.writeInt(1);
    stream.writeInt(activeSlot);
    stream.writeInt(parked.program);
    stream.writeInt(numParams);
    for (float value : parked.normalised)
        stream.writeFloat(value);
    stream.writeInt(static_cast<int>(parked.bank.mask));
    for (int corner = 0; corner < vectorMorph::corners; ++corner)
    {
        if ((parked.bank.mask & (1u << corner)) == 0)
            continue;
        for (float value : parked.bank.tones[size_t(corner)])
            stream.writeFloat(value);
        const auto &label = parked.labels[size_t(corner)];
        const auto bytes = label.getNumBytesAsUTF8();
        stream.writeShort(static_cast<short>(bytes));
        stream.write(label.toRawUTF8(), bytes);
    }
    return Base64::toBase64(stream.getData(), stream.getDataSize());
}

std::optional<ComparisonPatch> decodeComparison(const String &encoded, VectorSynth &synth, int &activeSlot)
{
    constexpr int maxLabelBytes = 128;
    constexpr int headerAndMaskBytes = 20;
    constexpr int cornerBytes = vectorMorph::fields * 4 + 2 + maxLabelBytes;
    constexpr int maxBytes = headerAndMaskBytes + 4 * numParams + vectorMorph::corners * cornerBytes;
    if (encoded.isEmpty() || encoded.length() > ((maxBytes + 2) / 3) * 4)
        return std::nullopt;

    MemoryOutputStream data;
    if (!Base64::convertFromBase64(data, encoded) || data.getDataSize() < headerAndMaskBytes)
        return std::nullopt;
    MemoryInputStream input(data.getData(), data.getDataSize(), false);
    if (input.readInt() != 1)
        return std::nullopt;
    const int slot = input.readInt();
    ComparisonPatch patch;
    patch.program = input.readInt();
    const int count = input.readInt();
    if (!isPositiveAndBelow(slot, 2) || !isPositiveAndBelow(patch.program, synth.factoryProgramCount()) ||
        count < firstComparisonParameterCount || count > numParams || input.getNumBytesRemaining() < 4 * (count + 1))
        return std::nullopt;
    for (int i = 0; i < numParams; ++i)
    {
        const auto value = i < count ? input.readFloat() : synth.state.getParameter(parameters[i].id)->getDefaultValue();
        if (!(value >= 0.f && value <= 1.f))
            return std::nullopt;
        patch.normalised[size_t(i)] = value;
    }
    patch.bank.mask = static_cast<unsigned>(input.readInt());
    if (patch.bank.mask >= (1u << vectorMorph::corners))
        return std::nullopt;
    for (int corner = 0; corner < vectorMorph::corners; ++corner)
    {
        if ((patch.bank.mask & (1u << corner)) == 0)
            continue;
        if (input.getNumBytesRemaining() < vectorMorph::fields * 4 + 2)
            return std::nullopt;
        for (auto &value : patch.bank.tones[size_t(corner)])
            value = input.readFloat();
        const int length = input.readShort();
        std::array<char, maxLabelBytes + 1> label{};
        if (length < 0 || length > maxLabelBytes || input.read(label.data(), length) != length ||
            !CharPointer_UTF8::isValidString(label.data(), length))
            return std::nullopt;
        patch.labels[size_t(corner)] = String::fromUTF8(label.data(), length).removeCharacters("\n\r\t").trim().substring(0, 32);
    }
    if (!input.isExhausted() || !validBank(patch.bank))
        return std::nullopt;
    activeSlot = slot;
    return patch;
}

Values blendTimbre(const Values& base,const vectorMorph::Bank& bank)
{
    auto result=base;
    if(!bank.mask || base[morphMix]<=0)return result;
    const auto x=base[morphX]*.01f,y=base[morphY]*.01f,m=base[morphMix]*.01f;
    const std::array<float,4> weights{(1-x)*(1-y),x*(1-y),(1-x)*y,x*y};
    for(size_t j=0;j<timbreFields.size();++j)
    {
        const auto p=timbreFields[j];const auto original=base[p];float sum=0;
        bool moved=false,exact=false;
        for(int i=0;i<4;++i)
        {
            if(!(bank.mask&(1u<<i)) || weights[size_t(i)]<=0)continue;
            const float target=bank.tones[size_t(i)][j];
            if(target==original)continue;
            if(m==1.f && weights[size_t(i)]==1.f){result[p]=target;exact=true;break;}
            moved=true;
            sum+=weights[size_t(i)]*(logarithmicTimbre(p)?std::log2(target/original):target-original);
        }
        if(moved&&!exact)result[p]=std::clamp(logarithmicTimbre(p)?original*std::exp2(m*sum):original+m*sum,parameters[p].low,parameters[p].high);
    }
    return result;
}
Values defaults()
{
    Values values{};
    for (int i = 0; i < numParams; ++i)
        values[(size_t)i] = parameters[i].initial;
    return values;
}

AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    AudioProcessorValueTreeState::ParameterLayout layout;
    for (int i = 0; i < numParams; ++i)
    {
        const auto &p = parameters[i];
        const ParameterID id{p.id, i >= velocityCutoffA ? 40 : i >= stackWingFadeIn ? 39 : i >= stackSubStartPhase ? 38 : i >= stackSubFadeIn ? 37 : i >= stackToneLowCut ? 36 : i >= stackSubDirect ? 35 : i >= sawSpacingA ? 34 : i >= filterDecayVelocityA ? 33 : i >= firstRouteShape ? 32 : i >= voiceLfoFadeIn ? 31 : i >= lfoContour ? 30 : i >= deadNoteMode ? 29 : i >= velocityDriveA ? 28 : i >= glideCurve ? 27 : i >= aSawBlend ? 26 : i >= firstOscillatorRoute ? 25 : i >= stereoKeyTrack ? 24 : i >= filterPoleMorphA ? 23 : i >= stackDetuneCurve ? 22 : i >= filterEnvVelocityA ? 21 : i >= filterDriveA ? 20 : i >= phaseScatterA ? 19 : i >= pitchDriftA ? 18 : i >= filterKeyTrackA ? 17 : i >= filterSlopeA ? 16 : i >= firstMacroCurve ? 15 : i >= voicePhase ? 14 : i >= layerANoise ? 13 : i >= firstMacro ? 12 : i >= arpStepPattern ? 11 : i >= stackHarmonySource ? 10 : i >= oscBSyncMix ? 9 : i >= stackWingIntervals ? 8 : i >= rippleWheelDepth ? 7 : i >= aPulseWidth ? 6 : i >= voiceModel ? 5 : i >= morphX ? 4 :
                                    i >= globalSync ? 3 : i >= voiceLfoRate ? 2 : 1};
        StringArray choices;
        switch (i)
        {
        case voiceModel:
            choices={"Classic","Stack"};break;
        case stackSubOctave:
            choices = vectorStack::subOctaveNames();
            break;
        case stackWingIntervals:
            choices = vectorStack::wingIntervalNames();
            break;
        case stackHarmonySource:
            choices = vectorStack::harmonySourceNames();
            break;
        case aShape:
        case bShape:
        case cShape:
        case dShape:
            choices = {"Saw", "Pulse", "Triangle", "Sine"};
            break;
        case mode:
        case layerBMode:
            choices = {"Low-pass", "Band-pass", "High-pass"};
            break;
        case filterSlopeA:
        case filterSlopeB:
            choices = {"Original", "Steep"};
            break;
        case voiceMode:
            choices = {"Poly", "Mono", "Legato"};
            break;
        case notePriority:
            choices = {"Last", "Lowest", "Highest"};
            break;
        case glideMode:
            choices = {"Overlapping", "Always"};
            break;
        case legatoRetrigger:
            choices = {"Hold", "Filter", "Amplitude", "Both"};
            break;
        case arpMode:
            choices = {"Off", "Up", "Down", "Up / down", "As played", "Down / up"};
            break;
        case bandwidth:
            choices = {"Smooth", "Extended"};
            break;
        case arpRate:
            choices = {"1/4", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32", "1/8 dotted"};
            break;
        default:
            break;
        }
        if (i == voiceLfoWave)
            choices = {"Sine", "Triangle", "Ramp", "Square"};
        if (i == voiceAnchor)
            choices = {"Note", "Grid"};
        if (i == globalSync || i == perNoteSync)
            choices = vectorClock::divisions();
        if (i >= firstMacroRoute && i < layerANoise)
            choices = vectorMod::macroSources();
        if (i >= firstOscillatorRoute && i < aSawBlend)
            choices = vectorMod::oscillatorDestinationChoices();
        if (i >= firstRouteShape && i < filterDecayVelocityA)
            choices = vectorMod::sourceShapes();
        if (i >= firstRoute && i < globalSync)
        {
            const int field = (i - firstRoute) % 3;
            if (field == 0)
                choices = vectorMod::sources();
            if (field == 1)
                choices = vectorMod::destinations();
        }
        if (!choices.isEmpty())
        {
            layout.add(std::make_unique<AudioParameterChoice>(id, p.name, choices, (int)p.initial));
        }
        else if (i == arpLatch || i == bypassFilterA || i == bypassFilterB || i == arpStepPattern || i == deadNoteMode ||
                 (i >= firstArpStep && i < firstMacro && (i - firstArpStep) % 3 == stepRest))
        {
            layout.add(std::make_unique<DiscreteSwitch>(id, p.name, false));
        }
        else if (i == stackRatio || i == aUnison || i == bUnison || i == aTune || i == bTune || i == cTune || i == dTune ||
                 i == cUnison || i == dUnison || i == aExtra || i == bExtra || i == arpOctaves || i == deadNoteKey)
        {
            layout.add(std::make_unique<AudioParameterInt>(id, p.name, (int)p.low, (int)p.high, (int)p.initial,
                                                           AudioParameterIntAttributes().withLabel(p.unit)));
        }
        else
        {
            NormalisableRange<float> range(p.low, p.high, p.step);
            if (i == filterDecayVelocityA || i == filterDecayVelocityB)
            {
                // Snap to decimal hundredths without an FMA rounding the zero detent.
                range = NormalisableRange<float>(p.low, p.high,
                    [](float low, float high, float position) { return low + position * (high - low); },
                    [](float low, float high, float physical) { return (physical - low) / (high - low); },
                    [](float low, float high, float physical) {
                        return jlimit(low, high, float(std::round(100. * physical) * .01));
                    });
                range.interval = p.step;
            }
            if (p.centre > p.low && p.centre < p.high && p.centre != 0)
                range.setSkewForCentre(p.centre);
            auto attributes = AudioParameterFloatAttributes().withLabel(p.unit);
            if (i == stackToneLowCut || i == stackWingFadeIn)
                attributes = attributes.withStringFromValueFunction([](float value, int) {
                    return value == 0.f ? String("Off") : String(roundToInt(value));
                });
            if (i == velocityCutoffA)
                attributes = attributes.withStringFromValueFunction([](float value, int) {
                    return value == 0.f ? String("Off") : String(value, value == std::round(value) ? 0 : 1);
                });
            if (i >= firstMacroCurve && i < filterSlopeA)
                attributes = attributes.withStringFromValueFunction([](float value, int length) {
                    const auto amount = String(std::abs(value), 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
                    auto text = value == 0.f ? String("Linear") : String(value > 0.f ? "Early " : "Late ") + amount + "%";
                    return length > 0 ? text.substring(0, length) : text;
                }).withValueFromStringFunction([](const String& value) {
                    const auto text = value.trim();
                    if (text.startsWithIgnoreCase("Early ")) return std::abs(text.substring(6).getFloatValue());
                    if (text.startsWithIgnoreCase("Late ")) return -std::abs(text.substring(5).getFloatValue());
                    return text.getFloatValue();
                });
            layout.add(std::make_unique<AudioParameterFloat>(id, p.name, range, p.initial, attributes));
        }
    }
    return layout;
}
struct Preset
{
    const char *name;
    Values values;
    vectorMorph::Bank corners{};
};
using Setting = std::pair<Param, float>;
Preset makePreset(const char *name, std::initializer_list<Setting> changes)
{
    Preset p{name, defaults()};
    for (const auto &edit : changes)
        p.values[(size_t)edit.first] = edit.second;
    return p;
}
struct PatchRoute
{
    vectorMod::Source source;
    int layer;
    vectorMod::Target target;
    float depth;
};
Preset routed(Preset preset, std::initializer_list<PatchRoute> routes)
{
    int index = firstRoute;
    for (const auto &r : routes)
    {
        preset.values[size_t(index++)] = float(r.source);
        preset.values[size_t(index++)] = float(r.layer * vectorMod::targetCount + r.target);
        preset.values[size_t(index++)] = r.depth;
    }
    return preset;
}
Preset fourCorners(Preset base,const std::array<std::initializer_list<Setting>,4>& edits)
{
    base.values[morphMix]=100;
    for(size_t i=0;i<4;++i)
    {
        auto tone=base.values;
        for(auto e:edits[i])tone[e.first]=e.second;
        base.corners.tones[i]=captureTone(tone);
    }
    base.corners.mask=15;return base;
}
template<size_t N>
Preset clubPreset(const char* name,const clubPatches::Control (&controls)[N])
{
    auto result=makePreset(name,{});
    for(const auto& control:controls)
    {
        const auto it=std::find_if(std::begin(parameters),std::end(parameters),[&](const auto& p)
                                   {return std::strcmp(p.id,control.id)==0;});
        jassert(it!=std::end(parameters));
        if(it!=std::end(parameters))result.values[size_t(it-parameters)]=control.value;
    }
    return result;
}
Preset ripplePreset(const char* name, float depth)
{
    return makePreset(name, {{voiceModel,1},{stackMix,6},{stackDetune,29},{stackPhase,0},
        {stackWidth,0},{stackSub,14},{stackPM,0},{stackDrive,3},
        {aShape,0},{aUnison,1},{aLevel,100},{bLevel,0},{cutoff,240},{resonance,22},{envAmount,0},
        {ampA,9},{ampD,330},{ampS,100},{ampR,125},
        {gainLayerB,0},{cShape,0},{cTune,12},{cUnison,6},{cDetune,19},{cWidth,100},{cLevel,75},{dLevel,0},
        {layerBCutoff,920},{layerBResonance,13},{layerBAmount,0},{layerBAmpA,24},{layerBAmpS,100},{layerBAmpR,170},
        {globalSync,5},{lfoRate,4},{lfoPitch,0},{lfoFilter,0},{wheelPitch,0},{wheelFilter,0},
        {rippleWheelDepth,depth},{delayMix,0},{output,-9}});
}
Preset sawCurrentPreset()
{
    auto patch = routed(makePreset("Motion / Saw Current",
        {{aShape, 3}, {aTune, -12}, {aUnison, 1}, {aLevel, 83}, {bLevel, 0},
         {gainLayerA, 72}, {bypassFilterA, 1}, {ampA, 7}, {ampS, 100}, {ampR, 170},
         {gainLayerB, 18}, {cShape, 2}, {cSawBlend, 75}, {cTune, 0}, {cLevel, 69},
         {cUnison, 4}, {cDetune, 18}, {cWidth, 61},
         {dShape, 3}, {dSawBlend, 94}, {dTune, 12}, {dLevel, 6}, {dUnison, 4}, {dDetune, 23}, {dWidth, 63},
         {layerBMode, 0}, {layerBCutoff, 430}, {layerBResonance, 38}, {layerBAmount, 11},
         {layerBFilterA, 51}, {layerBFilterD, 570}, {layerBFilterS, 26},
         {layerBAmpA, 45}, {layerBAmpD, 447}, {layerBAmpS, 90}, {layerBAmpR, 244},
         {filterSlopeB, 1}, {filterPoleMorphB, 25}, {filterDriveB, 7.6f}, {phaseScatterB, 56},
         {pitchDriftB, 6.8f}, {layerBNoise, 1.8f}, {layerBNoiseColour, 54},
         {firstMacroCurve, -18}, {stereoKeyTrack, 92}, {stereoKeyPivot, 40}, {bandwidth, 1},
         {globalSync, 8}, {perNoteSync, 3}, {voiceLfoWave, 1}, {voiceAnchor, 1},
         {lfoPitch, 0}, {lfoFilter, 0}, {wheelPitch, 0}, {wheelFilter, 0}, {delayMix, 0}, {output, -12.5f}}),
        {{vectorMod::off, 1, vectorMod::cutoff, 94},
         {vectorMod::off, 1, vectorMod::gain, 74},
         {vectorMod::off, 1, vectorMod::cutoff, 79},
         {vectorMod::off, 1, vectorMod::cutoff, 49},
         {vectorMod::lfo2, 1, vectorMod::cutoff, 13.5f},
         {vectorMod::lfo1, 1, vectorMod::oscillator2Pitch, .6f},
         {vectorMod::polyPressure, 1, vectorMod::resonance, 17},
         {vectorMod::lfo2, 1, vectorMod::gain, 12.5f}});
    for (int i = 0; i < 4; ++i)
        patch.values[size_t(firstMacroRoute + i)] = 1.f;
    patch.values[firstOscillatorRoute + 2] = float(vectorMod::oscillatorTargetCount + 1);
    patch.values[firstOscillatorRoute + 3] = float(vectorMod::oscillatorTargetCount + 2);
    return patch;
}
Preset rubberRelayPreset()
{
    return makePreset("Stack / Rubber Relay",
        {{voiceModel,1},{stackMix,88},{stackDetune,8.6f},{stackPhase,13},{stackWidth,25},{stackSub,23},{stackPM,42},{stackRatio,2},{stackDrive,12.7f},
         {aShape,1},{aUnison,1},{aLevel,77},{bLevel,0},{cutoff,188},{resonance,58},{envAmount,46},{ampA,2.4f},{ampD,222},{ampS,60},{ampR,71},
         {filterA,4.4f},{filterD,177},{filterS,8},{filterR,73},{lfoPitch,0},{lfoFilter,0},{delayMix,0},{voiceMode,2},{glideTime,53},{output,-5.8f}});
}
Preset lowRipplePreset()
{
    auto core = rubberRelayPreset();
    core.name = "Bass / Low Ripple";
    const std::initializer_list<Setting> changes{
        {stackWidth, 0}, {stackPM, 37}, {cutoff, 274}, {ampR, 45}, {gainLayerA, 88},
        {gainLayerB, 24}, {cShape, 1}, {cSawBlend, 68}, {cTune, 12}, {cLevel, 80},
        {cUnison, 4}, {cDetune, 12}, {cWidth, 42}, {cPulseWidth, 41}, {cPwmDepth, 5},
        {dShape, 2}, {dSawBlend, 84}, {dTune, 12}, {dLevel, 13}, {dUnison, 3}, {dDetune, 17.6f}, {dWidth, 48},
        {layerBMode, 0}, {layerBCutoff, 254}, {layerBResonance, 51}, {layerBAmount, 12},
        {layerBFilterA, 8.5f}, {layerBFilterD, 154}, {layerBFilterS, 24}, {layerBFilterR, 81},
        {layerBAmpA, 5}, {layerBAmpD, 172}, {layerBAmpS, 69}, {layerBAmpR, 81},
        {filterSlopeB, 1}, {filterPoleMorphB, 36}, {filterDriveB, 10.7f}, {phaseScatterB, 41}, {pitchDriftB, 5.7f},
        {firstMacroCurve, 14}, {stereoKeyTrack, 76}, {stereoKeyPivot, 42},
        {perNoteSync, 5}, {voiceLfoWave, 1}, {voiceAnchor, 1},
        {lfoPitch, 0}, {lfoFilter, 0}, {wheelPitch, 0}, {wheelFilter, 0}, {output, -8.8f}};
    for (const auto& [id, value] : changes)
        core.values[size_t(id)] = value;
    auto patch = routed(std::move(core),
        {{vectorMod::off, 1, vectorMod::cutoff, 52},
         {vectorMod::off, 1, vectorMod::gain, 94},
         {vectorMod::off, 1, vectorMod::cutoff, 65},
         {vectorMod::lfo2, 1, vectorMod::cutoff, 10.5f},
         {vectorMod::lfo2, 1, vectorMod::cutoff, 8},
         {vectorMod::velocity, 1, vectorMod::cutoff, 8},
         {vectorMod::pressure, 1, vectorMod::resonance, 10},
         {vectorMod::lfo2, 1, vectorMod::gain, 5}});
    for (int i = 0; i < 3; ++i)
        patch.values[size_t(firstMacroRoute + i)] = 1.f;
    patch.values[firstOscillatorRoute + 2] = float(vectorMod::oscillatorTargetCount + 1);
    patch.values[firstOscillatorRoute + 4] = float(vectorMod::oscillatorTargetCount + 1);
    return patch;
}
const std::array<Preset, lowRippleProgram + 1> &programs()
{
    static const std::array<Preset, lowRippleProgram + 1> bank{
        {makePreset("Poly / Prism Drift", {}),
         makePreset("Bass / Velvet Current",
                    {{aShape, 1},   {aUnison, 1},   {aLevel, 79},    {bShape, 3},     {bTune, -12}, {bLevel, 65},
                     {bUnison, 1},  {cutoff, 180},  {resonance, 39}, {envAmount, 39}, {ampA, 3},    {ampD, 240},
                     {ampS, 54},    {ampR, 105},    {filterA, 2},    {filterD, 195},  {filterS, 4}, {filterR, 90},
                     {lfoPitch, 0}, {lfoFilter, 0}, {delayMix, 0},   {output, -5}}),
         makePreset("Bass / Night Drive",
                    {{aUnison, 2},   {aDetune, 6}, {aWidth, 24},  {bShape, 1},     {bTune, -12},
                     {bUnison, 1},   {bLevel, 62}, {cutoff, 440}, {resonance, 45}, {envAmount, 20},
                     {ampA, 2},      {ampD, 340},  {ampS, 71},    {ampR, 72},      {filterA, 3},
                     {filterD, 170}, {filterS, 7}, {lfoPitch, 0}, {lfoFilter, 1},  {delayMix, 0}}),
         makePreset("Lead / Neon Reed",
                    {{aShape, 1},      {aUnison, 2},     {aDetune, 8},        {aWidth, 34},    {bShape, 0},
                     {bTune, 0},       {bUnison, 1},     {bLevel, 28},        {cutoff, 1900},  {resonance, 54},
                     {envAmount, 15},  {ampA, 15},       {ampD, 210},         {ampS, 83},      {ampR, 230},
                     {filterA, 27},    {filterD, 280},   {filterS, 43},       {lfoRate, 5.2f}, {lfoPitch, 10},
                     {lfoFilter, .8f}, {delayTime, 206}, {delayFeedback, 33}, {delayMix, 19}}),
         makePreset("Lead / High Voltage", {{aUnison, 4},
                                            {aDetune, 17},
                                            {aWidth, 70},
                                            {bShape, 1},
                                            {bTune, 7},
                                            {bUnison, 3},
                                            {bLevel, 44},
                                            {cutoff, 4700},
                                            {resonance, 32},
                                            {envAmount, 8},
                                            {ampA, 6},
                                            {ampS, 82},
                                            {ampR, 160},
                                            {lfoRate, 6.0f},
                                            {lfoPitch, 4},
                                            {delayMix, 11}}),
         makePreset("Pad / Aurora Bloom",
                    {{aUnison, 4},    {aDetune, 26},   {aWidth, 100},    {bTune, 0},          {bUnison, 4},
                     {bDetune, 15},   {bWidth, 100},   {bLevel, 67},     {cutoff, 1080},      {resonance, 31},
                     {envAmount, 25}, {ampA, 830},     {ampD, 1300},     {ampS, 83},          {ampR, 2750},
                     {filterA, 1660}, {filterD, 2380}, {filterS, 59},    {filterR, 1900},     {lfoRate, .18f},
                     {lfoPitch, 5},   {lfoFilter, 6},  {delayTime, 420}, {delayFeedback, 41}, {delayMix, 25},
                     {output, -8}}),
         makePreset("Pad / Frozen Signal",
                    {{aShape, 2},   {aUnison, 3},    {aDetune, 15},    {bShape, 0},         {bTune, 7},
                     {bLevel, 45},  {bUnison, 4},    {bDetune, 20},    {bWidth, 100},       {mode, 2},
                     {cutoff, 450}, {resonance, 21}, {envAmount, -17}, {ampA, 620},         {ampD, 2150},
                     {ampS, 73},    {ampR, 3600},    {filterA, 1350},  {filterR, 2400},     {lfoRate, .09f},
                     {lfoPitch, 3}, {lfoFilter, 11}, {delayTime, 504}, {delayFeedback, 48}, {delayMix, 29}}),
         makePreset("Pluck / Glass Beads",
                    {{aShape, 2},      {aUnison, 2},        {aDetune, 5},   {bShape, 3},     {bTune, 19},
                     {bLevel, 35},     {bUnison, 1},        {cutoff, 730},  {resonance, 48}, {envAmount, 40},
                     {ampA, 2},        {ampD, 390},         {ampS, 2},      {ampR, 330},     {filterA, 1},
                     {filterD, 160},   {filterS, 0},        {filterR, 180}, {lfoPitch, 0},   {lfoFilter, .3f},
                     {delayTime, 320}, {delayFeedback, 39}, {delayMix, 27}, {output, -4}}),
         makePreset("Pluck / Short Circuit",
                    {{aUnison, 1},        {aLevel, 81},   {bShape, 1},   {bTune, 12},     {bLevel, 16},
                     {bUnison, 1},        {mode, 1},      {cutoff, 570}, {resonance, 58}, {envAmount, 32},
                     {ampA, 2},           {ampD, 275},    {ampS, 0},     {ampR, 110},     {filterA, 1},
                     {filterD, 190},      {filterS, 0},   {lfoPitch, 0}, {lfoFilter, 0},  {delayTime, 167},
                     {delayFeedback, 23}, {delayMix, 15}, {output, -3}}),
         makePreset("Arp / Orbital Glass", {{arpMode, 3},
                                            {arpRate, 3},
                                            {arpOctaves, 2},
                                            {arpGate, 56},
                                            {aShape, 2},
                                            {aDetune, 8},
                                            {bShape, 3},
                                            {bTune, 19},
                                            {cutoff, 1200},
                                            {envAmount, 29},
                                            {ampA, 2},
                                            {ampD, 205},
                                            {ampS, 26},
                                            {ampR, 110},
                                            {filterD, 180},
                                            {delayMix, 26},
                                            {delayTime, 306},
                                            {delayFeedback, 30}}),
         makePreset("Arp / Transit Pulse", {{arpMode, 2},
                                            {arpRate, 2},
                                            {arpOctaves, 2},
                                            {arpGate, 42},
                                            {aShape, 1},
                                            {aUnison, 2},
                                            {aDetune, 5},
                                            {bShape, 0},
                                            {bTune, -12},
                                            {bLevel, 38},
                                            {cutoff, 680},
                                            {envAmount, 27},
                                            {ampA, 2},
                                            {ampR, 58},
                                            {filterA, 1},
                                            {filterD, 145},
                                            {resonance, 44},
                                            {delayMix, 11}}),
         makePreset("Arp / Staggered Light", {{arpMode, 4},
                                              {arpRate, 3},
                                              {arpOctaves, 1},
                                              {arpGate, 76},
                                              {arpSwing, 65},
                                              {aUnison, 3},
                                              {aDetune, 20},
                                              {bTune, 7},
                                              {cutoff, 1700},
                                              {ampA, 7},
                                              {ampR, 165},
                                              {envAmount, 20},
                                              {delayTime, 171},
                                              {delayFeedback, 34},
                                              {delayMix, 22}}),
         makePreset("Lead / Ribbon Glide", {{voiceMode, 2},
                                            {glideTime, 165},
                                            {aShape, 1},
                                            {aUnison, 3},
                                            {aDetune, 9},
                                            {bShape, 0},
                                            {bTune, 0},
                                            {bLevel, 42},
                                            {cutoff, 1640},
                                            {resonance, 51},
                                            {ampA, 28},
                                            {ampS, 88},
                                            {ampR, 210},
                                            {filterA, 64},
                                            {lfoRate, 5.3f},
                                            {lfoPitch, 2},
                                            {wheelPitch, 65},
                                            {wheelFilter, 11},
                                            {delayMix, 14}}),
         makePreset("Bass / Low Gravity",
                    {{voiceMode, 1},  {notePriority, 1}, {glideTime, 90}, {aUnison, 1},  {aShape, 0},
                     {bShape, 3},     {bTune, -12},      {bLevel, 68},    {bUnison, 1},  {cutoff, 190},
                     {envAmount, 32}, {resonance, 40},   {ampA, 3},       {ampD, 195},   {ampS, 65},
                     {ampR, 77},      {filterA, 2},      {filterD, 160},  {lfoPitch, 0}, {delayMix, 0},
                     {output, -4}}),
         makePreset("Lead / High Wire", {{voiceMode, 2},
                                         {notePriority, 2},
                                         {glideMode, 1},
                                         {glideTime, 230},
                                         {aShape, 2},
                                         {aUnison, 2},
                                         {bShape, 1},
                                         {bTune, 12},
                                         {bLevel, 26},
                                         {cutoff, 3400},
                                         {envAmount, 8},
                                         {ampA, 18},
                                         {ampS, 80},
                                         {ampR, 220},
                                         {lfoRate, 6.1f},
                                         {wheelPitch, 83},
                                         {delayTime, 310},
                                         {delayMix, 24}}),
         makePreset("Layers / Dusk Atlas",
                    {{bandwidth, 1},      {gainLayerA, 66},  {gainLayerB, 62},   {aUnison, 4},
                     {aExtra, 4},         {aWidth, 93},      {aDetune, 22},      {bShape, 2},
                     {bTune, -12},        {bUnison, 4},      {bExtra, 2},        {cutoff, 1200},
                     {ampA, 175},         {ampR, 1210},      {cShape, 0},        {cTune, 12},
                     {cUnison, 8},        {cDetune, 24},     {dShape, 3},        {dTune, 19},
                     {dUnison, 5},        {dLevel, 34},      {layerBMode, 2},    {layerBCutoff, 1800},
                     {layerBAmount, -15}, {layerBAmpA, 750}, {layerBAmpR, 2750}, {layerBFilterA, 1100},
                     {lfoRate, .2f},      {delayMix, 22},    {output, -9}}),
         makePreset("Layers / Copper Halo",
                    {{bandwidth, 1},     {gainLayerA, 76},     {gainLayerB, 71},     {aShape, 1},
                     {aUnison, 2},       {aTune, -12},         {aWidth, 24},         {bShape, 3},
                     {bTune, -12},       {bLevel, 48},         {cutoff, 460},        {envAmount, 20},
                     {ampA, 4},          {ampR, 112},          {cShape, 2},          {cTune, 12},
                     {cUnison, 6},       {cDetune, 13},        {dShape, 1},          {dTune, 7},
                     {dUnison, 4},       {dLevel, 34},         {layerBCutoff, 2200}, {layerBAmount, 29},
                     {layerBAmpA, 3},    {layerBAmpD, 275},    {layerBAmpS, 5},      {layerBAmpR, 560},
                     {layerBFilterA, 2}, {layerBFilterD, 180}, {layerBFilterS, 9},   {delayMix, 16},
                     {output, -8}}),
         makePreset(
             "Layers / Meridian Run",
             {{bandwidth, 1},    {gainLayerA, 64}, {gainLayerB, 73},     {arpMode, 4},       {arpRate, 3},
              {arpGate, 64},     {arpSwing, 59},   {aShape, 0},          {aUnison, 4},       {aExtra, 3},
              {bLevel, 28},      {cutoff, 1200},   {ampR, 145},          {cShape, 1},        {cTune, 12},
              {cUnison, 7},      {cDetune, 18},    {dShape, 2},          {dTune, 24},        {dUnison, 5},
              {dLevel, 27},      {layerBMode, 1},  {layerBCutoff, 2800}, {layerBAmount, 12}, {layerBAmpA, 12},
              {layerBAmpD, 210}, {layerBAmpS, 18}, {layerBAmpR, 250},    {delayMix, 22},     {output, -9}}),
         routed(makePreset("Expression / Reed Light", {{aShape, 1},
                                                       {aUnison, 1},
                                                       {bShape, 2},
                                                       {bTune, 0},
                                                       {bLevel, 26},
                                                       {cutoff, 620},
                                                       {envAmount, 4},
                                                       {ampA, 9},
                                                       {ampR, 180},
                                                       {lfoPitch, 0},
                                                       {wheelPitch, 0},
                                                       {wheelFilter, 0},
                                                       {resonance, 41},
                                                       {delayMix, 11}}),
                {{vectorMod::velocity, 0, vectorMod::cutoff, 23},
                 {vectorMod::pressure, 0, vectorMod::cutoff, 67},
                 {vectorMod::polyPressure, 0, vectorMod::finePitch, 23},
                 {vectorMod::slide, 0, vectorMod::resonance, 32},
                 {vectorMod::wheel, 0, vectorMod::oscillator2Pitch, 58.3f}}),
         routed(makePreset("Motion / Tidal Glass", {{gainLayerA, 75},
                                                    {gainLayerB, 51},
                                                    {aShape, 2},
                                                    {bShape, 3},
                                                    {bTune, 19},
                                                    {ampA, 240},
                                                    {ampR, 1600},
                                                    {cShape, 0},
                                                    {cTune, 12},
                                                    {dShape, 3},
                                                    {dTune, 7},
                                                    {layerBCutoff, 950},
                                                    {layerBAmpA, 730},
                                                    {layerBAmpR, 1800},
                                                    {voiceLfoRate, .47f},
                                                    {voiceLfoWave, 1},
                                                    {delayMix, 26},
                                                    {output, -9}}),
                {{vectorMod::lfo2, 0, vectorMod::pan, 66},
                 {vectorMod::lfo2, 1, vectorMod::pan, -70},
                 {vectorMod::filterB, 1, vectorMod::cutoff, 45},
                 {vectorMod::random, 0, vectorMod::finePitch, 6},
                 {vectorMod::wheel, 1, vectorMod::gain, 32}}),
         routed(makePreset("Keys / Split Current", {{gainLayerA, 77},
                                                    {gainLayerB, 72},
                                                    {aShape, 0},
                                                    {cutoff, 610},
                                                    {ampA, 3},
                                                    {ampR, 205},
                                                    {cShape, 2},
                                                    {cTune, 12},
                                                    {dShape, 3},
                                                    {layerBCutoff, 1800},
                                                    {layerBAmpS, 27},
                                                    {layerBAmpR, 440},
                                                    {voiceLfoRate, 4.1f},
                                                    {delayMix, 15},
                                                    {output, -9}}),
                {{vectorMod::keyPosition, 0, vectorMod::gain, -78},
                 {vectorMod::keyPosition, 1, vectorMod::gain, 78},
                 {vectorMod::velocity, 0, vectorMod::cutoff, 46},
                 {vectorMod::filterA, 1, vectorMod::finePitch, 19},
                 {vectorMod::polyPressure, 1, vectorMod::cutoff, 55},
                 {vectorMod::wheel, 1, vectorMod::pan, 65}}),
         routed(makePreset("Clock / Lantern Tide",
                           {{gainLayerA, 67}, {gainLayerB, 48},     {aShape, 2},       {aTune, 0},
                            {aUnison, 2},     {bShape, 3},          {bTune, 12},       {cutoff, 1100},
                            {ampA, 165},      {ampR, 850},          {cShape, 0},       {cTune, 12},
                            {cUnison, 3},     {layerBCutoff, 1500}, {layerBAmpA, 420}, {layerBAmpR, 1000},
                            {globalSync, 11}, {perNoteSync, 6},     {voiceLfoWave, 1}, {lfoFilter, 0},
                            {lfoPitch, 0},    {delayMix, 12},       {output, -9}}),
                {{vectorMod::lfo1, 0, vectorMod::pan, 64},
                 {vectorMod::lfo1, 1, vectorMod::pan, -68},
                 {vectorMod::lfo2, 1, vectorMod::cutoff, 29},
                 {vectorMod::pressure, 0, vectorMod::cutoff, 38}}),
         routed(
             makePreset("Arp / Glass Relay",
                        {{arpMode, 3},     {arpRate, 1},      {arpGate, 59},   {arpSwing, 62.5f}, {arpOctaves, 2},
                         {aShape, 1},      {aUnison, 2},      {aDetune, 5},    {bShape, 3},       {bTune, 12},
                         {bLevel, 42},     {cutoff, 1450},    {resonance, 38}, {envAmount, 12},   {ampA, 4},
                         {ampD, 170},      {ampS, 44},        {ampR, 85},      {filterD, 190},    {globalSync, 9},
                         {perNoteSync, 3}, {voiceLfoWave, 1}, {lfoPitch, 0},   {lfoFilter, 0},    {delayMix, 9},
                         {output, -7}}),
             {{vectorMod::lfo1, 0, vectorMod::cutoff, 20},
              {vectorMod::lfo2, 0, vectorMod::pan, 28},
              {vectorMod::wheel, 0, vectorMod::finePitch, 13}}),
         fourCorners(makePreset("Atlas / Chromatic keys",{{aShape,2},{aUnison,3},{bShape,1},{bUnison,2},{bTune,12},
             {cShape,0},{cUnison,4},{dShape,3},{dUnison,2},{dTune,-12},{bandwidth,1},{ampA,8},{ampS,55},{ampR,240},
             {layerBAmpA,18},{layerBAmpS,55},{layerBAmpR,380},{output,-9}}),
              {{{{aLevel,76},{bLevel,14},{gainLayerB,0},{cutoff,1150},{envAmount,22},{delayMix,4}},
                {{aLevel,86},{bLevel,55},{gainLayerB,38},{cutoff,6600},{resonance,45},{layerBCutoff,3300},{ampR,340},{delayMix,10}},
                {{aLevel,32},{bLevel,17},{gainLayerB,88},{cLevel,64},{layerBCutoff,1120},{cDetune,19},{layerBAmpA,140},{layerBAmpR,1050},{delayMix,23}},
                {{aLevel,64},{bLevel,46},{gainLayerB,81},{cutoff,5800},{layerBCutoff,5400},{cDetune,28},{cWidth,95},{ampR,610},{layerBAmpR,880},{delayMix,20}}}}),
         fourCorners(makePreset("Atlas / Arc light",{{aShape,0},{aUnison,4},{aExtra,2},{bShape,2},{bTune,-12},{cShape,1},{cUnison,4},
             {dShape,3},{dTune,12},{bandwidth,1},{ampA,180},{layerBAmpA,220},{ampR,1600},{layerBAmpR,1900},{lfoRate,.37f},{output,-10}}),
              {{{{cutoff,680},{aDetune,6},{gainLayerB,15},{layerBCutoff,920},{delayMix,9}},
                {{cutoff,4800},{aDetune,23},{resonance,42},{gainLayerB,52},{layerBCutoff,3600},{lfoFilter,5}},
                {{cutoff,980},{aWidth,98},{gainLayerA,46},{gainLayerB,93},{layerBCutoff,1880},{delayMix,29},{delayFeedback,43}},
                {{cutoff,7600},{gainLayerA,78},{gainLayerB,87},{layerBCutoff,5800},{cDetune,30},{cWidth,100},{lfoFilter,8},{delayMix,22}}}}),
         fourCorners(makePreset("Atlas / Copper pulse",{{aShape,1},{aUnison,2},{bShape,3},{bTune,-12},{cShape,0},{cUnison,3},{dShape,2},
             {ampA,3},{ampD,170},{ampS,18},{ampR,110},{layerBAmpA,5},{layerBAmpR,140},{bandwidth,1},{output,-8}}),
              {{{{cutoff,490},{envAmount,24},{resonance,12},{gainLayerB,0},{bLevel,44},{delayMix,0}},
                {{cutoff,4800},{envAmount,8},{resonance,66},{bLevel,28},{gainLayerB,26},{layerBCutoff,2100}},
                {{cutoff,820},{gainLayerA,52},{gainLayerB,82},{layerBCutoff,870},{cDetune,11},{layerBAmpS,12},{delayMix,13}},
                {{cutoff,3100},{gainLayerA,72},{gainLayerB,72},{layerBCutoff,4400},{cWidth,89},{ampS,42},{lfoPitch,6},{delayMix,17}}}}),
         makePreset("Touch / Felt release",{{aShape,2},{aLevel,78},{aUnison,1},{bShape,1},{bTune,12},{bLevel,18},
            {bUnison,1},{cutoff,1780},{resonance,14},{envAmount,18},{ampA,4},{ampD,750},{ampS,38},{ampR,650},
            {filterA,6},{filterD,330},{filterS,31},{filterR,620},{liftAmp,-2.4f},{liftFilter,-1.5f},
            {lfoPitch,0},{delayMix,0},{gainLayerB,0},{output,-7}}),
         makePreset("Touch / Glass answer",{{aShape,2},{aUnison,2},{aLevel,62},{bTune,19},{bShape,1},{bLevel,24},
            {cShape,2},{cTune,12},{cLevel,55},{gainLayerB,30},{cutoff,2100},{ampA,9},{ampS,46},{ampR,210},
            {layerBAmpA,5},{layerBAmpR,410},{filterR,190},{layerBFilterR,270},{liftAmp,2.3f},{liftFilter,1.7f},
            {delayTime,340},{delayFeedback,18},{delayMix,8},{output,-10}}),
         clubPreset("Club / Horizon Stack",clubPatches::saw),
         clubPreset("Club / Dotted Current",clubPatches::pulse),
         clubPreset("Club / Slip Bass",clubPatches::low),
         clubPreset("Club / Skyline",clubPatches::lead),
         makePreset("Stack / Aurora Ceiling",{{voiceModel,1},{stackMix,96},{stackDetune,25},{stackPhase,83},{stackWidth,91},{stackSub,19},{stackPM,10},{stackRatio,2},{stackDrive,5},
             {aUnison,1},{aLevel,70},{bLevel,0},{cutoff,5300},{resonance,25},{envAmount,9},{ampA,12},{ampD,420},{ampS,86},{ampR,285},
             {filterA,40},{filterD,410},{filterS,64},{lfoPitch,0},{lfoFilter,.75},{delayTime,329},{delayFeedback,21},{delayMix,8},{output,-6.7f}}),
         rubberRelayPreset(),
         makePreset("Stack / Slow Bloom",{{voiceModel,1},{stackMix,87},{stackDetune,18},{stackPhase,96},{stackWidth,87},{stackSub,9},{stackPM,9},{stackRatio,3},{stackDrive,4.5f},
             {aShape,2},{aUnison,1},{aLevel,80},{bShape,3},{bTune,12},{bUnison,1},{bLevel,40},{cutoff,860},{resonance,27},{envAmount,28},
             {ampA,170},{ampD,1130},{ampS,86},{ampR,920},{filterA,980},{filterD,1730},{filterS,67},{filterR,820},{lfoPitch,1.2f},{lfoRate,.23f},{lfoFilter,1.65f},
             {delayTime,381},{delayFeedback,27},{delayMix,10},{output,-7.5f}}),
         makePreset("Stack / Folded Wire",{{voiceModel,1},{stackMix,95},{stackDetune,12},{stackPhase,35},{stackWidth,41},{stackSub,35},{stackPM,79},{stackRatio,3},{stackDrive,13},
             {aUnison,1},{bUnison,1},{aLevel,78},{bLevel,0},{cutoff,515},{resonance,42},{envAmount,29},{ampA,2},{ampD,215},{ampS,37},{ampR,55},
             {filterA,6},{filterD,126},{filterS,14},{filterR,54},{lfoPitch,0},{lfoFilter,0},{delayMix,0},{voiceMode,1},{output,-6.5f}}),
         ripplePreset("Motion / Ripple Saw", 0.f),
         ripplePreset("Motion / Ripple Wheel", 100.f),
         routed(makePreset("Motion / Skyline Wings", {{voiceModel,1},{stackMix,94},{stackDetune,19},{stackPhase,82},
             {stackWidth,95},{stackSub,12},{stackPM,4},{stackDrive,3.4f},{stackWingIntervals,2},{stackHarmonyMix,73},
             {aLevel,78},{aUnison,1},{bLevel,0},{cutoff,2700},{resonance,24},{envAmount,14},
             {ampA,9},{ampD,490},{ampS,80},{ampR,330},{filterA,55},{filterD,610},{filterS,33},
             {lfoPitch,0},{globalSync,5},{lfoFilter,3.4f},{wheelPitch,18},{wheelFilter,5},
             {delayTime,353},{delayFeedback,23},{delayMix,14},{output,-10}}),
             {{vectorMod::pressure, 0, vectorMod::cutoff, 25}}),
         routed(makePreset("Motion / Sync Arc", {{aShape,0},{aLevel,64},{aUnison,1},{bShape,0},{bTune,0},{bLevel,76},
             {bUnison,2},{bDetune,8},{bWidth,68},{oscBSyncMix,100},{oscBSyncPitch,7.5f},{cutoff,3100},{resonance,35},
             {envAmount,19},{ampA,6},{ampD,290},{ampS,74},{ampR,165},{filterA,8},{filterD,395},{filterS,36},
             {voiceMode,2},{glideTime,43},{globalSync,5},{lfoPitch,0},{lfoFilter,3.1f},{wheelPitch,14},{wheelFilter,0},
             {delayMix,12},{delayTime,277},{delayFeedback,24},{output,-9}}),
             {{vectorMod::pressure, 0, vectorMod::oscillator2Pitch, 79},
              {vectorMod::wheel, 0, vectorMod::oscillator2Pitch, 48}}),
         makePreset("Motion / Accent Wings", {{voiceModel,1},{stackMix,55},{stackDetune,18},{stackPhase,26},
             {stackWidth,17},{stackSub,28},{stackPM,5},{stackDrive,4},{stackWingIntervals,2},{stackHarmonyMix,0},
             {stackHarmonySource,float(vectorStack::HarmonySource::velocity)},{stackHarmonyDepth,100},
             {aShape,0},{aLevel,91},{aUnison,1},{bLevel,0},{cutoff,395},{resonance,22},{envAmount,13},
             {ampA,5},{ampD,276},{ampS,78},{ampR,124},{filterA,4},{filterD,187},{filterS,28},
             {gainLayerB,0},{cShape,0},{cTune,12},{cUnison,5},{cDetune,17},{cWidth,87},{cLevel,58},{dLevel,0},
             {layerBCutoff,680},{layerBResonance,14},{layerBAmount,0},{layerBAmpA,15},{layerBAmpS,88},{layerBAmpR,136},
             {lfoPitch,0},{globalSync,5},{lfoFilter,0},{wheelPitch,0},{wheelFilter,0},
             {rippleWheelDepth,100},{delayMix,0},{output,-9}}),
         sawCurrentPreset(),
         lowRipplePreset()}};
    return bank;
}

VectorSynth::MacroNames factoryMacroNames(int program)
{
    if (program == sawCurrentProgram) return {"Open the saw"};
    if (program == lowRippleProgram) return {"Open low saw"};
    return {};
}

vectorMorph::Store::Labels factoryCornerNames(int i)
{
    if(i==23)return {"Felt","Alloy","Halo","Glass"};
    if(i==24)return {"Dusk","Aurora","Orbit","Dawn"};
    if(i==25)return {"Sub","Wire","Copper","Arc"};
    return {};
}

// Each octave holds a harmonic-limited cycle. Crossfading adjacent bands avoids a timbral step on bends.
using oscillators::Wavetables;
struct OscillatorLane
{
    std::uint32_t phase = 0, step = 0;
    Wavetables::Band primary{}, saw{}, movingSaw{};
    double tunedHz = 0., tunedRate = 0., tunedEdge = 0.;
    unsigned tuning = std::numeric_limits<unsigned>::max();

    static Wavetables::Band selectBand(const Wavetables &tables, int shape, double limit, bool extended)
    {
        if (shape == 3) return {tables.sine.data(), tables.sine.data(), 1.f};
        if (extended) return tables.extendedBand(shape, limit);
        const auto &bank = tables.table[(size_t)shape];
        const int octave = jlimit(0, 10, std::ilogb(limit));
        const int cap = 1 << octave;
        return {bank[tables.bandForCount[(size_t)std::min(Wavetables::size / 2 - 1, cap)]].data(),
                bank[tables.bandForCount[(size_t)std::max(1, cap / 2)]].data(),
                (float)jlimit(0., 1., limit / cap - 1.)};
    }
    void tune(const Wavetables &tables, int shape, double hz, double rate, bool extended,
              double edgeMotion, bool blendSaw, bool splitSaw)
    {
        const auto key = unsigned(shape) | (extended ? 4u : 0u) | (blendSaw ? 8u : 0u) | (splitSaw ? 16u : 0u);
        // Pitch drift is applied to the phase increment at playback. Filter and level movement
        // leave this exact band selection valid while the played frequency holds.
        if (key == tuning && hz == tunedHz && rate == tunedRate && edgeMotion == tunedEdge)
            return;
        tuning = key;
        tunedHz = hz;
        tunedRate = rate;
        tunedEdge = edgeMotion;
        const auto cycles = hz / rate;
        if (cycles >= .489 || cycles <= 0.)
        {
            step = 0;
            return;
        }
        step = (std::uint32_t)std::round(cycles * 4294967296.);
        primary = selectBand(tables, shape, .48 / (cycles + edgeMotion), extended);
        if (blendSaw) saw = selectBand(tables, 0, .48 / cycles, extended);
        if (splitSaw) movingSaw = selectBand(tables, 0, .48 * rate / (hz + vectorSaw::edgeMotionHz), extended);
    }
    static float at(std::uint32_t position, const Wavetables::Band& band) noexcept
    {
        constexpr int shift = 32 - Wavetables::bits;
        constexpr uint32_t mask = (1u << shift) - 1u;
        const auto index = position >> shift;
        const auto fraction = (float)(position & mask) / (float)(1u << shift);
        const float hi = band.bright[index] + fraction * (band.bright[index + 1] - band.bright[index]);
        const float lo = band.dark[index] + fraction * (band.dark[index + 1] - band.dark[index]);
        return lo + band.blend * (hi - lo);
    }
    float blendTowardsSaw(const Wavetables& tables, std::uint32_t position, float sample, float amount,
                          const vectorSaw::Split& split) const noexcept
    {
        if (amount == 0.f) return sample;
        // The original saw has the opposite fundamental polarity to the other three waves.
        // Align the saw partial at the same oscillator phase to retain the played pitch through the blend.
        const auto aligned = -vectorSaw::apply(tables, position, split, saw, movingSaw, at);
        return amount == 1.f ? aligned : sample + amount * (aligned - sample);
    }
    float next(const Wavetables& tables, double drift, float sawAmount, const vectorSaw::Split& split) noexcept
    {
        if (!step) return 0.f;
        const auto position = phase;
        phase += vectorDrift::advanceStep(step, drift);
        const auto sample = split.mix != 0.f && (tuning & 3u) == 0u
            ? vectorSaw::apply(tables, position, split, primary, movingSaw, at) : at(position, primary);
        return blendTowardsSaw(tables, position, sample, sawAmount, split);
    }
    float nextPulse(const Wavetables& tables, std::uint32_t offset, double drift, float sawAmount,
                    const vectorSaw::Split& split) noexcept
    {
        if (!step) return 0.f;
        const auto position = phase;
        phase += vectorDrift::advanceStep(step, drift);
        // Opposite phase shifts keep the centre of the pulse fixed. The two saws
        // use the same band and cancel their DC contribution at every duty cycle.
        const auto pulse = at(position + 0x80000000u - offset, primary) - at(position + offset, primary);
        return blendTowardsSaw(tables, position, pulse, sawAmount, split);
    }
};

// Transfer the low partials of the Classic unison lanes before their stereo
// filter. Narrowing the existing sides cannot restore an already cancelled mid.
struct ClassicBassBand
{
    Wavetables::Band wave{}, saw{};
    float weight = 0.f;

    static ClassicBassBand prepare(const Wavetables& tables, int shape, double hz, bool pwm, bool blend)
    {
        constexpr double upperEdge = 190.;
        if (hz <= 0. || hz >= upperEdge) return {};
        // Individual harmonic tables make the boundary continuous under glide.
        // A low E retains its first two partials at the full anchor setting.
        const auto limit = std::min(16., upperEdge / hz - 1.);
        const auto first = float(std::min(1., limit));
        ClassicBassBand result;
        result.weight = first * first * (3.f - 2.f * first);
        result.wave = OscillatorLane::selectBand(tables, pwm ? 0 : shape, std::max(1., limit), true);
        if (blend) result.saw = OscillatorLane::selectBand(tables, 0, std::max(1., limit), true);
        return result;
    }

    float read(const Wavetables& tables, std::uint32_t phase, bool pwm, std::uint32_t duty,
               bool primarySaw, float blend, const vectorSaw::Split& split) const noexcept
    {
        if (weight == 0.f) return 0.f;
        const auto at = OscillatorLane::at;
        const auto splitSaw = [&](const Wavetables::Band& band) {
            return vectorSaw::apply(tables, phase, split, band, band, at);
        };
        const auto sample = pwm ? at(phase + 0x80000000u - duty, wave) - at(phase + duty, wave)
                                : primarySaw ? splitSaw(wave) : at(phase, wave);
        return weight * (blend == 0.f ? sample : sample + blend * (-splitSaw(saw) - sample));
    }
};

struct ClassicBassSpan
{
    std::array<ClassicBassBand, 8> lanes;
    ClassicBassBand centre;
    std::uint32_t step = 0;
    float level = 0.f;
};

struct EnvelopeRates
{
    float attack, decay, sustain, release;
    double decayLog;
};
struct Envelope
{
    enum Stage
    {
        off,
        attack,
        decay,
        sustain,
        release
    } stage = off;
    float level = 0.f;
    float releaseExponent=1.f,lastBase=-1.f,adjusted=0.f;
    void start()
    {
        level = 0.f;
        stage = attack;
    }
    void restartAttack() noexcept { stage = attack; }
    void lift(float exponent)
    {
        if(stage==release || stage==off)return;
        releaseExponent=exponent;lastBase=-1.f;stage=release;
    }
    float next(const EnvelopeRates &rates)
    {
        return next(rates, rates.decay);
    }
    float next(const EnvelopeRates &rates, float decayPole)
    {
        switch (stage)
        {
        case attack:
            level += rates.attack;
            if (level >= 1.f)
            {
                level = 1.f;
                stage = decay;
            }
            break;
        case decay:
            level = rates.sustain + decayPole * (level - rates.sustain);
            if (std::abs(level - rates.sustain) < .00012f)
                stage = sustain;
            break;
        case sustain:
            level += .01f * (rates.sustain - level);
            break;
        case release:
            if(releaseExponent==1.f)level*=rates.release;
            else
            {
                if(lastBase!=rates.release){lastBase=rates.release;adjusted=std::pow(lastBase,releaseExponent);}
                level*=adjusted;
            }
            if (level < .00012f)
            {
                level = 0.f;
                stage = off;
            }
            break;
        case off:
            break;
        }
        return level;
    }
};
struct FilterEnvelope : Envelope
{
    void strike(float velocity, bool restart = false) noexcept
    {
        strikeVelocity = velocity;
        cachedLog = 0.;
        if (restart) restartAttack();
        else start();
    }
    float next(const EnvelopeRates& rates, float depth)
    {
        if (depth == 0.f || stage != decay)
            return Envelope::next(rates);
        if (cachedLog != rates.decayLog || cachedDepth != depth)
        {
            const auto timeOctaves = double(depth) * (2. * strikeVelocity - 1.);
            cachedLog = rates.decayLog;
            cachedDepth = depth;
            adjustedDecay = std::min(std::nextafter(1.f, 0.f), float(std::exp(cachedLog * std::exp2(-timeOctaves))));
        }
        return Envelope::next(rates, adjustedDecay);
    }

    float strikeVelocity = .5f, cachedDepth = 0.f, adjustedDecay = 0.f;
    double cachedLog = 0.;
};
enum ArpOrder
{
    arpOff,
    arpUp,
    arpDown,
    arpUpDown,
    arpAsPlayed,
    arpDownUp
};
enum PlayingMode
{
    polyphonic,
    retriggerMono,
    legatoMono
};
enum Priority
{
    lastPlayed,
    lowestHeld,
    highestHeld
};
enum LegatoAttack { holdEnvelopes, filterAttackOnly, ampAttackOnly, bothAttacks };
using ModValues = std::array<float, vectorMod::modulationTargetCount>;
struct LayerNoise
{
    uint32_t state = 1;
    float warm = 0.f, level = 0.f, colour = 0.f;

    void start(uint32_t value, float amount, float shade) noexcept
    {
        state = value == 0 ? 1 : value;
        level = amount;
        colour = shade;
    }
    float next(float amount, float shade, float pole, float makeup, float smoothing) noexcept
    {
        const auto approach = [smoothing](float current, float target) {
            const auto difference = target - current;
            return std::abs(difference) < 1.e-6f ? target : current + smoothing * difference;
        };
        level = approach(level, amount);
        colour = approach(colour, shade);
        if (level == 0.f) return 0.f;
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        const float white = float(state >> 8) * (2.f / 16777215.f) - 1.f;
        warm += pole * (white - warm);
        const float dark = std::clamp(warm * makeup, -1.f, 1.f);
        return level * (dark + colour * (white - dark));
    }
};
struct VoiceLayer
{
    Envelope amp;
    FilterEnvelope contour;
    vectorFilter::StateVariable filter[2];
    float lastFilterInput[2]{};
    vectorFilter::ExtraPoles steepFilter;
    OscillatorLane osc[2][8];
    std::array<std::uint32_t, 2> bassPhase{};
    std::array<bool, 2> bassPhaseReady{};
    std::array<float, 2> pulseDuty{-1.f, -1.f};
    std::array<float, 2> sawAmount{-1.f, -1.f};
    float sawSpacing = -1.f;
    std::array<vectorSync::Lane, 8> syncLanes{};
    float syncMix = -1.f, syncPitch = 0.f;
    float filterKeyOffset = 0.f;
    LayerNoise noise;
    vectorDrift::Voice pitchDrift;

    float followFilterKey(float target, float slew) noexcept
    {
        const auto change = target - filterKeyOffset;
        filterKeyOffset = std::abs(change) < 1.e-5f ? target : filterKeyOffset + slew * change;
        return filterKeyOffset;
    }
};
struct VelocityAccent
{
    float amount = 0.f, peak = 0.f, attackStep = 0.f, decay = 0.f;
    int attack = 0;

    bool active() const noexcept { return attack > 0 || amount != 0.f; }
    void strike(float target, int samples, float pole) noexcept
    {
        if (amount == 0.f && target == 0.f) { attack = 0; return; }
        peak = target;
        attack = samples;
        attackStep = (target - amount) / float(samples);
        decay = pole;
    }
    float next() noexcept
    {
        if (attack > 0) amount = --attack > 0 ? amount + attackStep : peak;
        else
        {
            amount *= decay;
            if (amount < 1.e-5f) amount = 0.f;
        }
        return amount;
    }
};
struct Voice : VoiceLayer
{
    int note = -1, channel = 0;
    bool held = false;
    uint32_t sostenutoOwners=0;
    uint64_t age = 0;
    double fundamental = 0, targetFrequency = 0, glideLogRatio = 0;
    double glideStart = 0., glideDistance = 0., glideShape = 1.;
    int glideLeft = 0;
    int glideDuration = 0;
    float velocity = 0, previous[2]{}, stealTail[2]{};
    VoiceLayer second;
    vectorStack::Voice stack;
    bool wasStack=false;
    int modelFade=0;
    float beforeModel[2]{};
    float attackVelocity = 0, noteRandom = 0, liftVelocity = 0;
    VelocityAccent accent;
    float rippleOffset = 0, previousRippleOffset = 0;
    float stereoNote = -1.f;
    double lfoOrigin = 0;
    uint64_t lfoOnsetFrame = 0;
    std::array<ModValues, 2> modulation{};
    bool freshMod = true;
    int expressionNote = -1;

    double curvedPitchAt(double frames) const noexcept
    {
        const auto fraction = frames / glideDuration;
        const auto progress = fraction / (fraction + (1. - fraction) * glideShape);
        return glideStart * std::exp2(glideDistance * progress);
    }
};
struct DeadStrike
{
    struct Band
    {
        vectorFilter::StateVariable state;
        float a1 = 1.f, a2 = 0.f, a3 = 0.f;
        static constexpr float damping = 1.48f;
        void tune(double hz, double rate)
        {
            const auto g = float(std::tan(juce::MathConstants<double>::pi * std::min(hz / rate, .38)));
            a1 = 1.f / (1.f + g * (g + damping));
            a2 = g * a1;
            a3 = g * a2;
        }
        float next(float input) noexcept { return state.next(input, a1, a2, a3, damping, 1); }
    };

    void start(int origin, float velocity, float color, float gain, float ms, double sampleRate,
               uint32_t seed)
    {
        *this = {};
        channel = origin;
        random = seed == 0 ? 1u : seed;
        remaining = duration = std::max(1, juce::roundToInt(.001 * ms * sampleRate));
        attack = std::max(1, juce::roundToInt(.0006 * sampleRate));
        weight = gain * velocity * (.42f + .58f * velocity);
        contactAmount = .22f + .62f * color;
        body.tune(360. + 180. * color, sampleRate);
        contact.tune(1330. + 2970. * color, sampleRate);
    }
    float next() noexcept
    {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        const auto noise = float(random >> 8) * (2.f / 16777215.f) - 1.f;
        const int age = duration - remaining;
        const float fade = std::min(1.f, float(age + 1) / float(attack));
        const auto life = float(--remaining) / float(duration);
        const auto bodyTone = body.next(noise);
        const auto click = contact.next(noise);
        const auto mix = contactAmount * (.56f + .44f * life);
        return weight * fade * life * life * life * (bodyTone + mix * (click - bodyTone));
    }

    Band body, contact;
    uint32_t random = 1;
    int channel = 0, remaining = 0, duration = 0, attack = 1;
    float weight = 0.f, contactAmount = 0.f;
};
struct OscSettings
{
    int shape = 0, count = 1;
    float ratio[8]{}, left[8]{}, right[8]{};
    float level = 0.f, width = 0.f;
    float centreRatio = 1.f;
    float pulseWidth = .5f, pwmDepth = 0.f, sawBlend = 0.f;

    float position(int lane) const noexcept
    {
        return count == 1 ? 0.f : 2.f * lane / (count - 1) - 1.f;
    }
    void gains(float levelPercent, float widthPercent, float* l, float* r) const noexcept
    {
        const float gain = .42f * levelPercent * .01f / std::sqrt(float(count));
        for (int lane = 0; lane < count; ++lane)
        {
            const float pan = position(lane) * widthPercent * .01f;
            l[lane] = gain * std::sqrt(.5f * (1.f - pan));
            r[lane] = gain * std::sqrt(.5f * (1.f + pan));
        }
    }
};
struct LayerControls
{
    OscSettings osc[2];
    EnvelopeRates amp{}, filter{};
    float baseCutoff = 1000, damping = 1.4f, envelope = 0, level = 1;
    float filterKeyTrack = 0.f;
    float filterDrive = 0.f;
    float velocityDrive = 0.f;
    float filterPoleMorph = 0.f;
    float envelopeVelocity = legacyFilterEnvelopeVelocity;
    float decayVelocity = 0.f;
    float sawSpacing = 0.f, sawContour = 0.f;
    float driftCents = 0.f;
    double scatter = 0.;
    int filterType = 0;
    bool filterBypassed = false, steep = false;
    float syncMix = 0.f, syncPitch = 0.f;
    float noise = 0.f, noiseColour = .30f;
    std::array<float, 8> syncMaster{};
};
struct RippleSettings
{
    float amount = 0, depth = 0;
    float mix = 0, width = 0, cutoffA = 0, cutoffB = 0, levelB = 0;

    float blendAt(float value) const { return value == 0.f ? mix : mix + value * (92.f - mix); }
    float widthAt(float value) const { return value == 0.f ? width : width + value * (100.f - width); }
    float levelAt(float value) const { return levelB + .55f * value * (1.f - levelB); }

    static float cutoffAt(float hz, float octaves, float value)
    {
        return std::min(20000.f, hz * std::exp2(octaves * value));
    }
};
struct Controls : LayerControls
{
    vectorStack::Controls stack;
    vectorStack::HarmonySource harmonySource = vectorStack::HarmonySource::off;
    float harmonyDepth = 0.f;
    RippleSettings ripple;
    LayerControls second;
    struct Route
    {
        int slot = 0, source = 0, layer = 0, target = 0;
        float depth = 0;
        vectorMod::SourceShape shape = vectorMod::SourceShape::original;
    };
    std::array<Route, vectorMod::slots> routes{};
    std::array<float, vectorMod::macros> macros{};
    int routeCount = 0, lfoShape = 0;
    bool usesSecondEnvelope = false, usesVoiceLfo = false, usesPulseLfo = false;
    float voiceLfoHz = 2;
    float voiceFadeSamples = 0.f;
    int lfoDivision = 0, voiceDivision = 0;
    double voicePhaseCycles = 0.;
    bool voiceGrid = false;
    float lfoHz = 1, vibrato = 0, sweep = 0;
    float lfoSkew = 0.f;
    float time = 250, feedback = 0, wet = 0, volume = .5f;
    float keyWidthDepth = 0.f, keyWidthPivot = 48.f;
    float bassAnchor = 0.f;
    int playingMode = polyphonic, priority = lastPlayed, order = arpOff, octaves = 1;
    LegatoAttack legatoAttack = holdEnvelopes;
    int strikeKey = 12;
    float strikeMs = 32.f, strikeColor = .42f, strikeGain = 0.f;
    bool deadNotes = false;
    bool latch = false, alwaysGlide = false, extendedBandwidth = false;
    double glideMs = 0, glideBend = 0, division = .25, gate = .72, swing = 0, wheelVibrato = 35, wheelSweep = 5;
    float accentThreshold = 80.f / 127.f;
    float accentDecay = 0.f, cutoffAccent = 0.f;
    struct ArpStep
    {
        float accent = 1.f;
        double gate = 1.;
        bool rest = false;
    };
    std::array<ArpStep, VectorSynth::arpPatternSteps> steps{};
    bool usesStepPattern = false;
    bool usesAccent() const noexcept { return velocityDrive != 0.f || second.velocityDrive != 0.f || cutoffAccent != 0.f; }
    void setRippleAmount(float amount)
    {
        ripple.amount = amount;
        if (!stack.enabled) return;
        stack.mix = ripple.blendAt(amount) * .01f;
        const auto width = ripple.widthAt(amount);
        if (stack.width != width)
            stack.setWidth(width);

        // Boost the base by the same interval as the added LFO excursion.
        // Its trough retains the rounded bass while its crest opens the saw.
        baseCutoff = amount > 0.f ? RippleSettings::cutoffAt(ripple.cutoffA, 3.f, amount) : ripple.cutoffA;
        second.baseCutoff = amount > 0.f ? RippleSettings::cutoffAt(ripple.cutoffB, 1.6f, amount) : ripple.cutoffB;
        second.level = amount > 0.f ? ripple.levelAt(amount) : ripple.levelB;
    }
    float rippleSweep() const noexcept { return stack.enabled ? 36.f * ripple.amount : 0.f; }
    void update(const Values &v, double rate, float amount)
    {
        keyWidthDepth = v[stereoKeyTrack] * .01f;
        keyWidthPivot = v[stereoKeyPivot];
        bassAnchor = v[classicBassAnchor] * .01f;
        ripple = {amount, v[rippleWheelDepth] * .01f, v[stackMix], v[stackWidth], v[cutoff], v[layerBCutoff],
                  v[gainLayerB] * .01f};
        stack.enabled=v[voiceModel]>.5f;
        harmonySource = vectorStack::HarmonySource(roundToInt(v[stackHarmonySource]));
        harmonyDepth = harmonySource == vectorStack::HarmonySource::off ? 0.f : v[stackHarmonyDepth] * .01f;
        syncMix = v[oscBSyncMix] * .01f;
        syncPitch = v[oscBSyncPitch];
        const auto masterTranspose = std::exp2((v[aTune] - v[bTune]) / 12.f);
        if (stack.enabled)
        {
            stack.set(ripple.blendAt(amount), v[stackDetune], ripple.widthAt(amount), v[stackPhase],
                      v[stackSub], v[stackPM], roundToInt(v[stackRatio]), v[stackDrive], v[stackDetuneCurve]);
            stack.subDirect = v[stackSubDirect] * .01f;
            stack.subOctave = v[stackSubOctave] >= .5f ? 1.f : 0.f;
            stack.subFadeInMs = v[stackSubFadeIn];
            stack.subStartDegrees = v[stackSubStartPhase];
            stack.wingFadeInMs = v[stackWingFadeIn];
            const auto cutHz = std::min(double(v[stackToneLowCut]), .46 * rate);
            stack.toneLowCutPole = cutHz > 0. ? float(std::tan(MathConstants<double>::pi * cutHz /
                                                             (rate * vectorStack::oversamplingFactor(rate)))) : 0.f;
            stack.setHarmony(v[stackHarmonyMix], roundToInt(v[stackWingIntervals]), harmonyDepth > 0.f);
        }
        routeCount = 0;
        usesSecondEnvelope = usesVoiceLfo = usesPulseLfo = false;
        lfoDivision = roundToInt(v[globalSync]);
        voiceDivision = roundToInt(v[perNoteSync]);
        voiceLfoHz = v[voiceLfoRate];
        voiceFadeSamples = float(v[voiceLfoFadeIn] * .001 * rate);
        voicePhaseCycles = double(v[voicePhase]) / 360.;
        voiceGrid = v[voiceAnchor] >= .5f;
        lfoShape = roundToInt(v[voiceLfoWave]);
        for (size_t i = 0; i < macros.size(); ++i)
            macros[i] = vectorMod::macroResponse(v[firstMacro + i] * .01f, v[firstMacroCurve + i]);
        for (int i = 0; i < vectorMod::slots; ++i)
        {
            const int field = firstRoute + 3 * i;
            const int macro = roundToInt(v[size_t(firstMacroRoute + i)]);
            const int source = macro != 0 ? vectorMod::sourceCount + macro - 1 : roundToInt(v[size_t(field)]);
            const int target = roundToInt(v[size_t(field + 1)]);
            const float depth = .01f * v[size_t(field + 2)];
            if (source && std::abs(depth) > 1.e-6f)
            {
                const int oscillator = roundToInt(v[size_t(firstOscillatorRoute + i)]) - 1;
                const auto shape = vectorMod::isBipolarSource(source)
                    ? static_cast<vectorMod::SourceShape>(roundToInt(v[size_t(firstRouteShape + i)]))
                    : vectorMod::SourceShape::original;
                if (oscillator >= 0)
                    routes[size_t(routeCount++)] = {i, source, oscillator / vectorMod::oscillatorTargetCount,
                        vectorMod::targetCount + oscillator % vectorMod::oscillatorTargetCount, depth, shape};
                else
                    routes[size_t(routeCount++)] = {i, source, target / vectorMod::targetCount,
                                                   target % vectorMod::targetCount, depth, shape};
                usesSecondEnvelope |= source == vectorMod::ampB || source == vectorMod::filterB;
                usesVoiceLfo |= source == vectorMod::lfo2;
            }
        }
        for (int o = 0; o < 4; ++o)
        {
            auto &s = o < 2 ? osc[o] : second.osc[o - 2];
            int start = o < 2 ? o * 6 : cShape + (o - 2) * 6;
            s.shape = jlimit(0, 3, roundToInt(v[(size_t)start]));
            const float width = v[(size_t)(aPulseWidth + o * 2)];
            const float depth = v[(size_t)(aPwmDepth + o * 2)];
            s.pulseWidth = std::abs(width - 50.f) < .001f ? .5f : .01f * width;
            s.pwmDepth = std::abs(depth) < .001f ? 0.f : .01f * depth;
            s.sawBlend = v[size_t(aSawBlend + o)] * .01f;
            usesPulseLfo |= s.shape == 1 && s.pwmDepth != 0.f;
            const int extra = o == 0 ? roundToInt(v[aExtra]) : o == 1 ? roundToInt(v[bExtra]) : 0;
            s.count = jlimit(1, 8, roundToInt(v[(size_t)start + 3]) + extra);
            s.level = v[(size_t)start + 2];
            s.width = v[(size_t)start + 5];
            s.centreRatio = std::exp2(v[size_t(start + 1)] / 12.f);
            s.gains(s.level, s.width, s.left, s.right);
            for (int lane = 0; lane < s.count; ++lane)
            {
                const float spread = s.position(lane);
                s.ratio[lane] = std::exp2((v[(size_t)start + 1] + spread * v[(size_t)start + 4] * .01f) / 12.f);
                if (o == 1) syncMaster[size_t(lane)] = s.ratio[lane] * masterTranspose;
            }
        }
        auto envelopeRates = [&](int id) {
            const auto decayLog = -6.908 * 1000. / (v[(size_t)id + 1] * rate);
            return EnvelopeRates{(float)(1000. / (v[(size_t)id] * rate)),
                                 (float)std::exp(decayLog),
                                 v[(size_t)id + 2] * .01f,
                                 (float)std::exp(-9.03 * 1000. / (v[(size_t)id + 3] * rate)), decayLog};
        };
        level = v[gainLayerA] * .01f;
        second.level = v[gainLayerB] * .01f;
        noise = v[layerANoise] * .0022f;
        second.noise = v[layerBNoise] * .0022f;
        noiseColour = v[layerANoiseColour] * .01f;
        second.noiseColour = v[layerBNoiseColour] * .01f;
        filterBypassed = v[bypassFilterA] > .5f;
        second.filterBypassed = v[bypassFilterB] > .5f;
        steep = v[filterSlopeA] > .5f;
        second.steep = v[filterSlopeB] > .5f;
        filterPoleMorph = v[filterPoleMorphA] * .01f;
        second.filterPoleMorph = v[filterPoleMorphB] * .01f;
        filterKeyTrack = v[filterKeyTrackA] * .01f;
        second.filterKeyTrack = v[filterKeyTrackB] * .01f;
        driftCents = v[pitchDriftA];
        second.driftCents = v[pitchDriftB];
        scatter = stack.enabled ? 0. : v[phaseScatterA] * .01;
        second.scatter = v[phaseScatterB] * .01;
        filterDrive = Decibels::decibelsToGain(v[filterDriveA]) - 1.f;
        second.filterDrive = Decibels::decibelsToGain(v[filterDriveB]) - 1.f;
        velocityDrive = std::abs(v[velocityDriveA]) >= .05f ? v[velocityDriveA] : 0.f;
        second.velocityDrive = std::abs(v[velocityDriveB]) >= .05f ? v[velocityDriveB] : 0.f;
        cutoffAccent = v[velocityCutoffA];
        accentThreshold = v[velocityDriveThreshold] / 127.f;
        if (usesAccent())
            accentDecay = float(std::exp(-2302.585092994046 / (v[velocityDriveDecay] * rate)));
        envelopeVelocity = v[filterEnvVelocityA];
        second.envelopeVelocity = v[filterEnvVelocityB];
        // The neutral value must always bypass velocity scaling, including after state and host round trips.
        decayVelocity = std::abs(v[filterDecayVelocityA]) >= .005f ? v[filterDecayVelocityA] : 0.f;
        second.decayVelocity = std::abs(v[filterDecayVelocityB]) >= .005f ? v[filterDecayVelocityB] : 0.f;
        sawSpacing = v[sawSpacingA];
        sawContour = v[sawContourA];
        second.sawSpacing = v[sawSpacingB];
        second.sawContour = v[sawContourB];
        extendedBandwidth = v[bandwidth] > .5f;
        second.amp = envelopeRates(layerBAmpA);
        second.filter = envelopeRates(layerBFilterA);
        second.filterType = roundToInt(v[layerBMode]);
        second.baseCutoff = v[layerBCutoff];
        second.damping = 2.f * std::exp2(-4.3f * v[layerBResonance] * .01f);
        second.envelope = v[layerBAmount];
        amp = envelopeRates(ampA);
        filter = envelopeRates(filterA);
        filterType = roundToInt(v[mode]);
        baseCutoff = v[cutoff];
        damping = 2.f * std::exp2(-4.3f * v[resonance] * .01f);
        envelope = v[envAmount];
        lfoHz = v[lfoRate];
        vibrato = v[lfoPitch];
        sweep = v[lfoFilter];
        lfoSkew = v[lfoContour] * .01f;
        setRippleAmount(amount);
        time = v[delayTime];
        wet = v[delayMix] * .01f;
        feedback = v[delayFeedback] * .01f;
        volume = Decibels::decibelsToGain(v[output]);
        playingMode = roundToInt(v[voiceMode]);
        priority = roundToInt(v[notePriority]);
        glideMs = v[glideTime];
        glideBend = v[glideCurve];
        legatoAttack = LegatoAttack(roundToInt(v[legatoRetrigger]));
        deadNotes = v[deadNoteMode] > .5f;
        strikeKey = roundToInt(v[deadNoteKey]);
        strikeMs = v[deadNoteDecay];
        strikeColor = v[deadNoteColor] * .01f;
        if (deadNotes) strikeGain = Decibels::decibelsToGain(v[deadNoteLevel]);
        alwaysGlide = v[glideMode] > .5f;
        order = roundToInt(v[arpMode]);
        octaves = roundToInt(v[arpOctaves]);
        latch = v[arpLatch] > .5f;
        constexpr double divisions[]{1., .5, 1. / 3., .25, 1. / 6., .125, .75};
        division = divisions[roundToInt(v[arpRate])];
        gate = v[arpGate] * .01;
        swing = (v[arpSwing] - 50.) / 50.;
        usesStepPattern = order != arpOff && v[arpStepPattern] > .5f;
        if (usesStepPattern)
            for (size_t i = 0; i < steps.size(); ++i)
            {
                const size_t field = firstArpStep + 3 * i;
                steps[i] = {v[field + stepAccent] * .01f, v[field + stepGate] * .01, v[field + stepRest] > .5f};
            }
        wheelVibrato = v[wheelPitch];
        wheelSweep = v[wheelFilter];
    }
};
// Interpolate bounded control-rate octave offsets. This table is prepared with
// the processor, before its audio thread starts. The step is 1/256 octave.
struct OctaveTable
{
    std::array<float, 256 * 10 + 1> values;
    OctaveTable()
    {
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = std::exp2(float(i) / 256.f - 5.f);
    }
    float read(float x) const noexcept
    {
        const float pos = std::clamp((x + 5.f) * 256.f, 0.f, float(values.size() - 1));
        const int i = std::min(int(pos), int(values.size()) - 2);
        return values[size_t(i)] + (pos - i) * (values[size_t(i + 1)] - values[size_t(i)]);
    }
};
float ceiling(float x)
{
    const auto mag = std::abs(x);
    return mag <= .8f ? x : std::copysign(.8f + .2f * std::tanh((mag - .8f) * 5.f), x);
}
} // namespace

struct VectorSynth::Dsp
{
    const Wavetables &waves = Wavetables::get();
    const vectorSync::TableBank* syncTables = nullptr;
    OctaveTable modRatios;
    std::array<std::atomic<float> *, numParams> raw{};
    Values values = defaults(), audible = defaults(), morphFrom = defaults(), morphTo = defaults();
    vectorMorph::Store corners;
    CriticalSection comparisonWriters;
    VectorSynth::MacroNames macroLabels;
    unsigned macroLabelRevision = 0;
    std::atomic<int> comparisonSlot{0};
    std::optional<ComparisonPatch> parkedComparison;
    vectorMorph::Bank audioCorners;
    unsigned cornerRevision=~0u;
    int morphFrames=0,morphElapsed=0,morphCountdown=0;
    Controls controls;
    std::array<Voice, 16> voices{};
    std::array<Voice, 16> outgoingVoices{};
    int modeFadeFrames = 0, modeFadeRemaining = 0;
    bool fadingVoices = false;
    std::array<float, 2> lastPitchedSample{}, modeFadeAnchor{};
    std::array<DeadStrike, 8> strikes{};
    std::array<std::array<uint32_t, 128>, 17> deadHeld{};
    uint64_t strikeNoteCount = 0;
    uint32_t strikeSerial = 0;
    int soundingStrikes = 0;
    std::array<bool, 17> sustain{}, pedals{}, sostenutoPedals{};
    std::array<int, 17> manager{};
    std::array<int, 2> members{};
    std::array<double, 17> bends{}, wheels{};
    struct Expression
    {
        float pressure = 0, slide = 0, bend = 0;
        int rpnMsb = 127, rpnLsb = 127, bendSemitones = 2, bendCents = 0;
        std::array<float, 128> poly{};
    };
    std::array<Expression, 17> expression{};
    std::array<float, 17> modSlew{};
    int modulationTail = 0;
    std::atomic<bool> showRoutes{false};
    bool measureRoutes = false;
    std::array<float, vectorMod::slots> blockRoute{};
    std::array<std::atomic<float>, vectorMod::slots> routePeaks{};
    // Physical keys, pedal-held notes and latch memory are separate from generated voices. This keeps
    // the arp gate independent of sustain and preserves key order when a voice is stolen.
    struct InputKey
    {
        int channel = 0, note = 0, presses = 0;
        float velocity = 0;
        uint64_t order = 0;
        float releaseVelocity=0;
        uint32_t sostenutoOwners=0;
    };
    struct ArpNote
    {
        int channel = 0, note = 0, octave = 0;
        float velocity = 0;
        uint64_t order = 0;
    };
    std::array<InputKey, 128> chord{};
    std::array<ArpNote, 512> pattern{};
    int keyCount = 0, patternSize = 0;
    uint64_t keyOrder = 0, sequenceIndex = 0, activeArpAge = 0;
    Voice *arpVoice = nullptr;
    VectorSynth::ArpTrace* arpTrace = nullptr;
    std::optional<VectorSynth::ArpEvent> tracedNote;
    std::int64_t traceBlockFrame = 0, traceFrame = 0;
    double monoMemory = 0, nextStepBeat = 0, gateEnd = 0, clockOrigin = 0, gridAnchor = 0;
    int64_t nextTick = 0;
    bool dirtyChord = true, clockStarted = false, rejoinGrid = false;
    bool activePatternGate = false;
    double activeGate = 1.;
    vectorClock::Clock transport;
    std::atomic<int> publishedStep{-1}, publishedNote{-1}, publishedLift{-1};
    std::atomic<float> publishedTempo{120.f};
    uint64_t serial = 0, elapsedSamples=0;
    double rate = 48000., lfo = 0., voiceLfoClock = 0.;
    double requestedVoicePhase = 0.;
    int outgoingLfoDivision = 0;
    std::optional<int> pendingLfoDivision;
    std::optional<double> outgoingLfoLevel;
    juce::SmoothedValue<double> lfoDivisionFade;
    juce::SmoothedValue<double> phaseOffset;
    juce::SmoothedValue<float> gridMix, globalContour, voiceFade, cutoffLfoDepth, rippleAmount;
    bool voiceTimingPrimed = false;
    float smoothedCutoff = 2650, secondCutoff = 2850, smoothFactor = .02f;
    float pulseSmoothing = .005f;
    float sawSmoothing = .0025f, sawSpacingStep = .24f;
    float noisePole = .17f, noiseMakeup = 3.3f;
    juce::SmoothedValue<float> layerLevel[2], filterWet[2], filterSteep[2], filterMorph[2], filterDrive[2];
    juce::SmoothedValue<float> accentDrive[2], accentCutoff;
    juce::SmoothedValue<float> filterVelocity[2];
    juce::SmoothedValue<float> monitorLayer[2], monitorMono;
    juce::SmoothedValue<float> stereoDepth, stereoPivot, bassAnchor;
    std::atomic<unsigned> editorMonitor{0};
    juce::SmoothedValue<float> volume, mix, feedback, tap;
    juce::AudioBuffer<float> delay;
    int delayWrite = 0;
    float feedbackTone[2]{}, feedbackPole = .4f;
    struct KeyEvent
    {
        int note;
        bool down;
        float velocity;
    };
    std::array<KeyEvent, 256> guiEvents{};
    juce::AbstractFifo fifo{(int)guiEvents.size()};
    std::atomic<bool> keyboardPanic{false};
    std::array<std::atomic<uint64_t>, 2> keys{};
    std::atomic<int> active{0};
    std::atomic<float> peaks[2]{};
    std::atomic<float> publishedRippleOffset{0.f};

    void reset()
    {
        voices.fill({});
        modeFadeRemaining = 0;
        fadingVoices = false;
        lastPitchedSample.fill(0.f);
        clearDeadNotes();
        sustain.fill(false);
        pedals.fill(false);sostenutoPedals.fill(false);
        manager.fill(-1);
        members.fill(0);
        bends.fill(1.);
        wheels.fill(0.);
        expression.fill({});
        modulationTail = 0;
        serial = 0;
        keyCount = patternSize = 0;
        keyOrder = 0;
        dirtyChord = true;
        resetPattern();
        transport = {};
        gridAnchor = monoMemory = 0;
        lfo = voiceLfoClock = 0.;elapsedSamples=0;
        pendingLfoDivision.reset();
        outgoingLfoLevel.reset();
        lfoDivisionFade.setCurrentAndTargetValue(1.);
        requestedVoicePhase = controls.voicePhaseCycles;
        phaseOffset.setCurrentAndTargetValue(requestedVoicePhase);
        gridMix.setCurrentAndTargetValue(0.f);
        globalContour.setCurrentAndTargetValue(controls.lfoSkew);
        cutoffLfoDepth.setCurrentAndTargetValue(controls.sweep);
        rippleAmount.setCurrentAndTargetValue(audible[rippleSaw] * .01f);
        controls.setRippleAmount(rippleAmount.getCurrentValue());
        voiceFade.setCurrentAndTargetValue(controls.voiceFadeSamples);
        voiceTimingPrimed = false;
        delay.clear();
        delayWrite = 0;
        feedbackTone[0] = feedbackTone[1] = 0.f;
        smoothedCutoff = controls.baseCutoff;
        secondCutoff = controls.second.baseCutoff;
        filterWet[0].setCurrentAndTargetValue(controls.filterBypassed ? 0.f : 1.f);
        filterWet[1].setCurrentAndTargetValue(controls.second.filterBypassed ? 0.f : 1.f);
        filterSteep[0].setCurrentAndTargetValue(controls.steep ? 1.f : 0.f);
        filterSteep[1].setCurrentAndTargetValue(controls.second.steep ? 1.f : 0.f);
        filterMorph[0].setCurrentAndTargetValue(controls.filterPoleMorph);
        filterMorph[1].setCurrentAndTargetValue(controls.second.filterPoleMorph);
        filterDrive[0].setCurrentAndTargetValue(controls.filterDrive);
        filterDrive[1].setCurrentAndTargetValue(controls.second.filterDrive);
        accentDrive[0].setCurrentAndTargetValue(controls.velocityDrive);
        accentDrive[1].setCurrentAndTargetValue(controls.second.velocityDrive);
        accentCutoff.setCurrentAndTargetValue(controls.cutoffAccent);
        filterVelocity[0].setCurrentAndTargetValue(controls.envelopeVelocity);
        filterVelocity[1].setCurrentAndTargetValue(controls.second.envelopeVelocity);
        stereoDepth.setCurrentAndTargetValue(controls.keyWidthDepth);
        stereoPivot.setCurrentAndTargetValue(controls.keyWidthPivot);
        bassAnchor.setCurrentAndTargetValue(controls.bassAnchor);
        layerLevel[0].setCurrentAndTargetValue(controls.level);
        layerLevel[1].setCurrentAndTargetValue(controls.second.level);
        updateMonitoring(0, true);
        volume.setCurrentAndTargetValue(controls.volume);
        mix.setCurrentAndTargetValue(controls.wet);
        feedback.setCurrentAndTargetValue(controls.feedback);
        tap.setCurrentAndTargetValue((float)(controls.time * .001 * rate));
        keys[0].store(0);
        keys[1].store(0);
        active.store(0);
        peaks[0].store(0);
        peaks[1].store(0);
        publishedRippleOffset.store(0.f, std::memory_order_relaxed);
        for (auto &activity : routePeaks)
            activity.store(0.f, std::memory_order_relaxed);
        const auto read = fifo.read(fifo.getNumReady());
    }
    void updateMonitoring(unsigned request, bool immediate) noexcept
    {
        const auto solo = VectorSynth::MonitorLayer(request & 3u);
        const auto set = [immediate](juce::SmoothedValue<float>& value, float target) {
            if (immediate) value.setCurrentAndTargetValue(target);
            else value.setTargetValue(target);
        };
        set(monitorLayer[0], solo == VectorSynth::MonitorLayer::layerB ? 0.f : 1.f);
        set(monitorLayer[1], solo == VectorSynth::MonitorLayer::layerA ? 0.f : 1.f);
        set(monitorMono, (request & 4u) != 0 ? 1.f : 0.f);
    }
    Values currentValues() const
    {
        Values result;
        for (size_t i = 0; i < result.size(); ++i)
        {
            const auto v = raw[i]->load(std::memory_order_relaxed);
            result[i] =
                std::isfinite(v) ? juce::jlimit(parameters[i].low, parameters[i].high, v) : parameters[i].initial;
        }
        return result;
    }
    VectorSynth::MacroNames macroNamesFor(unsigned currentRevision, int factoryProgram) const
    {
        // A factory program change invalidates custom text by advancing its existing
        // revision. Program changes never acquire a lock just to clear macro names.
        return (currentRevision & 1u) == 0 && macroLabelRevision == currentRevision
            ? macroLabels : factoryMacroNames(factoryProgram);
    }
    ComparisonPatch captureComparison(VectorSynth &synth) const
    {
        ComparisonPatch patch;
        patch.program = synth.currentFactoryProgram();
        for (int i = 0; i < numParams; ++i)
            patch.normalised[size_t(i)] = synth.state.getParameter(parameters[i].id)->getValue();
        patch.bank = corners.copy();
        patch.labels = corners.labels();
        patch.macroNames = macroNamesFor(synth.programRevision.load(std::memory_order_acquire), patch.program);
        return patch;
    }
    void readParameters(const std::atomic<unsigned> &revision)
    {
        const auto before=revision.load(std::memory_order_acquire);
        if(before&1u)return;
        vectorMorph::Bank changed;
        auto seen=cornerRevision;
        const bool cornersChanged=corners.read(changed,seen);
        const auto next=currentValues();
        if(revision.load(std::memory_order_acquire)!=before || (!cornersChanged && next==values))return;
        const bool wasMorphed=audioCorners.mask && values[morphMix]>0.f;
        if(cornersChanged){audioCorners=changed;cornerRevision=seen;}
        values=next;
        auto target=blendTimbre(values,audioCorners);
        bool move=false;
        for(auto field:timbreFields)move|=target[field]!=morphTo[field];
        if(move && (wasMorphed || (audioCorners.mask && values[morphMix]>0.f) || morphFrames>0))
        {
            morphFrom=audible;
            morphFrames=std::max(1,int(std::round(.012*rate)));
            morphElapsed=morphCountdown=0;
        }
        morphTo=target;
        if(morphFrames>0)for(auto field:timbreFields)target[field]=audible[field];
        applyControls(target);
    }
    void stepMorph()
    {
        if(!morphFrames || morphCountdown>0)return;
        const float t=std::min(1.f,float(morphElapsed)/float(morphFrames));
        auto v=morphTo;
        if(t<1.f)
        {
            for(auto field:timbreFields)v[field]=morphFrom[field]+t*(morphTo[field]-morphFrom[field]);
            morphCountdown=std::min(16,morphFrames-morphElapsed);
        }
        else morphFrames=0;
        applyControls(v);
    }
    void applyControls(const Values& next)
    {
        const auto previous = controls;
        audible = next;
        const bool sounding = active.load(std::memory_order_relaxed) > 0;
        const auto wantedRipple = audible[rippleSaw] * .01f;
        // Small writes already form a continuous automation curve on the control clock.
        // Slew a step of one percentage point or more, and keep slewing through retargets.
        const bool rippleStep = std::abs(wantedRipple - rippleAmount.getTargetValue()) >= .01f;
        if (sounding && previous.stack.enabled && audible[voiceModel] > .5f && (rippleStep || rippleAmount.isSmoothing()))
            rippleAmount.setTargetValue(wantedRipple);
        else
            rippleAmount.setCurrentAndTargetValue(wantedRipple);
        controls.update(audible, rate, rippleAmount.getCurrentValue());
        if (previous.lfoDivision != controls.lfoDivision)
        {
            if (active.load(std::memory_order_relaxed) > 0)
            {
                if (!pendingLfoDivision)
                    pendingLfoDivision = previous.lfoDivision;
            }
            else
            {
                pendingLfoDivision.reset();
                outgoingLfoLevel.reset();
                lfoDivisionFade.setCurrentAndTargetValue(1.);
            }
        }
        if (previous.routeCount && !controls.routeCount)
            modulationTail = int(std::ceil(rate * .06));
        const bool switching =
            previous.playingMode != controls.playingMode || (previous.order == 0) != (controls.order == 0);
        if (previous.latch && !controls.latch)
            pruneChord();
        if (switching)
        {
            endArpTrace();
            if (modeFadeRemaining > 0)
            {
                // Fast consecutive edits can arrive during a crossfade. Continue from the
                // last stereo mix without retaining an unbounded number of old voice banks.
                modeFadeAnchor = lastPitchedSample;
                fadingVoices = false;
            }
            else
            {
                fadingVoices = std::any_of(voices.begin(), voices.end(), [](const auto& voice) { return voice.note >= 0; });
                if (fadingVoices) outgoingVoices = voices;
            }
            if (fadingVoices || modeFadeRemaining > 0)
                modeFadeRemaining = modeFadeFrames;
            voices.fill({});
            resetPattern();
            monoMemory = 0;
            pruneChord();
            if (!controls.order)
            {
                if (controls.playingMode)
                    refreshMono(false);
                else
                    for (int i = 0; i < keyCount; ++i)
                    {
                        auto &k = chord[(size_t)i];
                        auto &v = voiceOn(k.channel, k.note, k.velocity);
                        v.held = k.presses > 0;
                        v.sostenutoOwners = k.sostenutoOwners;
                        if (!v.held) v.liftVelocity = k.releaseVelocity;
                    }
            }
        }
        else if (previous.order != controls.order || previous.division != controls.division ||
                 previous.swing != controls.swing)
        {
            finishArpNote();
            resetPattern();
        }
        else if (!controls.order && controls.playingMode && previous.priority != controls.priority)
            refreshMono(false);
        dirtyChord = true;
        filterWet[0].setTargetValue(controls.filterBypassed ? 0.f : 1.f);
        filterWet[1].setTargetValue(controls.second.filterBypassed ? 0.f : 1.f);
        const auto updateLiveControl = [sounding](auto& control, float target) {
            if (sounding) control.setTargetValue(target);
            else control.setCurrentAndTargetValue(target);
        };
        updateLiveControl(filterSteep[0], controls.steep ? 1.f : 0.f);
        updateLiveControl(filterSteep[1], controls.second.steep ? 1.f : 0.f);
        updateLiveControl(filterMorph[0], controls.filterPoleMorph);
        updateLiveControl(filterMorph[1], controls.second.filterPoleMorph);
        updateLiveControl(stereoDepth, controls.keyWidthDepth);
        updateLiveControl(stereoPivot, controls.keyWidthPivot);
        updateLiveControl(bassAnchor, controls.bassAnchor);
        updateLiveControl(globalContour, controls.lfoSkew);
        updateLiveControl(cutoffLfoDepth, controls.sweep);
        filterDrive[0].setTargetValue(controls.filterDrive);
        filterDrive[1].setTargetValue(controls.second.filterDrive);
        accentDrive[0].setTargetValue(controls.velocityDrive);
        accentDrive[1].setTargetValue(controls.second.velocityDrive);
        accentCutoff.setTargetValue(controls.cutoffAccent);
        filterVelocity[0].setTargetValue(controls.envelopeVelocity);
        filterVelocity[1].setTargetValue(controls.second.envelopeVelocity);
        layerLevel[0].setTargetValue(controls.level);
        layerLevel[1].setTargetValue(controls.second.level);
        volume.setTargetValue(controls.volume);
        mix.setTargetValue(controls.wet);
        feedback.setTargetValue(controls.feedback);
        tap.setTargetValue((float)(controls.time * .001 * rate));
    }
    double wheelValue(int channel) const noexcept
    {
        const int master = manager[size_t(channel)];
        return std::min(1., wheels[size_t(channel)] + (master >= 0 ? wheels[size_t(master)] : 0.));
    }
    float rippleWheelOffset(double wheel) const noexcept
    {
        return std::min(1.f - controls.ripple.amount, controls.ripple.depth * float(wheel));
    }
    float harmonySignal(const Voice& voice, int master, double wheel) const noexcept
    {
        using Source = vectorStack::HarmonySource;
        const auto& e = expression[size_t(voice.channel)];
        switch (controls.harmonySource)
        {
            case Source::velocity: return voice.attackVelocity * voice.attackVelocity;
            case Source::pressure:
                return std::min(1.f, e.pressure + (master >= 0 ? expression[size_t(master)].pressure : 0.f));
            case Source::polyPressure: return e.poly[size_t(voice.expressionNote)];
            case Source::timbre: return e.slide;
            case Source::wheel: return float(wheel);
            case Source::off: return 0.f;
        }
        return 0.f;
    }
    void strikeAccent(Voice& voice, float velocity)
    {
        if (!controls.usesAccent()) return;
        const auto threshold = controls.accentThreshold;
        const auto weight = juce::jlimit(0.f, 1.f, (velocity - threshold) / (1.f - threshold));
        voice.accent.strike(weight, std::max(1, juce::roundToInt(.0015 * rate)), controls.accentDecay);
    }
    Voice &voiceOn(int channel, int note, float velocity, Voice *forced = nullptr, bool articulate = true)
    {
        // Search over pointers: std::array iterators are only raw pointers in libc++ and libstdc++.
        Voice *const first = voices.data(), *const last = first + voices.size();
        Voice *chosen = forced ? forced : std::find_if(first, last, [](const Voice &v) { return v.note < 0; });
        if (chosen == last)
            chosen = std::min_element(first, last, [&](const Voice &a, const Voice &b) {
                if (a.held != b.held)
                    return !a.held;
                if (!a.held)
                {
                    const float av =
                        std::max(a.amp.level * controls.level, a.second.amp.level * controls.second.level);
                    const float bv =
                        std::max(b.amp.level * controls.level, b.second.amp.level * controls.second.level);
                    if (av != bv)
                        return av < bv;
                }
                return a.age < b.age;
            });
        const auto lastL = chosen->previous[0], lastR = chosen->previous[1];
        *chosen = {};
        auto &v = *chosen;
        v.note = note;
        const auto keyDistance = float(note - filterKeyReference);
        v.filterKeyOffset = keyDistance * controls.filterKeyTrack;
        v.second.filterKeyOffset = keyDistance * controls.second.filterKeyTrack;
        v.channel = channel;
        v.age = ++serial;
        v.expressionNote = note;
        v.lfoOrigin = voiceLfoClock;
        v.lfoOnsetFrame = elapsedSamples;
        v.attackVelocity = velocity;
        if (articulate) strikeAccent(v, velocity);
        uint32_t hash = uint32_t(v.age) * 0x9e3779b9u + uint32_t(1031 * channel + note);
        hash ^= hash >> 16;
        hash *= 0x85ebca6bu;
        hash ^= hash >> 13;
        v.noise.start(hash ^ 0x76ca49bdu, controls.noise, controls.noiseColour);
        v.second.noise.start(hash ^ 0xf576adb7u, controls.second.noise, controls.second.noiseColour);
        v.pitchDrift.start(hash ^ 0xa947cf35u, rate, controls.driftCents);
        v.second.pitchDrift.start(hash ^ 0x4a38b187u, rate, controls.second.driftCents);
        v.noteRandom = float(hash >> 8) * (2.f / 16777215.f) - 1.f;
        v.held = true;
        v.velocity = velocity * (.32f + .68f * velocity);
        v.fundamental = v.targetFrequency = juce::MidiMessage::getMidiNoteInHertz(note);
        v.wasStack=controls.stack.enabled;
        if (v.wasStack)
        {
            v.stack.start(hash, elapsedSamples, v.fundamental, rate, controls.stack.phase,
                          controls.stack.subFadeInMs, controls.stack.subStartDegrees, controls.stack.wingFadeInMs);
            if (controls.ripple.depth > 0.f)
                v.previousRippleOffset = v.rippleOffset = rippleWheelOffset(wheelValue(channel));
        }
        v.amp.start();
        v.contour.strike(velocity);
        v.second.amp.start();
        v.second.contour.strike(velocity);
        v.stealTail[0] = lastL;
        v.stealTail[1] = lastR;
        for (int o = 0; o < 4; ++o)
        {
            auto& layer = o < 2 ? static_cast<VoiceLayer&>(v) : v.second;
            const auto scatter = o < 2 ? controls.scatter : controls.second.scatter;
            for (int i = 0; i < 8; ++i)
            {
                auto& lane = layer.osc[o % 2][i];
                lane.phase = 0x9e3779b9u * (uint32_t)i + 0x371381efu * (uint32_t)o;
                if (scatter > 0.)
                {
                    // Hash the voice and oscillator lane. The signed offset is centered on the fixed start phase.
                    auto seed = hash + 0x9e3779b9u * uint32_t(1 + 8 * o + i);
                    seed ^= seed >> 16;
                    seed *= 0x7feb352du;
                    seed ^= seed >> 15;
                    seed *= 0x846ca68bu;
                    seed ^= seed >> 16;
                    lane.phase += uint32_t(std::llround((double(seed) - 2147483648.) * scatter));
                }
            }
        }
        // The hard-sync table starts at the same phase as its master, including any scattered offset.
        for (size_t i = 0; i < v.syncLanes.size(); ++i)
            v.syncLanes[i].phase = v.osc[0][i].phase;
        return v;
    }
    void release(Voice &v)
    {
        auto exponent=[&](Param id){const float octaves=values[id]*v.liftVelocity;
            return octaves==0.f?1.f:std::exp2(-octaves);};
        const float amp=exponent(liftAmp), filter=exponent(liftFilter);
        v.amp.lift(amp);v.second.amp.lift(amp);v.contour.lift(filter);v.second.contour.lift(filter);
    }
    void polyOff(int channel, int note,float velocity)
    {
        Voice *oldest = nullptr;
        for (auto &v : voices)
            if (v.channel == channel && v.note == note && v.held && (!oldest || v.age < oldest->age))
                oldest = &v;
        if (oldest)
        {
            oldest->held = false;oldest->liftVelocity=velocity;
            if (!sustain[(size_t)channel] && oldest->sostenutoOwners==0)
                release(*oldest);
        }
    }
    void tracePosition(int offset) noexcept
    {
        if (arpTrace) traceFrame = traceBlockFrame + offset;
    }
    void endArpTrace()
    {
        if (!tracedNote) return;
        const auto note = *tracedNote;
        tracedNote.reset();
        const float velocity = arpVoice && arpVoice->age == activeArpAge ? arpVoice->liftVelocity : 0.f;
        arpTrace->arpEvent({traceFrame, note.pitch, note.channel, velocity, false});
    }
    void resetPattern()
    {
        endArpTrace();
        arpVoice = nullptr;
        activeArpAge = 0;
        sequenceIndex = 0;
        activePatternGate = false;
        clockStarted = false;
        rejoinGrid = false;
        publishedNote.store(-1, std::memory_order_relaxed);
        publishedStep.store(-1, std::memory_order_relaxed);
    }
    void finishArpNote()
    {
        endArpTrace();
        if (arpVoice && arpVoice->age == activeArpAge)
        {
            arpVoice->held = false;
            release(*arpVoice);
        }
        arpVoice = nullptr;
    }
    void pruneChord()
    {
        int write = 0;
        for (int i = 0; i < keyCount; ++i)
        {
            const auto &k = chord[(size_t)i];
            if (k.presses > 0 || k.sostenutoOwners!=0 || sustain[(size_t)k.channel] || (controls.order && controls.latch))
                chord[(size_t)write++] = k;
        }
        keyCount = write;
        dirtyChord = true;
    }
    InputKey *key(int channel, int note)
    {
        for (int i = 0; i < keyCount; ++i)
            if (chord[(size_t)i].channel == channel && chord[(size_t)i].note == note)
                return &chord[(size_t)i];
        return nullptr;
    }
    bool hasDeadNotes() const noexcept
    {
        return strikeNoteCount != 0 || soundingStrikes != 0;
    }
    void clearDeadNotes()
    {
        if (strikeNoteCount != 0) deadHeld = {};
        if (soundingStrikes != 0) strikes = {};
        strikeNoteCount = 0;
        soundingStrikes = 0;
        strikeSerial = 0;
    }
    void clearDeadChannel(int ch)
    {
        if (strikeNoteCount != 0)
            for (auto& notes : deadHeld[size_t(ch)])
            {
                strikeNoteCount -= notes;
                notes = 0;
            }
        if (soundingStrikes != 0)
            for (auto& strike : strikes)
                if (strike.channel == ch && strike.remaining > 0)
                {
                    strike.remaining = 0;
                    --soundingStrikes;
                }
    }
    bool strikeDeadNote(int ch, int note, float velocity)
    {
        auto& presses = deadHeld[size_t(ch)][size_t(note)];
        if (presses == 0)
        {
            if (!controls.deadNotes || note != controls.strikeKey) return false;
            // A key retains its original articulation until the last overlapping press lifts.
            if (const auto* pitched = key(ch, note); pitched && pitched->presses > 0) return false;
        }
        if (presses < std::numeric_limits<uint32_t>::max())
        {
            ++presses;
            ++strikeNoteCount;
        }
        if (controls.deadNotes)
        {
            const auto slot = std::min_element(strikes.begin(), strikes.end(), [](const auto& a, const auto& b) {
                return a.remaining < b.remaining;
            });
            if (slot->remaining == 0) ++soundingStrikes;
            // Keep the pitched voice serial and its deterministic phase/noise seeds independent.
            ++strikeSerial;
            const auto seed = 0x76ca49bdu ^ (strikeSerial * 0x9e3779b9u);
            slot->start(ch, velocity, controls.strikeColor, controls.strikeGain, controls.strikeMs, rate, seed);
        }
        return true;
    }
    Voice &monoOn(int channel, int note, float velocity, bool allowConnection, bool articulate = false)
    {
        auto &v = voices.front();
        const bool connected = allowConnection && v.note >= 0 && v.held;
        const bool retrigger = connected && controls.playingMode == legatoMono && articulate &&
                               controls.legatoAttack != holdEnvelopes;
        const bool accent = connected && controls.playingMode == legatoMono && articulate && controls.usesAccent();
        const bool retap = (retrigger || accent) && v.note == note && v.channel == channel;
        if (retap && !retrigger)
        {
            strikeAccent(v, velocity);
            return v;
        }
        const double start = v.note >= 0 ? v.fundamental : monoMemory;
        if (!connected || controls.playingMode == retriggerMono)
            voiceOn(channel, note, velocity, &v, articulate);
        else
        {
            v.note = note;
            v.channel = channel;
            v.expressionNote = note;
            v.attackVelocity = velocity;
            v.velocity = velocity * (.32f + .68f * velocity);
            v.liftVelocity=0;
            if (accent) strikeAccent(v, velocity);
            if (retrigger)
            {
                if (controls.legatoAttack == filterAttackOnly || controls.legatoAttack == bothAttacks)
                {
                    v.contour.strike(velocity, true);
                    v.second.contour.strike(velocity, true);
                }
                if (controls.legatoAttack == ampAttackOnly || controls.legatoAttack == bothAttacks)
                {
                    v.amp.restartAttack();
                    v.second.amp.restartAttack();
                }
            }
        }
        if (retap) return v;
        v.targetFrequency = juce::MidiMessage::getMidiNoteInHertz(note);
        monoMemory = v.targetFrequency;
        v.glideLeft = (start > 0 && (connected || controls.alwaysGlide) && controls.glideMs > 0 &&
                       start != v.targetFrequency)
                          ? juce::roundToInt(controls.glideMs * .001 * rate)
                          : 0;
        v.fundamental = v.glideLeft > 0 ? start : v.targetFrequency;
        v.glideLogRatio = v.glideLeft > 0 ? std::log2(v.targetFrequency / start) / v.glideLeft : 0.;
        v.glideShape = 1.;
        if (v.glideLeft > 0 && std::abs(controls.glideBend) >= .1)
        {
            v.glideStart = start;
            v.glideDistance = std::log2(v.targetFrequency / start);
            v.glideDuration = v.glideLeft;
            v.glideShape = std::exp2(-.03 * controls.glideBend);
        }
        return v;
    }
    // A fall back to a held note retains legato envelopes. Fresh, selected attacks can re-open them.
    void refreshMono(bool restrike, const InputKey* struck = nullptr)
    {
        InputKey *best = nullptr;
        for (int i = 0; i < keyCount; ++i)
        {
            auto &k = chord[(size_t)i];
            if (!best)
            {
                best = &k;
                continue;
            }
            if ((k.presses > 0) != (best->presses > 0))
            {
                if (k.presses > 0)
                    best = &k;
                continue;
            }
            bool better = controls.priority == lowestHeld    ? k.note < best->note
                          : controls.priority == highestHeld ? k.note > best->note
                                                             : k.order > best->order;
            if (better || (k.note == best->note && k.order > best->order))
                best = &k;
        }
        auto &v = voices.front();
        if (!best)
        {
            if (v.note >= 0 && v.held)
            {
                v.held = false;
                release(v);
            }
            return;
        }
        // Once all physical keys lift, the pedal sustains the currently sounding note. It should
        // not jump back to a previously released, higher-priority key until a fresh key arrives.
        if (best->presses == 0 && v.held && key(v.channel, v.note) != nullptr)
            return;
        const bool fresh = best == struck;
        const bool retap = fresh && controls.playingMode == legatoMono &&
                           (controls.legatoAttack != holdEnvelopes || controls.usesAccent());
        if (v.held && v.channel == best->channel && v.note == best->note && !restrike && !retap)
            return;
        auto& next = monoOn(best->channel, best->note, best->velocity, true, fresh);
        if (best->presses == 0) next.liftVelocity = best->releaseVelocity;
    }
    void inputOn(int ch, int note, float velocity)
    {
        if (controls.order && controls.latch && keyCount > 0 &&
            std::none_of(chord.begin(), chord.begin() + keyCount,
                         [&](const auto &k) { return k.presses > 0 || k.sostenutoOwners!=0 || sustain[(size_t)k.channel]; }))
        {
            keyCount = 0;
            finishArpNote();
            resetPattern();
        }
        auto *k = key(ch, note);
        if (!k)
        {
            if (keyCount == (int)chord.size())
            {
                k = &*std::min_element(chord.begin(), chord.end(),
                                       [](const auto &a, const auto &b) { return a.order < b.order; });
            }
            else
                k = &chord[(size_t)keyCount++];
            *k = {ch, note, 0, velocity, 0};
        }
        k->releaseVelocity=0;
        ++k->presses;
        k->order = ++keyOrder;
        k->velocity = velocity;
        dirtyChord = true;
        if (!controls.order)
        {
            if (controls.playingMode)
                refreshMono(controls.playingMode == retriggerMono && voices.front().note == note &&
                            voices.front().channel == ch, k);
            else
                voiceOn(ch, note, velocity);
        }
    }
    void inputOff(int ch, int note,float velocity=0.f)
    {
        auto& strikesOnKey = deadHeld[size_t(ch)][size_t(note)];
        if (strikesOnKey != 0)
        {
            --strikesOnKey;
            --strikeNoteCount;
            return;
        }
        publishedLift.store(juce::roundToInt(127.f*velocity),std::memory_order_relaxed);
        if(controls.order && arpVoice && arpVoice->age==activeArpAge && arpVoice->channel==ch && arpVoice->expressionNote==note)
            arpVoice->liftVelocity=velocity;
        if(!controls.order && controls.playingMode && voices.front().channel==ch && voices.front().note==note)
            voices.front().liftVelocity=velocity;
        if (auto *k = key(ch, note))
        {
            k->releaseVelocity=velocity;
            k->presses = std::max(0, k->presses - 1);
            pruneChord();
        }
        if (!controls.order)
        {
            if (controls.playingMode)
                refreshMono(false);
            else
                polyOff(ch, note,velocity);
        }
    }
    void clearChannel(int ch, bool immediate)
    {
        clearDeadChannel(ch);
        if (tracedNote && tracedNote->channel == ch + 1)
            endArpTrace();
        for (int i = keyCount - 1; i >= 0; --i)
            if (chord[(size_t)i].channel == ch)
                chord[(size_t)i] = chord[(size_t)--keyCount];
        sustain[(size_t)ch] = false;
        dirtyChord = true;
        for (auto &v : voices)
            if (v.note >= 0 && v.channel == ch)
            {
                if (immediate)
                    v = {};
                else
                {
                    v.held = false;v.sostenutoOwners=0;
                    release(v);
                }
            }
        if (immediate && modeFadeRemaining > 0)
        {
            if (fadingVoices)
            {
                for (auto& voice : outgoingVoices)
                    if (voice.note >= 0 && voice.channel == ch)
                        voice = {};
            }
            else
                modeFadeAnchor.fill(0.f);
        }
        if (arpVoice && (arpVoice->note < 0 || arpVoice->channel == ch))
            arpVoice = nullptr;
        if (!keyCount)
        {
            finishArpNote();
            resetPattern();
        }
        if (!controls.order && controls.playingMode)
            refreshMono(false);
    }
    void rebuildPattern()
    {
        patternSize = 0;
        for (int oct = 0; oct < controls.octaves; ++oct)
            for (int i = 0; i < keyCount; ++i)
            {
                const auto &k = chord[(size_t)i];
                const int pitch = k.note + 12 * oct;
                if (pitch > 127)
                    continue;
                pattern[(size_t)patternSize++] = {k.channel, pitch, oct, k.velocity, k.order};
            }
        std::sort(pattern.begin(), pattern.begin() + patternSize, [&](const auto &a, const auto &b) {
            if (controls.order == arpAsPlayed)
            {
                if (a.octave != b.octave)
                    return a.octave < b.octave;
                return a.order < b.order;
            }
            return a.note != b.note ? a.note < b.note : a.order < b.order;
        });
        dirtyChord = false;
    }
    void clock(const juce::Optional<juce::AudioPlayHead::PositionInfo> &info, int frames)
    {
        const bool wasPlaying = transport.rolling;
        const bool initial = !transport.valid;
        const auto predicted = transport.nextBeat;
        transport.update(info, frames, rate);
        if (!initial && transport.discontinuity && hasDeadNotes())
            clearDeadNotes();
        publishedTempo.store(float(transport.bpm), std::memory_order_relaxed);
        if (controls.voiceDivision && transport.grid && !initial && !transport.discontinuity &&
            !transport.meterChanged)
        {
            voiceLfoClock += (transport.beat - predicted) / transport.period(controls.voiceDivision);
            voiceLfoClock -= std::floor(voiceLfoClock);
        }
        if (initial || transport.discontinuity || transport.meterChanged)
        {
            if (transport.oddGrid() || transport.meterChanged)
                gridAnchor = transport.bar;
            else if (initial || std::abs(std::remainder(transport.bar - gridAnchor, transport.barLength)) >
                                    4 * transport.beatsPerSample)
                gridAnchor = transport.bar - transport.barLength * std::floor(transport.bar / transport.barLength);
            if (controls.order)
            {
                const bool waitForTick =
                    transport.discontinuity && transport.grid && wasPlaying && clockStarted && keyCount > 0;
                finishArpNote();
                resetPattern();
                rejoinGrid = waitForTick;
                if (wasPlaying && !transport.rolling)
                {
                    keyCount = 0;
                    dirtyChord = true;
                    sustain.fill(false);
                    pedals.fill(false);sostenutoPedals.fill(false);
                }
            }
        }
    }
    double tickAt(int64_t tick) const
    {
        return clockOrigin +
               (static_cast<double>(tick) + ((tick % 2) != 0 ? controls.swing : 0.)) * controls.division;
    }
    double soundingGate() const noexcept
    {
        return activePatternGate ? activeGate : controls.gate;
    }
    void fire(double at)
    {
        const auto stepIndex = int(sequenceIndex % VectorSynth::arpPatternSteps);
        const auto* step = controls.usesStepPattern ? &controls.steps[size_t(stepIndex)] : nullptr;
        const bool rest = step && step->rest;
        const bool join = !rest && arpVoice && controls.playingMode == legatoMono && soundingGate() >= .99999;
        if (!join)
            finishArpNote();
        else
            endArpTrace();
        int note = -1;
        if (!rest)
        {
            const bool bounce = (controls.order == arpUpDown || controls.order == arpDownUp) && patternSize > 1;
            const int cycle = bounce ? 2 * patternSize - 2 : patternSize;
            int index = (int)(sequenceIndex % (uint64_t)cycle);
            if (index >= patternSize)
                index = cycle - index;
            if (controls.order == arpDown || controls.order == arpDownUp)
                index = patternSize - 1 - index;
            const auto &k = pattern[(size_t)index];
            note = k.note;
            const float velocity = step ? std::min(1.f, k.velocity * step->accent) : k.velocity;
            arpVoice = controls.playingMode ? &monoOn(k.channel, note, velocity, join, true)
                                            : &voiceOn(k.channel, note, velocity);
            arpVoice->expressionNote = note - 12 * k.octave;
            if (auto* physical = key(k.channel, arpVoice->expressionNote))
                arpVoice->liftVelocity = physical->releaseVelocity;
            activeArpAge = arpVoice->age;
            if (arpTrace)
            {
                tracedNote = VectorSynth::ArpEvent{traceFrame, note, k.channel + 1, velocity, true};
                arpTrace->arpEvent(*tracedNote);
            }
        }
        publishedNote.store(note, std::memory_order_relaxed);
        publishedStep.store(stepIndex, std::memory_order_relaxed);
        ++sequenceIndex;
        nextStepBeat = tickAt(nextTick++);
        if (transport.oddGrid())
        {
            const double endBar = transport.barAt(at) + transport.barLength;
            if (nextStepBeat >= endBar - 1.e-10)
            {
                nextStepBeat = endBar;
                clockOrigin = endBar;
                nextTick = 1;
            }
        }
        activePatternGate = step != nullptr;
        activeGate = step ? std::min(1., controls.gate * step->gate) : controls.gate;
        gateEnd = at + activeGate * (nextStepBeat - at);
    }
    // Resolve musical boundaries in absolute beats, then round once in the current host block. MIDI
    // at a boundary is consumed before its next step; equal-offset chord notes enter as a group.
    void playRange(juce::AudioBuffer<float> &out, int start, int end)
    {
        if (!controls.order)
        {
            render(out, start, end);
            return;
        }
        if (start >= end)
            return;
        tracePosition(start);
        if (dirtyChord)
            rebuildPattern();
        if (!patternSize)
        {
            finishArpNote();
            resetPattern();
            render(out, start, end);
            return;
        }
        auto sampleAt = [&](double beat) { return transport.sampleAt(beat, transport.lastFrames); };
        while (start < end)
        {
            tracePosition(start);
            const double now = transport.beatAt(start);
            if (!clockStarted)
            {
                clockOrigin = transport.grid ? (transport.oddGrid() ? transport.barAt(now) : gridAnchor) : now;
                nextTick = (int64_t)std::floor((now - clockOrigin) / controls.division) - 1;
                clockStarted = true;
                if (rejoinGrid && transport.grid)
                {
                    // A seek/loop in the middle of a step must not invent a
                    // short off-grid note for the chord the player is holding.
                    rejoinGrid = false;
                    while (sampleAt(tickAt(nextTick)) < start)
                        ++nextTick;
                    nextStepBeat = tickAt(nextTick++);
                    const auto barEnd = transport.barAt(now) + transport.barLength;
                    if (transport.oddGrid() && nextStepBeat >= barEnd)
                    {
                        clockOrigin = nextStepBeat = barEnd;
                        nextTick = 1;
                    }
                    if (sampleAt(nextStepBeat) == start)
                        fire(nextStepBeat);
                }
                else
                {
                    while (sampleAt(tickAt(nextTick)) <= start)
                        ++nextTick;
                    fire(now);
                }
            }
            else if (sampleAt(nextStepBeat) <= start)
                fire(nextStepBeat);
            if (arpVoice && soundingGate() < .99999 && sampleAt(gateEnd) <= start)
                finishArpNote();
            auto stop = std::min<int64_t>(end, sampleAt(nextStepBeat));
            if (arpVoice && soundingGate() < .99999)
                stop = std::min(stop, sampleAt(gateEnd));
            const int until = std::max(start + 1, (int)stop);
            render(out, start, until);
            start = until;
        }
    }
    void setSostenuto(int channel,bool down)
    {
        if(sostenutoPedals[size_t(channel)]==down)return;
        sostenutoPedals[size_t(channel)]=down;
        const auto bit=uint32_t(1)<<channel;
        auto affected=[&](int ch){return ch==channel || manager[size_t(ch)]==channel;};
        for(int i=0;i<keyCount;++i)
        {
            auto& k=chord[size_t(i)];
            if(down && affected(k.channel) && k.presses>0)k.sostenutoOwners|=bit;
            if(!down)k.sostenutoOwners&=~bit;
        }
        if(!controls.order && !controls.playingMode)
            for(auto& v:voices)if(v.note>=0)
            {
                if(down && affected(v.channel) && v.held)v.sostenutoOwners|=bit;
                if(!down && (v.sostenutoOwners&bit))
                {
                    v.sostenutoOwners&=~bit;
                    if(!v.held && !v.sostenutoOwners && !sustain[size_t(v.channel)])release(v);
                }
            }
        pruneChord();
        if(controls.playingMode && !controls.order)refreshMono(false);
    }
    void setPedal(int channel, bool down)
    {
        pedals[size_t(channel)] = down;
        for (size_t ch = 0; ch < sustain.size(); ++ch)
        {
            const int master = manager[ch];
            const bool old = sustain[ch];
            sustain[ch] = pedals[ch] || (master >= 0 && pedals[size_t(master)]);
            if (old && !sustain[ch] && !controls.playingMode && !controls.order)
                for (auto &v : voices)
                    if (v.note >= 0 && v.channel == int(ch) && !v.held && v.sostenutoOwners==0)
                        release(v);
        }
        pruneChord();
        if (controls.playingMode && !controls.order)
            refreshMono(false);
    }
    void setZone(int ch, int count)
    {
        if ((ch != 0 && ch != 15) || count > 15)
            return;
        const int side = ch == 0 ? 0 : 1;
        members[size_t(side)] = count;
        if (count && members[size_t(1 - side)] + count > 14)
            members[size_t(1 - side)] = std::max(0, 14 - count);
        for (int i = 0; i < 16; ++i)
        {
            const int master = i > 0 && i <= members[0] ? 0 : i < 15 && i >= 15 - members[1] ? 15 : -1;
            if (manager[size_t(i)] == master && !(count && (master == ch || i == ch)))
                continue;
            const int prior=manager[size_t(i)];
            if(prior>=0 && prior!=master)
            {
                const auto mask=~(uint32_t(1)<<prior);
                for(int j=0;j<keyCount;++j)if(chord[size_t(j)].channel==i)chord[size_t(j)].sostenutoOwners&=mask;
                for(auto& v:voices)if(v.note>=0 && v.channel==i && (v.sostenutoOwners&~mask))
                {
                    v.sostenutoOwners&=mask;
                    if(!v.held && !v.sostenutoOwners && !pedals[size_t(i)] && !(master>=0 && pedals[size_t(master)]))release(v);
                }
            }
            manager[size_t(i)] = master;
            auto &e = expression[size_t(i)];
            e.bendSemitones = master >= 0 ? 48 : 2;
            e.bendCents = 0;
            bends[size_t(i)] = std::exp2(double(e.bend) * e.bendSemitones / 12.);
        }
        setPedal(ch, pedals[size_t(ch)]);
    }
    void handle(const juce::MidiMessage &m)
    {
        int ch = m.getChannel() - 1;
        if (ch < 0 || ch >= 16)
            return;
        auto &expr = expression[size_t(ch)];
        if (m.isNoteOn())
        {
            if (!strikeDeadNote(ch, m.getNoteNumber(), m.getFloatVelocity()))
            {
                expr.poly[size_t(m.getNoteNumber())] = 0;
                inputOn(ch, m.getNoteNumber(), m.getFloatVelocity());
            }
        }
        else if (m.isNoteOff())
            inputOff(ch, m.getNoteNumber(),m.getFloatVelocity());
        else if (m.isAftertouch())
            expr.poly[size_t(m.getNoteNumber())] = m.getAfterTouchValue() / 127.f;
        else if (m.isChannelPressure())
            expr.pressure = m.getChannelPressureValue() / 127.f;
        else if (m.isPitchWheel())
        {
            expr.bend = (m.getPitchWheelValue() - 8192) / 8192.f;
            bends[size_t(ch)] = std::exp2(double(expr.bend) * (expr.bendSemitones + .01 * expr.bendCents) / 12.);
        }
        else if (m.isAllSoundOff() || m.isAllNotesOff())
        {
            pedals[size_t(ch)] = false;sostenutoPedals[size_t(ch)]=false;
            clearChannel(ch, m.isAllSoundOff());
            for (int i = 0; i < 16; ++i)
                if (manager[size_t(i)] == ch)
                {
                    pedals[size_t(i)] = false;sostenutoPedals[size_t(i)]=false;
                    clearChannel(i, m.isAllSoundOff());
                }
        }
        else if (m.isController())
        {
            const int cc = m.getControllerNumber();
            const int value = m.getControllerValue();
            if (cc == 74)
                expr.slide = value / 127.f;
            if (cc == 101)
                expr.rpnMsb = value;
            if (cc == 100)
                expr.rpnLsb = value;
            if (cc == 98 || cc == 99)
                expr.rpnMsb = expr.rpnLsb = 127;
            if (cc == 6 && expr.rpnMsb == 0 && expr.rpnLsb == 6)
                setZone(ch, value);
            if (expr.rpnMsb == 0 && expr.rpnLsb == 0 && (cc == 6 || cc == 38))
            {
                if (cc == 6)
                    expr.bendSemitones = std::min(96, value);
                else
                    expr.bendCents = std::min(99, value);
                bends[size_t(ch)] =
                    std::exp2(double(expr.bend) * (expr.bendSemitones + .01 * expr.bendCents) / 12.);
            }
            if (cc == 1)
                wheels[(size_t)ch] = m.getControllerValue() / 127.;
            if(cc==66 || cc==121)setSostenuto(ch,cc==66 && value>=64);
            if (cc == 64 || cc == 121)
            {
                if (cc == 121)
                {
                    expr.pressure = expr.slide = expr.bend = 0;
                    expr.poly.fill(0);
                    expr.rpnMsb = expr.rpnLsb = 127;
                    bends[(size_t)ch] = 1.;
                    wheels[(size_t)ch] = 0.;
                }
                setPedal(ch, cc == 64 && value >= 64);
            }
        }
    }
    void consumeKeyboard()
    {
        const auto read = fifo.read(fifo.getNumReady());
        read.forEach([&](int i) {
            const auto event = guiEvents[(size_t)i];
            if (event.down)
            {
                if (!strikeDeadNote(16, event.note, event.velocity))
                    inputOn(16, event.note, event.velocity);
            }
            else
                inputOff(16, event.note);
        });
        if (keyboardPanic.exchange(false))
            clearChannel(16, false);
    }
    float voiceLfoSample(double phase) const noexcept
    {
        if (phase < 0.) phase += 1.;
        else if (phase >= 1.) phase -= 1.;
        switch (controls.lfoShape)
        {
        case 1: return float(1. - 4. * std::abs(phase - .5));
        case 2: return float(2. * phase - 1.);
        case 3: return phase < .5 ? 1.f : -1.f;
        default:
            const double position = phase * Wavetables::size;
            const int i = std::min(Wavetables::size - 1, int(position));
            return waves.sine[size_t(i)] +
                   float(position - i) * (waves.sine[size_t(i + 1)] - waves.sine[size_t(i)]);
        }
    }

    void updateVoiceTiming() noexcept
    {
        const bool sync = controls.voiceDivision != 0;
        const float grid = sync && controls.voiceGrid && transport.grid ? 1.f : 0.f;
        if (!voiceTimingPrimed || !sync) gridMix.setCurrentAndTargetValue(grid);
        else gridMix.setTargetValue(grid);
        if (!voiceTimingPrimed) voiceFade.setCurrentAndTargetValue(controls.voiceFadeSamples);
        else voiceFade.setTargetValue(controls.voiceFadeSamples);
        if (!voiceTimingPrimed) phaseOffset.setCurrentAndTargetValue(controls.voicePhaseCycles);
        else if (requestedVoicePhase != controls.voicePhaseCycles)
        {
            const auto current = phaseOffset.getCurrentValue();
            phaseOffset.setTargetValue(current + std::remainder(controls.voicePhaseCycles - current, 1.));
        }
        requestedVoicePhase = controls.voicePhaseCycles;
        voiceTimingPrimed = true;
    }

    struct VoiceTimingBlock
    {
        std::array<double, 16> offsets{};
        std::array<float, 16> grid{}, blend{}, fadeSamples{};
    };

    std::optional<VoiceTimingBlock> voiceTimingAt(int start, int frames) noexcept
    {
        if (!controls.usesVoiceLfo && !controls.usesPulseLfo)
        {
            phaseOffset.skip(frames);
            gridMix.skip(frames);
            voiceFade.skip(frames);
            return {};
        }
        const bool grid = gridMix.isSmoothing() || gridMix.getCurrentValue() > 0.f;
        const auto offset = phaseOffset.getCurrentValue();
        if (!grid && !phaseOffset.isSmoothing() && (offset == 0. || std::remainder(offset, 1.) == 0.) &&
            !voiceFade.isSmoothing() && voiceFade.getCurrentValue() == 0.f) return {};
        VoiceTimingBlock block;
        // Routes consume one value per control segment. Only PWM reads each sample.
        const int points = controls.usesPulseLfo ? frames : 1;
        for (int i = 0; i < points; ++i)
        {
            block.offsets[size_t(i)] = std::remainder(phaseOffset.getNextValue(), 1.);
            block.fadeSamples[size_t(i)] = voiceFade.getNextValue();
            if (grid)
            {
                const auto beat = transport.beatAt(start + i);
                const auto origin = controls.voiceDivision == vectorClock::Clock::barDivision ? transport.barAt(beat) : 0.;
                const auto cycles = (beat - origin) / transport.period(controls.voiceDivision) + block.offsets[size_t(i)];
                block.grid[size_t(i)] = voiceLfoSample(cycles - std::floor(cycles));
                block.blend[size_t(i)] = gridMix.getNextValue();
            }
        }
        if (points < frames)
        {
            phaseOffset.skip(frames - points);
            gridMix.skip(frames - points);
            voiceFade.skip(frames - points);
        }
        return block;
    }

    float voiceLfoAt(const std::optional<VoiceTimingBlock>& block, double notePhase, int index,
                     uint64_t noteFrames) const noexcept
    {
        if (!block) return voiceLfoSample(notePhase);
        const auto point = size_t(index);
        const auto blend = block->blend[point];
        auto value = block->grid[point];
        if (blend != 1.f)
        {
            const auto phase = notePhase + block->offsets[point];
            const auto note = voiceLfoSample(phase - std::floor(phase));
            value = note + blend * (value - note);
        }
        const auto fade = double(block->fadeSamples[point]);
        if (double(noteFrames) >= fade) return value;
        const auto progress = float(double(noteFrames) / fade);
        return value * (progress * progress * (3.f - 2.f * progress));
    }

    void evaluateRoutes(Voice &voice, float globalLfo, float local, int n)
    {
        std::array<ModValues, 2> targets{};
        const auto &e = expression[size_t(voice.channel)];
        const auto master = manager[size_t(voice.channel)];
        const float wheel = float(wheels[size_t(voice.channel)] + (master >= 0 ? wheels[size_t(master)] : 0.));
        const float pressure =
            std::min(1.f, e.pressure + (master >= 0 ? expression[size_t(master)].pressure : 0.f));
        const float sources[]{0,
                              std::min(1.f, wheel),
                              pressure,
                              e.poly[size_t(voice.expressionNote)],
                              e.slide,
                              voice.attackVelocity,
                              juce::jlimit(-1.f, 1.f, (voice.note - 60) / 48.f),
                              e.bend,
                              voice.amp.level,
                              voice.contour.level,
                              voice.second.amp.level,
                              voice.second.contour.level,
                              globalLfo,
                              local,
                              voice.noteRandom,
                              controls.macros[0],
                              controls.macros[1],
                              controls.macros[2],
                              controls.macros[3]};
        static_assert(std::size(sources) == vectorMod::sourceCount + vectorMod::macros);
        for (int i = 0; i < controls.routeCount; ++i)
        {
            const auto &r = controls.routes[size_t(i)];
            const float value = r.depth * vectorMod::shapeSource(sources[r.source], r.shape);
            targets[size_t(r.layer)][size_t(r.target)] += value;
            if (measureRoutes && std::abs(value) > std::abs(blockRoute[size_t(r.slot)]))
                blockRoute[size_t(r.slot)] = value;
        }
        const float slew = voice.freshMod ? 1.f : modSlew[size_t(n)];
        for (size_t layer = 0; layer < 2; ++layer)
            for (size_t t = 0; t < targets[layer].size(); ++t)
            {
                auto &last = voice.modulation[layer][t];
                last += slew * (std::clamp(targets[layer][t], -1.f, 1.f) - last);
            }
        voice.freshMod = false;
    }
    struct PulseSpan
    {
        std::array<std::uint32_t, 16> offsets;
        double edgeMotion = 0.;
        bool variable = false;
    };
    void preparePulse(PulseSpan& span, float& duty, const OscSettings& osc, const float* lfo, int n) const
    {
        if (osc.shape != 1)
        {
            duty = -1.f;
            return;
        }
        auto target = [&](int frame) {
            return std::clamp(osc.pulseWidth + osc.pwmDepth * (lfo ? lfo[frame] : 0.f), .05f, .95f);
        };
        if (duty < 0.f) duty = target(0);
        if (duty == .5f && osc.pulseWidth == .5f && osc.pwmDepth == 0.f)
            return;
        span.variable = true;
        for (int i = 0; i < n; ++i)
        {
            const auto goal = target(i);
            const float change = goal - duty;
            const float next = std::abs(change) < 1.e-6f ? goal : duty + pulseSmoothing * change;
            span.edgeMotion = std::max(span.edgeMotion, .5 * std::abs(next - duty));
            duty = next;
            span.offsets[size_t(i)] = std::uint32_t(std::int32_t((double(duty) - .5) * 2147483648.));
        }
    }
    bool prepareSawBlend(std::array<float, 16>& span, float& amount, const OscSettings& osc, int samples) const
    {
        if (osc.shape == 0)
        {
            amount = -1.f;
            return false;
        }
        const auto target = osc.sawBlend;
        if (amount < 0.f) amount = target;
        if (amount == 0.f && target == 0.f) return false;
        for (int i = 0; i < samples; ++i)
        {
            const auto change = target - amount;
            amount = std::abs(change) < 1.e-6f ? target : amount + pulseSmoothing * change;
            span[size_t(i)] = amount;
        }
        return true;
    }
    struct SyncSpan
    {
        std::array<vectorSync::TableBank::Pitch, 16> pitch;
        std::array<float, 16> mix;
        bool active = false;
    };
    void prepareSync(SyncSpan& span, VoiceLayer& voice, const LayerControls& patch, double hz, float pitchOffset,
                     int samples) const
    {
        if (!syncTables) return;
        const auto target = std::clamp(patch.syncPitch + pitchOffset, 0.f, float(vectorSync::TableBank::pitchRange));
        if (voice.syncMix < 0.f)
        {
            voice.syncMix = patch.syncMix;
            voice.syncPitch = target;
        }
        if (voice.syncMix == 0.f && patch.syncMix == 0.f)
        {
            voice.syncPitch = target;
            return;
        }
        span.active = true;
        for (int lane = 0; lane < patch.osc[1].count; ++lane)
            voice.syncLanes[size_t(lane)].tune(*syncTables, hz * patch.syncMaster[size_t(lane)], rate);
        auto approach = [this](float value, float goal)
        {
            const auto difference = goal - value;
            return std::abs(difference) < 1.e-6f ? goal : value + pulseSmoothing * difference;
        };
        for (int i = 0; i < samples; ++i)
        {
            voice.syncPitch = approach(voice.syncPitch, target);
            voice.syncMix = approach(voice.syncMix, patch.syncMix);
            span.pitch[size_t(i)] = vectorSync::TableBank::pitch(voice.syncPitch);
            span.mix[size_t(i)] = voice.syncMix;
        }
    }
    template <bool modulated,bool modern=false>
    void renderLayer(VoiceLayer &voice, const LayerControls &patch, double hz, double filterMod, float velocity,
                     float envelopeVelocity,
                     float cutoffHz, const float *levels, const float *wet, const float *slope, const float* morph,
                     int n, float (&sum)[2][16],
                     const ModValues &m, const float* pwmLfo, const std::array<double, 16>* drift,
                     const vectorFilter::Drive* drive, const float* bass,
                     vectorStack::Voice* stack=nullptr,
                     const vectorStack::Controls* stackTarget=nullptr)
    {
        float damping = patch.damping, gainScale[2]{1.f, 1.f};
        double osc2Ratio = 1.;
        if constexpr (modulated)
        {
            hz *= modRatios.read(m[vectorMod::pitch] + m[vectorMod::finePitch] / 12.f);
            osc2Ratio = modRatios.read(m[vectorMod::oscillator2Pitch]);
            filterMod += 48. * m[vectorMod::cutoff];
            damping = std::clamp(damping * modRatios.read(-4.3f * m[vectorMod::resonance]), .10f, 2.f);
            const auto gain = modRatios.read(m[vectorMod::gain] * 3.9863137f);
            const float pan = m[vectorMod::pan];
            gainScale[0] = gain * std::sqrt(1.f - pan);
            gainScale[1] = gain * std::sqrt(1.f + pan);
        }
        PulseSpan pulses[2];
        std::array<float, 16> blendSpan[2];
        bool blendSaw[2]{};
        if (voice.sawSpacing < 0.f) voice.sawSpacing = patch.sawSpacing;
        const bool movesSaw = voice.sawSpacing != 0.f || patch.sawSpacing != 0.f || patch.sawContour != 0.f;
        SyncSpan sync;
        if (patch.syncMix > 0.f || voice.syncMix > 0.f)
            prepareSync(sync, voice, patch, hz, modulated ? 12.f * m[vectorMod::oscillator2Pitch] : 0.f, n);
        const float widthOffset = modulated ? 100.f * m[vectorMod::unisonWidth] : 0.f;
        const float osc2LevelOffset = modulated ? 100.f * m[vectorMod::oscillator2Level] : 0.f;
        float modulatedGains[2][2][8];
        const float* leftGains[]{patch.osc[0].left, patch.osc[1].left};
        const float* rightGains[]{patch.osc[0].right, patch.osc[1].right};
        std::optional<ClassicBassSpan> anchored[2];
        for (int o = 0; o < 2; ++o)
        {
            const auto &osc = patch.osc[o];
            if constexpr (modulated)
            {
                const auto width = osc.count > 1 ? std::clamp(osc.width + widthOffset, 0.f, 100.f) : osc.width;
                const auto level = o == 1 ? std::clamp(osc.level + osc2LevelOffset, 0.f, 100.f) : osc.level;
                if (width != osc.width || level != osc.level)
                {
                    auto& gains = modulatedGains[o];
                    osc.gains(level, width, gains[0], gains[1]);
                    leftGains[o] = gains[0];
                    rightGains[o] = gains[1];
                }
            }
            const auto oscHz = modulated && o == 1 ? hz * osc2Ratio : hz;
            auto& pulse = pulses[o];
            preparePulse(pulse, voice.pulseDuty[size_t(o)], osc, pwmLfo, n);
            blendSaw[o] = prepareSawBlend(blendSpan[o], voice.sawAmount[size_t(o)], osc, n);
            if constexpr (!modern)
            {
                if (bass && osc.count > 1)
                {
                    const auto centreHz = oscHz * osc.centreRatio;
                    auto centre = ClassicBassBand::prepare(waves, osc.shape, centreHz, pulse.variable, blendSaw[o]);
                    if (centre.weight > 0.f)
                    {
                        auto& plan = anchored[o].emplace();
                        plan.centre = centre;
                        plan.step = std::uint32_t(std::llround(centreHz / rate * 4294967296.));
                        for (int lane = 0; lane < osc.count; ++lane)
                        {
                            plan.lanes[size_t(lane)] = ClassicBassBand::prepare(
                                waves, osc.shape, oscHz * osc.ratio[lane], pulse.variable, blendSaw[o]);
                            plan.level += leftGains[o][lane] * leftGains[o][lane];
                        }
                        plan.level = std::sqrt(plan.level);
                        if (!voice.bassPhaseReady[size_t(o)])
                            voice.bassPhase[size_t(o)] = voice.osc[o][osc.count / 2].phase;
                    }
                }
                voice.bassPhaseReady[size_t(o)] = anchored[o].has_value();
            }
            else
                voice.bassPhaseReady[size_t(o)] = false;
            // A moving edge adds to the phase increment. Budget its fastest
            // movement when choosing a harmonic-limited saw for both edges.
            for (int lane = 0; lane < osc.count; ++lane)
                voice.osc[o][lane].tune(waves, pulse.variable ? 0 : osc.shape, oscHz * osc.ratio[lane], rate,
                                        controls.extendedBandwidth, pulse.edgeMotion, blendSaw[o],
                                        movesSaw && (osc.shape == 0 || blendSaw[o]));
        }
        // Keep the original arithmetic at the factory setting, including stored patches without this parameter.
        const auto envelopeStrength = envelopeVelocity == legacyFilterEnvelopeVelocity
            ? .55 + .45 * velocity
            : 1. + envelopeVelocity * .01 * (velocity - 1.);
        const auto cutoff = juce::jlimit(
            18., rate * .46,
            cutoffHz *
                std::exp2((voice.contour.level * patch.envelope * envelopeStrength + filterMod) / 12.));
        const auto g = (float)std::tan(juce::MathConstants<double>::pi * cutoff / rate);
        const float a1 = 1.f / (1.f + g * (g + damping)), a2 = g * a1, a3 = g * a2;
        const bool noiseActive = patch.noise > 0.f || voice.noise.level > 0.f;
        if constexpr (modern)
        {
            const auto width = std::clamp(stackTarget->width + widthOffset, 0.f, 100.f);
            if (width != stackTarget->width)
            {
                auto widened = *stackTarget;
                widened.setWidth(width);
                stack->prepare(waves, widened, hz, cutoff, damping, rate, n, slope != nullptr, morph != nullptr, movesSaw);
            }
            else
                stack->prepare(waves, *stackTarget, hz, cutoff, damping, rate, n, slope != nullptr, morph != nullptr, movesSaw);
        }
        else
            voice.steepFilter.prepare(slope != nullptr, g, morph != nullptr);
        for (int i = 0; i < n; ++i)
        {
            const auto wander = drift ? (*drift)[size_t(i)] : 1.;
            const auto* shaper = drive ? &drive[i] : nullptr;
            const auto previousSpacing = voice.sawSpacing;
            if (movesSaw)
            {
                const auto target = std::clamp(patch.sawSpacing + patch.sawContour * voice.contour.level,
                                               0.f, vectorSaw::maxDegrees);
                const auto change = target - previousSpacing;
                voice.sawSpacing = std::abs(change) < .001f ? target
                    : previousSpacing + std::clamp(sawSmoothing * change, -sawSpacingStep, sawSpacingStep);
            }
            float lr[2]{};
            if (!modern || stack->smooth.mix < .999999f)
            {
                const auto split = vectorSaw::prepare(waves, voice.sawSpacing);
                for (int o = 0; o < 2; ++o)
                {
                    const auto &osc = patch.osc[o];
                    auto accumulate = [&](auto read)
                    {
                        for (int lane = 0; lane < osc.count; ++lane)
                        {
                            float sample = read(voice.osc[o][lane]);
                            if (o == 1 && sync.active)
                            {
                                auto& synced = voice.syncLanes[size_t(lane)];
                                if (synced.step)
                                    sample += sync.mix[size_t(i)] *
                                        (synced.next(*syncTables, sync.pitch[size_t(i)], wander) - sample);
                            }
                            lr[0] += leftGains[o][lane] * sample;
                            lr[1] += rightGains[o][lane] * sample;
                        }
                    };
                    const auto saw = blendSaw[o] ? blendSpan[o][size_t(i)] : 0.f;
                    if (const auto& plan = anchored[o])
                    {
                        const bool pwm = pulses[o].variable;
                        const auto duty = pwm ? pulses[o].offsets[size_t(i)] : 0u;
                        const auto syncMix = o == 1 && sync.active ? sync.mix[size_t(i)] : 0.f;
                        // Hard sync has its own waveform and phase. Keep the
                        // anchor on the unsynced part of the blend only.
                        const auto strength = bass[i] * (1.f - syncMix);
                        const auto isSaw = osc.shape == 0;
                        for (int lane = 0; lane < osc.count; ++lane)
                        {
                            auto& oscillator = voice.osc[o][lane];
                            const auto low = plan->lanes[size_t(lane)].read(
                                waves, oscillator.phase, pwm, duty, isSaw, saw, split);
                            auto dry = pwm ? oscillator.nextPulse(waves, duty, wander, saw, split)
                                           : oscillator.next(waves, wander, saw, split);
                            if (o == 1 && sync.active)
                            {
                                auto& synced = voice.syncLanes[size_t(lane)];
                                if (synced.step)
                                    dry += syncMix * (synced.next(*syncTables, sync.pitch[size_t(i)], wander) - dry);
                            }
                            const auto upper = dry - strength * low;
                            lr[0] += leftGains[o][lane] * upper;
                            lr[1] += rightGains[o][lane] * upper;
                        }
                        auto& phase = voice.bassPhase[size_t(o)];
                        const auto centred = plan->centre.read(waves, phase, pwm, duty, isSaw, saw, split)
                                             * strength * plan->level;
                        phase += vectorDrift::advanceStep(plan->step, wander);
                        lr[0] += centred;
                        lr[1] += centred;
                    }
                    else if (pulses[o].variable)
                        accumulate([&, offset = pulses[o].offsets[size_t(i)]](auto& lane) {
                            return lane.nextPulse(waves, offset, wander, saw, split);
                        });
                    else
                        accumulate([&](auto& lane) { return lane.next(waves, wander, saw, split); });
                }
            }
            const float noise = noiseActive
                ? voice.noise.next(patch.noise, patch.noiseColour, noisePole, noiseMakeup, pulseSmoothing) : 0.f;
            const float gain = velocity * voice.amp.next(patch.amp);
            voice.contour.next(patch.filter, patch.decayVelocity);
            if constexpr(modern)
            {
                auto lrOut=stack->next(waves,stack->smooth,vectorStack::DecimatorDesign::get(),lr[0],lr[1],wet[i],patch.filterType,noise,
                                       slope ? slope[i] : 0.f, wander, shaper, morph ? morph[i] : 0.f,
                                       previousSpacing, voice.sawSpacing);
                for(int c=0;c<2;++c)sum[c][i]+=lrOut[size_t(c)]*gain*levels[i]*gainScale[c];
            }
            else
            {
                if (noise != 0.f)
                {
                    lr[0] += noise;
                    lr[1] += noise;
                }
                for (int c = 0; c < 2; ++c)
                {
                    const auto input = shaper ? shaper->antialiased(lr[c], voice.lastFilterInput[c]) : lr[c];
                    voice.lastFilterInput[c] = lr[c];
                    auto filtered = voice.filter[c].next(input, a1, a2, a3, damping, patch.filterType);
                    if (slope || morph)
                        filtered = voice.steepFilter.next(c, filtered, patch.filterType, slope ? slope[i] : 0.f,
                                                          morph ? morph[i] : 0.f);
                    const auto sample = wet[i] >= 1.f   ? filtered
                                        : wet[i] <= 0.f ? lr[c]
                                                        : lr[c] + wet[i] * (filtered - lr[c]);
                    if constexpr (modulated)
                        sum[c][i] += sample * gain * levels[i] * gainScale[c];
                    else
                        sum[c][i] += sample * gain * levels[i];
                }
            }
            if (voice.amp.stage == Envelope::off)
                break;
        }
    }
    void render(juce::AudioBuffer<float> &out, int start, int end)
    {
        auto *left = out.getWritePointer(0);
        auto *right = out.getNumChannels() > 1 ? out.getWritePointer(1) : nullptr;
        while (start < end)
        {
            stepMorph();
            int n = std::min(voices.front().glideLeft > 0 ? 4 : 16, end - start);
            const auto& mono = voices.front();
            if (mono.glideLeft > 0 && mono.glideShape != 1.)
                n = std::min(n, mono.glideLeft);
            if(morphFrames)n=std::min(n,morphCountdown);
            constexpr auto tau = juce::MathConstants<double>::twoPi;
            const auto skew = globalContour.getCurrentValue();
            if (globalContour.isSmoothing())
                globalContour.skip(n);
            const auto motion = [&](int division) {
                double phase = lfo;
                if (division)
                {
                    const double now = transport.beatAt(start);
                    const double origin = division == vectorClock::Clock::barDivision ? transport.barAt(now) : 0.;
                    const double cycles = (now - origin) / transport.period(division);
                    phase = cycles - std::floor(cycles);
                }
                const auto sine = std::sin(phase * tau);
                // The half-cycle crossings stay fixed while both crests move with Contour.
                return skew == 0.f ? sine : std::sin((phase - .125 * skew * sine * sine) * tau);
            };
            const auto handoff = [&](double target) {
                const auto amount = lfoDivisionFade.getCurrentValue();
                const auto blend = amount * amount * (3. - 2. * amount);
                const auto source = outgoingLfoLevel ? *outgoingLfoLevel : motion(outgoingLfoDivision);
                return source + blend * (target - source);
            };
            if (pendingLfoDivision)
            {
                // Resolve the prior grid at this frame, after reading the host's
                // new position. Further edits start at the existing blend.
                if (lfoDivisionFade.isSmoothing())
                    outgoingLfoLevel = handoff(motion(*pendingLfoDivision));
                else
                    outgoingLfoLevel.reset();
                outgoingLfoDivision = *pendingLfoDivision;
                pendingLfoDivision.reset();
                lfoDivisionFade.setCurrentAndTargetValue(0.);
                lfoDivisionFade.setTargetValue(1.);
            }
            auto mod = motion(controls.lfoDivision);
            if (lfoDivisionFade.isSmoothing())
            {
                mod = handoff(mod);
                lfoDivisionFade.skip(n);
            }
            lfo += n * controls.lfoHz / rate;
            lfo -= std::floor(lfo);
            // Read the outgoing settings at the start of the filter coefficient span.
            // The macro moves its filter excursion, stack blend, width and octave together.
            const auto amount = rippleAmount.getCurrentValue();
            if (amount != controls.ripple.amount)
            {
                controls.setRippleAmount(amount);
                layerLevel[1].setTargetValue(controls.second.level);
            }
            if (rippleAmount.isSmoothing())
                rippleAmount.skip(n);
            const auto sweep = cutoffLfoDepth.getCurrentValue() + controls.rippleSweep();
            if (cutoffLfoDepth.isSmoothing())
                cutoffLfoDepth.skip(n);
            smoothedCutoff += smoothFactor * (controls.baseCutoff - smoothedCutoff);
            secondCutoff += smoothFactor * (controls.second.baseCutoff - secondCutoff);
            const bool secondActive = controls.second.level > 0 || layerLevel[1].isSmoothing();
            float levels[2][16], wet[2][16];
            float slopes[2][16], slopeMorphs[2][16];
            const float* slope[2]{},* slopeMorph[2]{};
            vectorFilter::Drive shapes[2][16];
            const vectorFilter::Drive* drive[2]{};
            float baseDrive[2][16], accentDepth[2][16];
            bool accentLayer[2]{};
            const auto startCutoffDepth = accentCutoff.getCurrentValue();
            const auto cutoffDepth = accentCutoff.isSmoothing()
                ? .5f * (startCutoffDepth + accentCutoff.skip(n)) : startCutoffDepth;
            float envelopeVelocity[2];
            for (int layer = 0; layer < 2; ++layer)
            {
                if (filterSteep[layer].isSmoothing() || filterSteep[layer].getCurrentValue() > 0.f)
                {
                    for (int i = 0; i < n; ++i) slopes[layer][i] = filterSteep[layer].getNextValue();
                    slope[layer] = slopes[layer];
                }
                if (filterMorph[layer].isSmoothing() || filterMorph[layer].getCurrentValue() > 0.f)
                {
                    for (int i = 0; i < n; ++i) slopeMorphs[layer][i] = filterMorph[layer].getNextValue();
                    slopeMorph[layer] = slopeMorphs[layer];
                }
                auto& amount = filterDrive[layer];
                auto& accent = accentDrive[layer];
                accentLayer[layer] = accent.isSmoothing() || accent.getCurrentValue() != 0.f;
                if (amount.isSmoothing())
                {
                    for (int i = 0; i < n; ++i)
                    {
                        const auto gain = amount.getNextValue();
                        shapes[layer][i] = vectorFilter::Drive(gain);
                        if (accentLayer[layer]) baseDrive[layer][i] = gain;
                    }
                    drive[layer] = shapes[layer];
                }
                else
                {
                    const auto gain = amount.getCurrentValue();
                    if (gain > 0.f)
                    {
                        std::fill_n(shapes[layer], n, vectorFilter::Drive(gain));
                        drive[layer] = shapes[layer];
                    }
                    if (accentLayer[layer]) std::fill_n(baseDrive[layer], n, gain);
                }
                if (accentLayer[layer])
                    for (int i = 0; i < n; ++i) accentDepth[layer][i] = accent.getNextValue();
                auto& response = filterVelocity[layer];
                const auto startResponse = response.getCurrentValue();
                envelopeVelocity[layer] = response.isSmoothing() ? .5f * (startResponse + response.skip(n))
                                                                  : startResponse;
            }
            float monitoredSecond[16], secondMonitorGain[16];
            const bool auditionA = monitorLayer[0].isSmoothing() || monitorLayer[0].getCurrentValue() != 1.f;
            const bool auditionB = monitorLayer[1].isSmoothing() || monitorLayer[1].getCurrentValue() != 1.f;
            for (int i = 0; i < n; ++i)
            {
                wet[0][i] = filterWet[0].getNextValue();
                wet[1][i] = filterWet[1].getNextValue();
                levels[0][i] = layerLevel[0].getNextValue();
                levels[1][i] = layerLevel[1].getNextValue();
                if (auditionA) levels[0][i] *= monitorLayer[0].getNextValue();
                if (auditionB)
                {
                    secondMonitorGain[i] = monitorLayer[1].getNextValue();
                    monitoredSecond[i] = levels[1][i] * secondMonitorGain[i];
                }
            }
            const bool routing = controls.routeCount || modulationTail > 0;
            float widthDepth[16], widthPivot[16];
            float bassDepth[16];
            const bool anchorBass = bassAnchor.isSmoothing() || bassAnchor.getCurrentValue() > 0.f;
            if (anchorBass)
                for (int i = 0; i < n; ++i)
                {
                    bassDepth[i] = bassAnchor.getCurrentValue();
                    bassAnchor.getNextValue();
                }
            const auto* bass = anchorBass ? bassDepth : nullptr;
            const bool trackStereo = right && (stereoDepth.isSmoothing() || stereoDepth.getCurrentValue() > 0.f);
            if (trackStereo)
                for (int i = 0; i < n; ++i)
                {
                    widthDepth[i] = stereoDepth.getNextValue();
                    widthPivot[i] = stereoPivot.getNextValue();
                }
            else
            {
                stereoDepth.skip(n);
                stereoPivot.skip(n);
            }
            const double voiceAdvance = controls.voiceDivision ? (transport.beatAt(start + n) - transport.beatAt(start)) /
                                                transport.period(controls.voiceDivision) : n * controls.voiceLfoHz / rate;
            const auto voiceTiming = voiceTimingAt(start, n);
            modulationTail = std::max(0, modulationTail - n);
            float outgoingLeft[16], outgoingRight[16];
            const auto renderOutgoing = modeFadeRemaining > 0 && fadingVoices;
            if (renderOutgoing)
            {
                std::fill_n(outgoingLeft, n, 0.f);
                if (right) std::fill_n(outgoingRight, n, 0.f);
            }
            const auto voiceCount = voices.size() * (renderOutgoing ? 2 : 1);
            for (size_t index = 0; index < voiceCount; ++index)
            {
                const auto outgoing = index >= voices.size();
                auto& v = outgoing ? outgoingVoices[index - voices.size()] : voices[index];
                if (v.note < 0)
                    continue;
                auto* dryLeft = outgoing ? outgoingLeft : left + start;
                auto* dryRight = right ? (outgoing ? outgoingRight : right + start) : nullptr;
                double pitch = v.fundamental;
                if (v.glideLeft > 0)
                {
                    const int advance = std::min(n, v.glideLeft);
                    if (v.glideShape == 1.)
                    {
                        const double ratio = std::exp2(advance * v.glideLogRatio);
                        pitch *= std::sqrt(ratio);
                        v.fundamental *= ratio;
                    }
                    else
                    {
                        const auto elapsed = v.glideDuration - v.glideLeft;
                        pitch = v.curvedPitchAt(elapsed + .5 * advance);
                        v.fundamental = v.curvedPitchAt(elapsed + advance);
                    }
                    v.glideLeft -= advance;
                    if (!v.glideLeft)
                        v.fundamental = v.targetFrequency;
                }
                const int master = manager[size_t(v.channel)];
                const auto wheel = wheelValue(v.channel);
                const double hz = pitch * bends[(size_t)v.channel] * (master >= 0 ? bends[size_t(master)] : 1.) *
                                  std::exp2(mod * (controls.vibrato + controls.wheelVibrato * wheel) / 1200.);
                auto modulation = mod * (sweep + controls.wheelSweep * wheel);
                auto cutoffA = smoothedCutoff, cutoffB = secondCutoff;
                bool voiceSecondActive = secondActive;
                const float* secondLevels = auditionB ? monitoredSecond : levels[1];
                float wheelLevels[16];
                std::optional<vectorStack::Controls> performedStack;
                if (controls.stack.enabled && (controls.ripple.depth > 0.f || v.rippleOffset > 0.f ||
                                               v.previousRippleOffset > 0.f))
                {
                    const auto& ripple = controls.ripple;
                    const auto preceding = std::min(v.previousRippleOffset, 1.f - ripple.amount);
                    const auto prior = std::min(v.rippleOffset, 1.f - ripple.amount);
                    const auto target = rippleWheelOffset(wheel);
                    const auto change = target - prior;
                    // Apply the outgoing control point before advancing the wheel slew.
                    // A new CC1 value must not reach backward into the current span.
                    const auto liveAmount = ripple.amount + prior;
                    if (prior > 0.f)
                    {
                        performedStack = controls.stack;
                        performedStack->mix = ripple.blendAt(liveAmount) * .01f;
                        performedStack->setWidth(ripple.widthAt(liveAmount));
                        cutoffA += RippleSettings::cutoffAt(ripple.cutoffA, 3.f, liveAmount) - controls.baseCutoff;
                        cutoffB += RippleSettings::cutoffAt(ripple.cutoffB, 1.6f, liveAmount) - controls.second.baseCutoff;
                        modulation += mod * (36.f * prior);
                    }
                    if (preceding > 0.f || prior > 0.f)
                    {
                        // The wheel only supplies an offset. Host automation stays in the base lane.
                        const auto from = ripple.levelAt(ripple.amount + preceding) - controls.second.level;
                        const auto to = ripple.levelAt(liveAmount) - controls.second.level;
                        for (int i = 0; i < n; ++i)
                        {
                            wheelLevels[i] = std::min(1.f, levels[1][i] + from + (to - from) * float(i + 1) / n);
                            if (auditionB) wheelLevels[i] *= secondMonitorGain[i];
                        }
                        secondLevels = wheelLevels;
                        voiceSecondActive = true;
                    }
                    v.previousRippleOffset = prior;
                    v.rippleOffset = std::abs(change) < 1.e-6f ? target : prior + modSlew[size_t(n)] * change;
                }
                else
                    v.previousRippleOffset = v.rippleOffset = 0.f;
                if (controls.stack.enabled && controls.harmonyDepth > 0.f && controls.stack.harmony < 1.f)
                {
                    const auto added = harmonySignal(v, master, wheel) * controls.harmonyDepth;
                    if (added > 0.f)
                    {
                        if (!performedStack) performedStack = controls.stack;
                        performedStack->harmony = std::min(1.f, controls.stack.harmony + added);
                    }
                }
                const auto keyDistance = float(v.note - filterKeyReference);
                const auto keySlew = modSlew[size_t(n)];
                auto modulationA = modulation + v.followFilterKey(keyDistance * controls.filterKeyTrack, keySlew);
                const auto modulationB = modulation + v.second.followFilterKey(keyDistance * controls.second.filterKeyTrack, keySlew);
                float pwmLfo[16];
                const auto noteFrames = elapsedSamples - v.lfoOnsetFrame;
                if (controls.usesPulseLfo)
                {
                    const double phaseStart = voiceLfoClock - v.lfoOrigin, advancePerSample = voiceAdvance / n;
                    for (int i = 0; i < n; ++i)
                        pwmLfo[i] = voiceLfoAt(voiceTiming, phaseStart + i * advancePerSample, i, noteFrames + uint64_t(i));
                }
                const float* pwm = controls.usesPulseLfo ? pwmLfo : nullptr;
                float sum[2][16]{};
                const bool layerAActive = v.amp.stage != Envelope::off;
                const bool layerBActive = voiceSecondActive && v.second.amp.stage != Envelope::off;
                const vectorFilter::Drive* voiceDrive[2]{drive[0], drive[1]};
                std::optional<std::array<vectorFilter::Drive, 16>> accented[2];
                if (v.accent.active())
                {
                    float noteAccent[16];
                    for (int i = 0; i < n; ++i) noteAccent[i] = v.accent.next();
                    // The filter moves at its existing control rate while drive shares the same per-note envelope.
                    if (cutoffDepth > 0.f)
                        modulationA += cutoffDepth * .5f * (noteAccent[0] + noteAccent[n - 1]);
                    for (int layer = 0; layer < 2; ++layer)
                        if (accentLayer[layer] && (layer == 0 ? layerAActive : layerBActive))
                        {
                            auto& shaping = accented[layer].emplace();
                            for (int i = 0; i < n; ++i)
                            {
                                const auto db = accentDepth[layer][i] * noteAccent[i];
                                const auto gain = baseDrive[layer][i];
                                // Retain the existing 18 dB drive limit and the phase-aligned nonlinear path.
                                const auto lifted = db == 0.f ? gain :
                                    juce::jlimit(0.f, 6.94328235f, (1.f + gain) * modRatios.read(db / 6.02059991f) - 1.f);
                                shaping[size_t(i)] = vectorFilter::Drive(lifted);
                            }
                            voiceDrive[layer] = shaping.data();
                        }
                }
                std::array<double, 16> driftA, driftB;
                const auto* aDrift = v.pitchDrift.prepare(controls.driftCents, n, layerAActive, driftA);
                const auto* bDrift = v.second.pitchDrift.prepare(controls.second.driftCents, n, layerBActive, driftB);
                auto layers = [&](auto routedTag) {
                    constexpr bool routed = decltype(routedTag)::value;
                    if(v.wasStack!=controls.stack.enabled)
                    {
                        v.wasStack=controls.stack.enabled;v.modelFade=64;
                        v.beforeModel[0]=v.previous[0];v.beforeModel[1]=v.previous[1];
                        if (v.wasStack)
                        {
                            v.stack = {};
                            v.stack.start(uint32_t(v.age * 2654435761u), elapsedSamples, hz, rate, controls.stack.phase,
                                          controls.stack.subFadeInMs, controls.stack.subStartDegrees, controls.stack.wingFadeInMs);
                        }
                    }
                    if (layerAActive)
                    {
                        if (controls.stack.enabled)
                            renderLayer<routed, true>(v, controls, hz, modulationA, v.velocity, envelopeVelocity[0],
                                cutoffA, levels[0], wet[0], slope[0], slopeMorph[0], n, sum, v.modulation[0], pwm, aDrift, voiceDrive[0], nullptr, &v.stack,
                                performedStack ? &*performedStack : &controls.stack);
                        else
                            renderLayer<routed>(v, controls, hz, modulationA, v.velocity, envelopeVelocity[0],
                                                cutoffA, levels[0], wet[0], slope[0], slopeMorph[0], n, sum, v.modulation[0], pwm, aDrift, voiceDrive[0], bass);
                    }
                    if (layerBActive)
                        renderLayer<routed>(v.second, controls.second, hz, modulationB, v.velocity, envelopeVelocity[1], cutoffB,
                                            secondLevels, wet[1], slope[1], slopeMorph[1], n, sum, v.modulation[1], pwm, bDrift, voiceDrive[1], bass);
                };
                if (routing)
                {
                    const auto local = controls.usesVoiceLfo ? voiceLfoAt(voiceTiming, voiceLfoClock - v.lfoOrigin, 0, noteFrames) : 0.f;
                    evaluateRoutes(v, float(mod), local, n);
                    layers(std::true_type{});
                    if (!voiceSecondActive && controls.usesSecondEnvelope)
                        for (int j = 0; j < n; ++j)
                        {
                            v.second.amp.next(controls.second.amp);
                            v.second.contour.next(controls.second.filter, controls.second.decayVelocity);
                        }
                }
                else
                {
                    layers(std::false_type{});
                    v.freshMod = false;
                }
                const auto note = float(v.note);
                if (!trackStereo || v.stereoNote < 0.f) v.stereoNote = note;
                for (int i = 0; i < n; ++i)
                {
                    float l=sum[0][i]+v.stealTail[0], r=sum[1][i]+v.stealTail[1];
                    if(v.modelFade){const float retained=v.modelFade--/64.f;l+=(v.beforeModel[0]-l)*retained;r+=(v.beforeModel[1]-r)*retained;}
                    v.previous[0] = l;
                    v.previous[1] = r;
                    v.stealTail[0] *= .97f;
                    v.stealTail[1] *= .97f;
                    if (right)
                    {
                        if (trackStereo)
                        {
                            // Legato notes can reuse a voice. Slew their key position so the stereo image follows without a step.
                            const auto movement = note - v.stereoNote;
                            v.stereoNote = std::abs(movement) < 1.e-4f ? note : v.stereoNote + pulseSmoothing * movement;
                            const auto below = std::clamp((widthPivot[i] - v.stereoNote) / 12.f, 0.f, 1.f);
                            const auto narrowing = widthDepth[i] * below * below * (3.f - 2.f * below);
                            if (narrowing > 0.f)
                            {
                                const auto mid = .5f * (l + r);
                                const auto side = .5f * (l - r) * (1.f - narrowing);
                                l = mid + side;
                                r = mid - side;
                            }
                        }
                        dryLeft[i] += l;
                        dryRight[i] += r;
                    }
                    else
                        dryLeft[i] += .5f * (l + r);
                }
                if (v.amp.stage == Envelope::off && (!voiceSecondActive || v.second.amp.stage == Envelope::off))
                    v = {};
            }
            // Fade the pitched voices before the delay so both channels keep their existing echo history.
            for (int i = 0; i < n && modeFadeRemaining > 0; ++i)
            {
                const auto t = float(modeFadeFrames - modeFadeRemaining--) / float(modeFadeFrames - 1);
                const auto blend = t * t * (3.f - 2.f * t);
                const auto oldLeft = renderOutgoing ? outgoingLeft[i] : modeFadeAnchor[0];
                left[start + i] = oldLeft + blend * (left[start + i] - oldLeft);
                if (right)
                {
                    const auto oldRight = renderOutgoing ? outgoingRight[i] : modeFadeAnchor[1];
                    right[start + i] = oldRight + blend * (right[start + i] - oldRight);
                }
            }
            lastPitchedSample = {left[start + n - 1], right ? right[start + n - 1] : left[start + n - 1]};
            if (soundingStrikes != 0)
                for (int i = 0; i < n; ++i)
                {
                    float dead = 0.f;
                    for (auto& strike : strikes)
                        if (strike.remaining > 0)
                        {
                            dead += strike.next();
                            if (strike.remaining == 0) --soundingStrikes;
                        }
                    if (dead != 0.f)
                    {
                        left[start + i] += dead;
                        if (right) right[start + i] += dead;
                    }
                }
            voiceLfoClock += voiceAdvance;
            voiceLfoClock -= std::floor(voiceLfoClock);
            if(morphFrames){morphElapsed+=n;morphCountdown-=n;}
            start += n;elapsedSamples+=uint64_t(n);
        }
    }
    void effects(juce::AudioBuffer<float> &buf)
    {
        const int length = delay.getNumSamples();
        if (length <= 1)
            return;
        auto *left = buf.getWritePointer(0);
        auto *right = buf.getNumChannels() > 1 ? buf.getWritePointer(1) : nullptr;
        const bool fold = right && (monitorMono.isSmoothing() || monitorMono.getCurrentValue() != 0.f);
        float maxL = 0, maxR = 0;
        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            float dry[2]{left[i], right ? right[i] : left[i]};
            const float time = tap.getNextValue(), wet = mix.getNextValue(), fb = feedback.getNextValue(),
                        gain = volume.getNextValue();
            float echo[2];
            for (int c = 0; c < 2; ++c)
            {
                float idx = delayWrite - time * (c == 0 ? 1.f : .75f);
                if (idx < 0)
                    idx += length;
                const int a = juce::jlimit(0, length - 1, (int)idx), b = a + 1 == length ? 0 : a + 1;
                const auto *line = delay.getReadPointer(c);
                echo[c] = line[a] + (idx - a) * (line[b] - line[a]);
                feedbackTone[c] += feedbackPole * (echo[c] - feedbackTone[c]);
            }
            for (int c = 0; c < 2; ++c)
                delay.getWritePointer(c)[delayWrite] = dry[c] + fb * feedbackTone[1 - c];
            if (++delayWrite == length)
                delayWrite = 0;
            float l = ceiling((dry[0] * (1.f - wet * .45f) + wet * echo[0]) * gain);
            float r = ceiling((dry[1] * (1.f - wet * .45f) + wet * echo[1]) * gain);
            if (fold)
            {
                const auto amount = monitorMono.getNextValue();
                const float mid = .5f * (l + r);
                if (amount >= 1.f) l = r = mid;
                else
                {
                    l += amount * (mid - l);
                    r += amount * (mid - r);
                }
            }
            left[i] = right ? l : .5f * (l + r);
            if (right)
                right[i] = r;
            maxL = std::max(maxL, std::abs(l));
            maxR = std::max(maxR, std::abs(r));
        }
        const float fall = (float)std::exp(-buf.getNumSamples() / (.16 * rate));
        peaks[0].store(std::max(maxL, peaks[0].load(std::memory_order_relaxed) * fall), std::memory_order_relaxed);
        peaks[1].store(std::max(maxR, peaks[1].load(std::memory_order_relaxed) * fall), std::memory_order_relaxed);
    }
    void publishVoices()
    {
        uint64_t bits[2]{};
        int count = 0;
        float rippleOffset = 0.f;
        for (const auto &v : voices)
            if (v.note >= 0)
            {
                ++count;
                rippleOffset = std::max(rippleOffset, v.rippleOffset);
                if (v.held || (v.amp.stage != Envelope::off && v.amp.stage != Envelope::release) ||
                    ((controls.second.level > 0 || v.rippleOffset > 0.f) && v.second.amp.stage != Envelope::off &&
                     v.second.amp.stage != Envelope::release))
                    bits[v.note / 64] |= uint64_t(1) << (v.note % 64);
            }
        for (size_t i = 0; i < 2; ++i)
            keys[i].store(bits[i], std::memory_order_relaxed);
        active.store(count, std::memory_order_relaxed);
        publishedRippleOffset.store(rippleOffset, std::memory_order_relaxed);
    }
};

VectorSynth::VectorSynth()
    : AudioProcessor(BusesProperties().withOutput("Main", juce::AudioChannelSet::stereo(), true)),
      state(*this, nullptr, "VECTORPOLY", createLayout()), dsp(std::make_unique<Dsp>())
{
    for (int i = 0; i < numParams; ++i)
        dsp->raw[(size_t)i] = state.getRawParameterValue(parameters[i].id);
    dsp->controls.update(dsp->values, dsp->rate, dsp->values[rippleSaw] * .01f);
    static_cast<void>(programs());
    static_cast<void>(vectorStack::DecimatorDesign::get());
}
VectorSynth::~VectorSynth() = default;
bool VectorSynth::isBusesLayoutSupported(const BusesLayout &layout) const
{
    const auto out = layout.getMainOutputChannelSet();
    return layout.inputBuses.isEmpty() &&
           (out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono());
}
void VectorSynth::prepareToPlay(double rate, int)
{
    dsp->syncTables = &vectorSync::TableBank::get();
    dsp->rate = juce::jlimit(1000., 768000., rate);
    dsp->modeFadeFrames = int(std::round(.004 * dsp->rate));
    dsp->values=dsp->currentValues();
    dsp->cornerRevision=~0u;dsp->corners.read(dsp->audioCorners,dsp->cornerRevision);
    dsp->audible=dsp->morphFrom=dsp->morphTo=blendTimbre(dsp->values,dsp->audioCorners);
    dsp->morphFrames=dsp->morphElapsed=dsp->morphCountdown=0;
    dsp->controls.update(dsp->audible, dsp->rate, dsp->audible[rippleSaw] * .01f);
    for (size_t n = 0; n < dsp->modSlew.size(); ++n)
        dsp->modSlew[n] = float(1. - std::exp(-double(n) / (.006 * dsp->rate)));
    dsp->pulseSmoothing = float(-std::expm1(-1. / (.004 * dsp->rate)));
    dsp->sawSmoothing = float(-std::expm1(-1. / (.008 * dsp->rate)));
    dsp->sawSpacingStep = float(vectorSaw::edgeMotionHz * vectorSaw::degreesPerCycle / dsp->rate);
    dsp->noisePole = float(-std::expm1(-juce::MathConstants<double>::twoPi * 1400. / dsp->rate));
    dsp->noiseMakeup = std::clamp(std::sqrt((2.f - dsp->noisePole) / dsp->noisePole), 1.f, 4.f);
    dsp->phaseOffset.reset(dsp->rate, .012);
    dsp->gridMix.reset(dsp->rate, .012);
    dsp->globalContour.reset(dsp->rate, .012);
    dsp->cutoffLfoDepth.reset(dsp->rate, .012);
    dsp->rippleAmount.reset(dsp->rate, .012);
    dsp->lfoDivisionFade.reset(dsp->rate, .012);
    dsp->voiceFade.reset(dsp->rate, .018);
    dsp->delay.setSize(2, (int)std::ceil(dsp->rate * 1.015) + 3);
    dsp->smoothFactor = (float)(1. - std::exp(-16. / (.015 * dsp->rate)));
    dsp->feedbackPole = (float)(1. - std::exp(-juce::MathConstants<double>::twoPi * 3600. / dsp->rate));
    for (auto &wet : dsp->filterWet)
        wet.reset(dsp->rate, .002);
    for (auto &slope : dsp->filterSteep)
        slope.reset(dsp->rate, .012);
    for (auto& morph : dsp->filterMorph)
        morph.reset(dsp->rate, .012);
    for (auto& drive : dsp->filterDrive)
        drive.reset(dsp->rate, .018);
    for (auto& drive : dsp->accentDrive)
        drive.reset(dsp->rate, .018);
    dsp->accentCutoff.reset(dsp->rate, .018);
    for (auto& response : dsp->filterVelocity)
        response.reset(dsp->rate, .018);
    for (auto &gain : dsp->layerLevel)
        gain.reset(dsp->rate, .008);
    for (auto& gain : dsp->monitorLayer)
        gain.reset(dsp->rate, .012);
    dsp->monitorMono.reset(dsp->rate, .012);
    dsp->stereoDepth.reset(dsp->rate, .012);
    dsp->stereoPivot.reset(dsp->rate, .012);
    dsp->bassAnchor.reset(dsp->rate, .012);
    dsp->tap.reset(dsp->rate, .045);
    dsp->mix.reset(dsp->rate, .02);
    dsp->volume.reset(dsp->rate, .015);
    dsp->feedback.reset(dsp->rate, .02);
    dsp->reset();
}
void VectorSynth::releaseResources()
{
    dsp->reset();
}
void VectorSynth::reset()
{
    dsp->reset();
}
void VectorSynth::setArpTrace(ArpTrace* sink) noexcept
{
    dsp->tracedNote.reset();
    dsp->arpTrace = isNonRealtime() ? sink : nullptr;
}
void VectorSynth::processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    const bool offline = isNonRealtime();
    const auto monitoring = !offline && editorOpen.load(std::memory_order_relaxed)
        ? dsp->editorMonitor.load(std::memory_order_relaxed) : 0u;
    dsp->updateMonitoring(monitoring, offline);
    dsp->measureRoutes = dsp->showRoutes.load(std::memory_order_relaxed);
    if (dsp->measureRoutes)
        dsp->blockRoute.fill(0.f);
    if (dsp->arpTrace)
    {
        const auto* head = getPlayHead();
        const auto position = head ? head->getPosition() : juce::Optional<juce::AudioPlayHead::PositionInfo>{};
        const auto sample = position ? position->getTimeInSamples() : juce::Optional<std::int64_t>{};
        dsp->traceBlockFrame = sample ? *sample : std::int64_t(dsp->elapsedSamples);
        dsp->tracePosition(0);
    }
    dsp->readParameters(programRevision);
    if (dsp->controls.order || dsp->controls.lfoDivision || dsp->controls.voiceDivision ||
        dsp->pendingLfoDivision || dsp->lfoDivisionFade.isSmoothing() ||
        dsp->controls.deadNotes || dsp->hasDeadNotes())
    {
        auto *head = getPlayHead();
        dsp->clock(head ? head->getPosition() : juce::Optional<juce::AudioPlayHead::PositionInfo>{},
                   buffer.getNumSamples());
    }
    else
        dsp->transport.valid = false;
    dsp->updateVoiceTiming();
    dsp->consumeKeyboard();
    if (buffer.getNumChannels() == 0 || buffer.getNumSamples() == 0)
    {
        for (const auto e : midi)
            if (e.numBytes <= 3)
                dsp->handle(e.getMessage());
        dsp->publishVoices();
        midi.clear();
        return;
    }
    int cursor = 0;
    for (const auto e : midi)
    {
        if (e.numBytes > 3 || e.samplePosition >= buffer.getNumSamples())
            continue;
        const int next = juce::jlimit(cursor, buffer.getNumSamples(), e.samplePosition);
        dsp->playRange(buffer, cursor, next);
        dsp->tracePosition(next);
        dsp->handle(e.getMessage());
        cursor = next;
    }
    dsp->playRange(buffer, cursor, buffer.getNumSamples());
    dsp->effects(buffer);
    if (dsp->measureRoutes)
        for (size_t i = 0; i < dsp->blockRoute.size(); ++i)
            dsp->routePeaks[i].store(dsp->blockRoute[i], std::memory_order_relaxed);
    dsp->publishVoices();
    midi.clear();
}
float VectorSynth::routeActivity(int slot) const noexcept
{
    return juce::isPositiveAndBelow(slot, vectorMod::slots)
               ? dsp->routePeaks[size_t(slot)].load(std::memory_order_relaxed)
               : 0.f;
}
void VectorSynth::showRouteActivity(bool show) noexcept
{
    dsp->showRoutes.store(show, std::memory_order_relaxed);
}
int VectorSynth::lastKeyLift() const noexcept {return dsp->publishedLift.load(std::memory_order_relaxed);}
int VectorSynth::arpStep() const noexcept
{
    return dsp->publishedStep.load(std::memory_order_relaxed);
}
int VectorSynth::arpNote() const noexcept
{
    return dsp->publishedNote.load(std::memory_order_relaxed);
}
float VectorSynth::arpTempo() const noexcept
{
    return dsp->publishedTempo.load(std::memory_order_relaxed);
}
int VectorSynth::getNumPrograms()
{
    // Keep the original automation steps in the VST3 Program parameter.
    return wrapperType == wrapperType_VST3 ? legacyVstPrograms : factoryProgramCount();
}
int VectorSynth::getCurrentProgram()
{
    const auto index = currentFactoryProgram();
    return index < getNumPrograms() ? index : 0;
}
const juce::String VectorSynth::getProgramName(int i)
{
    return juce::isPositiveAndBelow(i, getNumPrograms()) ? factoryProgramName(i) : juce::String{};
}
void VectorSynth::setCurrentProgram(int i)
{
    if (juce::isPositiveAndBelow(i, getNumPrograms())) selectFactoryProgram(i);
}
int VectorSynth::factoryProgramCount() const
{
    return int(programs().size());
}
juce::String VectorSynth::factoryProgramName(int i) const
{
    return juce::isPositiveAndBelow(i, factoryProgramCount()) ? programs()[size_t(i)].name : juce::String{};
}
void VectorSynth::selectFactoryProgram(int i)
{
    if (!juce::isPositiveAndBelow(i, factoryProgramCount()))
        return;
    programRevision.fetch_add(1, std::memory_order_acq_rel);
    for (int p = 0; p < numParams; ++p)
    {
        auto *parameter = state.getParameter(parameters[p].id);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(programs()[(size_t)i].values[(size_t)p]));
    }
    dsp->corners.replace(programs()[size_t(i)].corners,factoryCornerNames(i));
    program.store(i, std::memory_order_relaxed);
    programRevision.fetch_add(1, std::memory_order_release);
}
void VectorSynth::getStateInformation(juce::MemoryBlock &bytes)
{
    const juce::ScopedLock lock(dsp->comparisonWriters);
    auto copy = state.copyState();
    copy.setProperty("program", currentFactoryProgram(), nullptr);
    vectorMorph::save(copy,dsp->corners.copy());
    const auto names=dsp->corners.labels();
    for(int i=0;i<4;++i)
    {
        auto id=juce::Identifier("morphLabel"+juce::String(i+1));
        if(names[size_t(i)].isNotEmpty())copy.setProperty(id,names[size_t(i)],nullptr);
        else copy.removeProperty(id,nullptr);
    }
    if (dsp->parkedComparison)
        copy.setProperty(comparisonProperty, encodeComparison(activeComparisonSlot(), *dsp->parkedComparison), nullptr);
    writeMacroNames(copy, dsp->macroNamesFor(programRevision.load(std::memory_order_acquire), currentFactoryProgram()), false);
    writeMacroNames(copy, dsp->parkedComparison ? dsp->parkedComparison->macroNames : MacroNames{}, true);
    if (auto xml = copy.createXml())
        copyXmlToBinary(*xml, bytes);
}
void VectorSynth::setStateInformation(const void *data, int size)
{
    if (auto xml = getXmlFromBinary(data, size); xml && xml->hasTagName("VECTORPOLY"))
    {
        auto tree = juce::ValueTree::fromXml(*xml);
        vectorMorph::Bank bank;
        if(!vectorMorph::load(tree,bank) || !validBank(bank))return;
        int activeSlot = 0;
        auto parked = decodeComparison(tree[comparisonProperty].toString(), *this, activeSlot);
        auto names = takeMacroNames(tree, false);
        auto parkedNames = takeMacroNames(tree, true);
        if (parked) parked->macroNames = std::move(parkedNames);
        tree.removeProperty(comparisonProperty, nullptr);
        // Older patches have no performance controls. Loading one must reset a previously active latch/glide.
        for (int i = voiceMode; i < numParams; ++i)
            if (!tree.getChildWithProperty("id", parameters[i].id).isValid())
            {
                juce::ValueTree param("PARAM");
                param.setProperty("id", parameters[i].id, nullptr);
                param.setProperty("value", parameters[i].initial, nullptr);
                tree.appendChild(param, nullptr);
            }
        const int selected = juce::jlimit(0, factoryProgramCount() - 1, (int)tree.getProperty("program", 0));
        const juce::ScopedLock lock(dsp->comparisonWriters);
        programRevision.fetch_add(1, std::memory_order_acq_rel);
        state.replaceState(tree);
        vectorMorph::Store::Labels labels;
        for(int i=0;i<4;++i)if(bank.mask&(1u<<i))labels[size_t(i)]=tree["morphLabel"+juce::String(i+1)].toString().trim().substring(0,32);
        dsp->corners.replace(bank,labels);
        program.store(selected);
        dsp->macroLabels = std::move(names);
        dsp->macroLabelRevision = programRevision.load(std::memory_order_relaxed) + 1u;
        programRevision.fetch_add(1, std::memory_order_release);
        dsp->parkedComparison = std::move(parked);
        dsp->comparisonSlot.store(activeSlot, std::memory_order_relaxed);
    }
}

VectorSynth::MacroNames VectorSynth::macroNames() const
{
    const juce::ScopedLock lock(dsp->comparisonWriters);
    return dsp->macroNamesFor(programRevision.load(std::memory_order_acquire), currentFactoryProgram());
}

void VectorSynth::setMacroName(int index, const juce::String& text)
{
    if (!juce::isPositiveAndBelow(index, vectorMod::macros)) return;
    auto name = cleanMacroName(index, text);
    {
        const juce::ScopedLock lock(dsp->comparisonWriters);
        const auto revision = programRevision.load(std::memory_order_acquire);
        if (revision & 1u) return;
        if (dsp->macroLabelRevision != revision)
        {
            dsp->macroLabels = factoryMacroNames(currentFactoryProgram());
            dsp->macroLabelRevision = revision;
        }
        if (name == dsp->macroLabels[size_t(index)]) return;
        dsp->macroLabels[size_t(index)] = std::move(name);
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

int VectorSynth::activeComparisonSlot() const noexcept
{
    return dsp->comparisonSlot.load(std::memory_order_relaxed);
}

void VectorSynth::selectComparisonSlot(int slot)
{
    if (!juce::isPositiveAndBelow(slot, 2))
        return;
    bool changedProgram = false;
    {
        const juce::ScopedLock lock(dsp->comparisonWriters);
        if (slot == activeComparisonSlot())
            return;
        const auto revision = programRevision.load(std::memory_order_acquire);
        if (revision & 1u)
            return;
        auto current = dsp->captureComparison(*this);
        if (programRevision.load(std::memory_order_acquire) != revision)
            return;
        if (auto &parked = dsp->parkedComparison)
        {
            programRevision.fetch_add(1, std::memory_order_acq_rel);
            for (int i = 0; i < numParams; ++i)
            {
                auto *parameter = state.getParameter(parameters[i].id);
                const auto value = parked->normalised[size_t(i)];
                if (parameter->getValue() != value)
                    parameter->setValueNotifyingHost(value);
            }
            dsp->corners.replace(parked->bank, parked->labels);
            changedProgram = parked->program != current.program;
            program.store(parked->program, std::memory_order_relaxed);
            dsp->macroLabels = parked->macroNames;
            dsp->macroLabelRevision = programRevision.load(std::memory_order_relaxed) + 1u;
            programRevision.fetch_add(1, std::memory_order_release);
        }
        dsp->parkedComparison = std::move(current);
        dsp->comparisonSlot.store(slot, std::memory_order_relaxed);
    }
    updateHostDisplay(ChangeDetails{}.withProgramChanged(changedProgram).withNonParameterStateChanged(true));
}

void VectorSynth::copyComparisonToOtherSlot()
{
    {
        const juce::ScopedLock lock(dsp->comparisonWriters);
        const auto revision = programRevision.load(std::memory_order_acquire);
        if (revision & 1u)
            return;
        auto current = dsp->captureComparison(*this);
        if (programRevision.load(std::memory_order_acquire) != revision)
            return;
        dsp->parkedComparison = std::move(current);
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

double VectorSynth::getTailLengthSeconds() const
{
    const double maxLift=std::exp2(std::max(0.f,dsp->raw[liftAmp]->load(std::memory_order_relaxed)));
    if(dsp->corners.used())
    {
        const auto base=dsp->currentValues();
        vectorMorph::Bank bank;unsigned seen=~0u;
        if(!dsp->corners.read(bank,seen))return 9.*maxLift+40.; // Conservative while a new patch is being published.
        float release=std::max(base[ampR],base[layerBAmpR]), wet=base[delayMix], fb=base[delayFeedback];
        for(int i=0;i<4;++i)if(bank.mask&(1u<<i))
            for(size_t j=0;j<timbreFields.size();++j)
            {
                const float v=bank.tones[size_t(i)][j];
                if(timbreFields[j]==ampR||timbreFields[j]==layerBAmpR)release=std::max(release,v);
                if(timbreFields[j]==delayMix)wet=std::max(wet,v);
                if(timbreFields[j]==delayFeedback)fb=std::max(fb,v);
            }
        const double gain=.01*fb;
        const double repeats=wet<=0?0.:gain<=.0001?1.:1.+std::ceil(std::log(.0001)/std::log(gain));
        return release*.001*maxLift + repeats*base[delayTime]*.001;
    }
    const double firstRelease = dsp->raw[ampR]->load(std::memory_order_relaxed);
    const bool wheelOpensLayer = dsp->raw[voiceModel]->load(std::memory_order_relaxed) > .5f &&
                                 dsp->raw[rippleWheelDepth]->load(std::memory_order_relaxed) > 0.f;
    const double secondRelease = (dsp->raw[gainLayerB]->load(std::memory_order_relaxed) > 0 || wheelOpensLayer)
                                     ? dsp->raw[layerBAmpR]->load(std::memory_order_relaxed)
                                     : 0.;
    const double release = std::max(firstRelease, secondRelease) * .001*maxLift;
    const double wet = dsp->raw[delayMix]->load(std::memory_order_relaxed) * .01;
    if (wet <= 0.)
        return release;
    const double feedbackGain = dsp->raw[delayFeedback]->load(std::memory_order_relaxed) * .01;
    const double repeats = feedbackGain <= .0001 ? 1. : 1. + std::ceil(std::log(.0001) / std::log(feedbackGain));
    return release + repeats * dsp->raw[delayTime]->load(std::memory_order_relaxed) * .001;
}
float VectorSynth::outputPeak(int channel) const noexcept
{
    return juce::isPositiveAndBelow(channel, 2) ? dsp->peaks[channel].load(std::memory_order_relaxed) : 0.f;
}
float VectorSynth::liveRippleOffset() const noexcept
{
    return dsp->publishedRippleOffset.load(std::memory_order_relaxed);
}
int VectorSynth::activeVoices() const noexcept
{
    return dsp->active.load(std::memory_order_relaxed);
}
bool VectorSynth::keyDown(int note) const noexcept
{
    return juce::isPositiveAndBelow(note, 128) &&
           (dsp->keys[(size_t)(note / 64)].load(std::memory_order_relaxed) & (uint64_t(1) << (note % 64)));
}
void VectorSynth::keyboardNote(int note, bool down, float velocity) noexcept
{
    if (!juce::isPositiveAndBelow(note, 128))
        return;
    const auto target = dsp->fifo.write(1);
    if (target.blockSize1 + target.blockSize2 == 1)
    {
        const int pos = target.blockSize1 ? target.startIndex1 : target.startIndex2;
        dsp->guiEvents[(size_t)pos] = {note, down, juce::jlimit(.01f, 1.f, velocity)};
    }
    else
        dsp->keyboardPanic.store(true, std::memory_order_release);
}
void VectorSynth::setEditorOpen(bool open) noexcept
{
    editorOpen.store(open, std::memory_order_relaxed);
    if (!open)
    {
        dsp->editorMonitor.store(0, std::memory_order_relaxed);
        dsp->keyboardPanic.store(true, std::memory_order_release);
    }
}
void VectorSynth::setEditorMonitoring(MonitorLayer layer, bool mono) noexcept
{
    dsp->editorMonitor.store(unsigned(layer) | (mono ? 4u : 0u), std::memory_order_relaxed);
}
std::optional<VectorSynth::LayerTone> VectorSynth::captureLayerTone(bool layerB) const
{
    LayerTone tone;
    static_assert(std::tuple_size_v<decltype(tone.values)> == std::size(layerToneFields));
    const auto revision = programRevision.load(std::memory_order_acquire);
    if (revision & 1u) return std::nullopt;
    for (size_t i = 0; i < tone.values.size(); ++i)
    {
        const auto& pair = layerToneFields[i];
        const auto id = layerB ? pair.second : pair.first;
        const auto value = dsp->raw[id]->load(std::memory_order_relaxed);
        tone.values[i] = std::isfinite(value) ? value : parameters[id].initial;
    }
    if (programRevision.load(std::memory_order_acquire) != revision) return std::nullopt;
    return tone;
}
VectorSynth::LayerTonePaste VectorSynth::pasteLayerTone(bool layerB, const LayerTone& tone)
{
    bool changed = false, limited = false;
    for (size_t i = 0; i < tone.values.size(); ++i)
    {
        const auto& pair = layerToneFields[i];
        const auto id = layerB ? pair.second : pair.first;
        const auto& definition = parameters[id];
        auto* parameter = state.getParameter(definition.id);
        const auto physical = juce::jlimit(definition.low, definition.high, tone.values[i]);
        if ((id == aUnison || id == bUnison) && tone.values[i] > definition.high) limited = true;
        const auto normalised = parameter->convertTo0to1(physical);
        if (std::abs(parameter->getValue() - normalised) < 1.e-7f) continue;
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(normalised);
        parameter->endChangeGesture();
        changed = true;
    }
    return limited ? LayerTonePaste::unisonLimited : changed ? LayerTonePaste::pasted : LayerTonePaste::unchanged;
}
bool VectorSynth::wantsAudition() const noexcept
{
    return editorOpen.load(std::memory_order_relaxed) || activeVoices() > 0 || outputPeak(0) > .0001f ||
           outputPeak(1) > .0001f;
}
bool VectorSynth::hasMorphCorner(int corner) const noexcept
{
    return juce::isPositiveAndBelow(corner,4) && (dsp->corners.used()&(1u<<corner));
}
void VectorSynth::captureMorphCorner(int corner)
{
    if(!juce::isPositiveAndBelow(corner,4))return;
    auto tone=captureTone(dsp->currentValues());
    dsp->corners.set(corner,&tone);
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}
void VectorSynth::clearMorphCorner(int corner)
{
    if(!juce::isPositiveAndBelow(corner,4))return;
    dsp->corners.set(corner,nullptr);
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}
bool VectorSynth::recallMorphCorner(int corner)
{
    if(!hasMorphCorner(corner))return false;
    const auto bank=dsp->corners.copy();
    for(size_t i=0;i<timbreFields.size();++i)
    {
        auto* p=state.getParameter(parameters[timbreFields[i]].id);
        const auto value=p->convertTo0to1(bank.tones[size_t(corner)][i]);
        if(std::abs(p->getValue()-value)<1.e-7f)continue;
        p->beginChangeGesture();p->setValueNotifyingHost(value);p->endChangeGesture();
    }
    return true;
}
juce::String VectorSynth::morphCornerName(int corner) const
{
    return juce::isPositiveAndBelow(corner,4)?dsp->corners.labels()[size_t(corner)]:juce::String{};
}
void VectorSynth::nameMorphCorner(int corner,const juce::String& text)
{
    if(!hasMorphCorner(corner))return;
    dsp->corners.name(corner,text);
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}
float VectorSynth::morphedValue(const juce::String& id) const
{
    const auto value=blendTimbre(dsp->currentValues(),dsp->corners.copy());
    for(int i=0;i<numParams;++i)if(id==parameters[i].id)return value[size_t(i)];
    return 0.f;
}
juce::String VectorSynth::morphCornerSummary(int corner) const
{
    if(!hasMorphCorner(corner))return "Uses live knobs";
    auto base=dsp->currentValues();
    const auto stored=dsp->corners.copy();
    const auto& tone=stored.tones[size_t(corner)];
    for(size_t i=0;i<timbreFields.size();++i)base[timbreFields[i]]=tone[i];
    return "A "+juce::String(base[cutoff],0)+" Hz   /   B "+juce::String(base[layerBCutoff],0)+" Hz";
}
bool VectorSynth::programIsEdited() const noexcept
{
    const auto macros = macroNames();
    if (std::any_of(macros.begin(), macros.end(), [](const auto& name) { return name.isNotEmpty(); }))
        return true;
    const auto& factory=programs()[(size_t)program.load(std::memory_order_relaxed)];
    if(factory.corners.mask || dsp->corners.used())
        if(!(dsp->corners.copy()==factory.corners) || dsp->corners.labels()!=factoryCornerNames(program.load(std::memory_order_relaxed)))return true;
    const auto &preset = factory.values;
    for (size_t i = 0; i < preset.size(); ++i)
        if (std::abs(dsp->raw[i]->load(std::memory_order_relaxed) - preset[i]) > .55f * parameters[i].step)
            return true;
    return false;
}
juce::AudioProcessorEditor *VectorSynth::createEditor()
{
    return makeVectorEditor(*this).release();
}
std::unique_ptr<juce::AudioProcessor> createVectorSynth()
{
    return std::make_unique<VectorSynth>();
}
} // namespace studio
