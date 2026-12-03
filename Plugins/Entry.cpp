// Each module links its own processor. The DAW's runtime device registry belongs to the host.
#include "Processor.h"
#if STUDIO_ENTRY_Meridian
#include "Meridian.h"
#elif STUDIO_ENTRY_TideRider
#include "Rider.h"
#elif STUDIO_ENTRY_Halo
#include "Halo.h"
#elif STUDIO_ENTRY_Beacon
#include "Beacon.h"
#elif STUDIO_ENTRY_Parallax
#include "Parallax.h"
#elif STUDIO_ENTRY_Prism
#include "Multiband.h"
#elif STUDIO_ENTRY_Spectral
#include "ParametricEQ.h"
#elif STUDIO_ENTRY_VectorPoly
#include "VectorSynth.h"
#elif STUDIO_ENTRY_Echo
#include "Echo.h"
#elif STUDIO_ENTRY_Alloy
#include "AlloySaturator.h"
#elif STUDIO_ENTRY_Pulse
#include "PulseDuck.h"
#elif STUDIO_ENTRY_Crest
#include "CrestTransient.h"
#elif STUDIO_ENTRY_Pendulum
#include "PendulumPan.h"
#elif STUDIO_ENTRY_Orbit || STUDIO_ENTRY_Sweep || STUDIO_ENTRY_Grain
#include "MotionEffects.h"
#endif

juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter()
{
#if STUDIO_ENTRY_Meridian
    return new studio::meridian::Processor();
#elif STUDIO_ENTRY_TideRider
    return new studio::rider::Processor();
#elif STUDIO_ENTRY_Ember
    return studio::devices::makeInstrument(studio::devices::Kind::synth).release();
#elif STUDIO_ENTRY_Drift
    return studio::devices::makeInstrument(studio::devices::Kind::pad).release();
#elif STUDIO_ENTRY_Contour
    return studio::devices::makeToneEffect(studio::devices::Kind::eq).release();
#elif STUDIO_ENTRY_Press
    return studio::devices::makeToneEffect(studio::devices::Kind::compressor).release();
#elif STUDIO_ENTRY_Beacon
    return studio::devices::makeBeacon().release();
#elif STUDIO_ENTRY_Parallax
    return new studio::parallax::Processor();
#elif STUDIO_ENTRY_Prism
    return studio::createMultiband().release();
#elif STUDIO_ENTRY_Spectral
    return studio::createParametricEQ().release();
#elif STUDIO_ENTRY_Halo
    return new studio::halo::Processor();
#elif STUDIO_ENTRY_Echo
    return studio::devices::makeEcho().release();
#elif STUDIO_ENTRY_Alloy
    return studio::devices::makeAlloySaturator().release();
#elif STUDIO_ENTRY_Pulse
    return studio::devices::makePulseDuck().release();
#elif STUDIO_ENTRY_Crest
    return studio::devices::makeCrestTransient().release();
#elif STUDIO_ENTRY_Pendulum
    return studio::devices::makePendulumPan().release();
#elif STUDIO_ENTRY_Orbit
    return studio::devices::makeMotionEffect(studio::devices::MotionEffectKind::chorus).release();
#elif STUDIO_ENTRY_Sweep
    return studio::devices::makeMotionEffect(studio::devices::MotionEffectKind::flanger).release();
#elif STUDIO_ENTRY_Grain
    return studio::devices::makeMotionEffect(studio::devices::MotionEffectKind::crusher).release();
#elif STUDIO_ENTRY_VectorPoly
    auto synth=studio::createVectorSynth();
    for(int i=0;i<synth->getNumPrograms();++i)
        if(synth->getProgramName(i)=="Stack / Aurora Ceiling"){synth->setCurrentProgram(i);break;}
    return synth.release();
#else
#error "A plug-in target must select a processor."
#endif
}
