#include "Rider.h"
#include "Meridian.h"
#include "Beacon.h"
#include "Halo.h"
#include "Builtins.h"
#include "Echo.h"
#include "AlloySaturator.h"
#include "PulseDuck.h"
#include "CrestTransient.h"
#include "PendulumPan.h"
#include "MotionEffects.h"
#include "Multiband.h"
#include "Parallax.h"
#include "ParametricEQ.h"
#include "Processor.h"
#include "VectorSynth.h"
#include <optional>

namespace studio::devices
{
std::unique_ptr<juce::AudioProcessor> makeEffect(Kind kind)
{
    return kind == Kind::limiter ? makeBeacon() : makeToneEffect(kind);
}
} // namespace studio::devices

namespace studio
{
static std::optional<devices::Kind> kindFor(juce::String id)
{
    if (id.startsWith("builtin:"))
        id = id.substring(8);
    if (id == "synth")
        return devices::Kind::synth;
    if (id == "pad")
        return devices::Kind::pad;
    if (id == "eq")
        return devices::Kind::eq;
    if (id == "compressor")
        return devices::Kind::compressor;
    if (id == "limiter")
        return devices::Kind::limiter;
    return {};
}

std::unique_ptr<juce::AudioProcessor> createBuiltin(const juce::String &id)
{
    const auto name = id.startsWith("builtin:") ? id.substring(8) : id;
    if(name=="meridian")return std::make_unique<meridian::Processor>();
    if(name=="tide-rider")return std::make_unique<rider::Processor>();
    if (name == "parallax")
        return std::make_unique<parallax::Processor>();
    if (name == "multiband")
        return createMultiband();
    if (name == "reverb")
        return std::make_unique<halo::Processor>();
    if (name == "echo") return devices::makeEcho();
    if (name == "chorus") return devices::makeMotionEffect(devices::MotionEffectKind::chorus);
    if (name == "flanger") return devices::makeMotionEffect(devices::MotionEffectKind::flanger);
    if (name == "crusher") return devices::makeMotionEffect(devices::MotionEffectKind::crusher);
    if (name == "saturator") return devices::makeAlloySaturator();
    if (name == "pulse-duck") return devices::makePulseDuck();
    if (name == "transient") return devices::makeCrestTransient();
    if (name == "pendulum") return devices::makePendulumPan();
    if (name == "spectral-eq")
        return createParametricEQ();
    if (name == "vector")
        return createVectorSynth();
    if (auto kind = kindFor(id))
        return *kind == devices::Kind::synth || *kind == devices::Kind::pad ? devices::makeInstrument(*kind)
                                                                            : devices::makeEffect(*kind);
    return {};
}

juce::String builtinName(const juce::String &id)
{
    const auto name = id.startsWith("builtin:") ? id.substring(8) : id;
    if(name=="meridian")return "Meridian";
    if(name=="tide-rider")return "Tide Rider";
    if (name == "parallax")
        return "Parallax";
    if (name == "multiband")
        return "Prism Multiband";
    if (name == "reverb")
        return "Halo Reverb";
    if (name == "echo") return "Echo Delay";
    if (name == "chorus") return "Orbit Chorus";
    if (name == "flanger") return "Sweep Flanger";
    if (name == "crusher") return "Grain Crusher";
    if (name == "saturator") return "Alloy Saturator";
    if (name == "pulse-duck") return "Pulse Duck";
    if (name == "transient") return "Crest Transient";
    if (name == "pendulum") return "Pendulum Pan";
    if (name == "spectral-eq")
        return "Spectral EQ";
    if (name == "vector")
        return "Vector Poly";
    if (auto kind = kindFor(id))
        return devices::nameFor(*kind);
    return {};
}
} // namespace studio
