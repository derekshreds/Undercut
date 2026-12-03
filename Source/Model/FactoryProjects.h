#pragma once
#include "Session.h"

namespace studio
{
enum class Example
{
    afterHours = 9,
    busMix = 12,
    keysTakes,
    expressive,
    tidal,
    leadPocket,
    porcelain,
    elasticEdit,
    chromaticTransit,
    platformEdit,
    nightTakes,
    nightRelay,
    lanternEdit,
    umbraCircuit,
    umbraArranger,
    longDivision,
    pocketDial,
    contratempo,
    counterweight=161,
    backPressure=162,
    baixoDub=163,
    heatMirage=164,
    nightTransfer=165,
    heatMirageClub=166,
    nightTransferMinimal=167,
    offAxis=168,
    offAxisSwing=169,
    blindCorner=170,
    serviceEntrance=171,
    emptyLift=172,
    meterRoom=173,
    pressureLock=174,
    coldSleeve=175,
    nightClutch=176,
    shaftLight=177,
    secondShadow=178,
    glassKiln=179,
    glassKilnStereo=180,
    stillCurrent=181,
    stillCurrentKeySpace=182,
    arcFurnace=183,
    arcFurnaceMastering=184,
    slipAngle=185,
    slipAngleWidth=186,
    softRelay=187,
    signalBloom=188,
    northWindow=189,
    counterweightLowRipple=190,
    looseChange=191,
    switchyard=192,
    switchyardSecondSignal=193,
    latchkey=194,
    copperline=195
};
struct FactoryProject
{
    Example id;
    const char *name;
    const char *menuName;
    const char *flag;
    bool featured = false;
};
inline constexpr FactoryProject examples[]{
    {Example::counterweight,"Counterweight - Chord revision","Counterweight - Progressive house","--counterweight",true},
    {Example::counterweightLowRipple,"Counterweight - Low Ripple","Counterweight - Low Ripple","--counterweight-low-ripple",true},
    {Example::looseChange,"Loose Change","Loose Change - Bass groove","--loose-change",true},
    {Example::switchyard,"Switchyard","Switchyard - Bass tech house","--switchyard",true},
    {Example::switchyardSecondSignal,"Switchyard - Second Signal","Switchyard - Second Signal","--switchyard-second-signal",true},
    {Example::latchkey,"Latchkey","Latchkey - Minimal bass house","--latchkey",true},
    {Example::copperline,"Copperline","Copperline - Funk bass house","--copperline",true},
    {Example::offAxis,"Off Axis","Off Axis - Minimal tech house","--off-axis",true},
    {Example::blindCorner,"Blind Corner","Blind Corner - Warehouse tech house","--blind-corner",true},
    {Example::serviceEntrance,"Service Entrance","Service Entrance - Rolling tech house","--service-entrance",true},
    {Example::emptyLift,"Empty Lift","Empty Lift - Minimal techno","--empty-lift",true},
    {Example::meterRoom,"Meter Room","Meter Room - Dub tech house","--meter-room",true},
    {Example::pressureLock,"Pressure Lock","Pressure Lock - Progressive tech house","--pressure-lock",true},
    {Example::coldSleeve,"Cold Sleeve","Cold Sleeve - Deep tech house","--cold-sleeve",true},
    {Example::nightClutch,"Night Clutch","Night Clutch - Late-night tech house","--night-clutch",true},
    {Example::shaftLight,"Shaft Light","Shaft Light - Progressive tech house","--shaft-light",true},
    {Example::secondShadow,"Second Shadow","Second Shadow - Night tech house","--second-shadow",true},
    {Example::glassKiln,"Glass Kiln","Glass Kiln - Minimal tech house","--glass-kiln",true},
    {Example::glassKilnStereo,"Glass Kiln - Stereo Moves","Glass Kiln - Stereo Moves","--glass-kiln-stereo"},
    {Example::stillCurrent,"Still Current","Still Current - Minimal techno","--still-current",true},
    {Example::stillCurrentKeySpace,"Still Current - Key and Space","Still Current - Key and Space","--still-current-key-space"},
    {Example::arcFurnace,"Arc Furnace","Arc Furnace - Rolling tech house","--arc-furnace",true},
    {Example::arcFurnaceMastering,"Arc Furnace - Mastering Desk","Arc Furnace - Mastering Desk","--arc-furnace-mastering"},
    {Example::slipAngle,"Slip Angle","Slip Angle - Rolling house","--slip-angle",true},
    {Example::slipAngleWidth,"Slip Angle - Width Desk","Slip Angle - Width Desk","--slip-angle-width"},
    {Example::softRelay,"Soft Relay","Soft Relay - Minimal techno","--soft-relay",true},
    {Example::signalBloom,"Signal Bloom","Signal Bloom - Progressive tech house","--signal-bloom",true},
    {Example::northWindow,"North Window","North Window - Melodic progressive house","--north-window",true},
    {Example::heatMirageClub,"Heat Mirage - Club Mix","Heat Mirage - Club Mix","--heat-mirage-club",true},
    {Example::nightTransferMinimal,"Night Transfer - Minimal Mix","Night Transfer - Minimal Mix","--night-transfer-minimal",true},
    {Example::offAxisSwing,"Off Axis - Swing edit","Off Axis - Swing edit","--off-axis-swing"},
    {Example::heatMirage,"Heat Mirage","Heat Mirage - Original study","--heat-mirage"},
    {Example::nightTransfer,"Night Transfer","Night Transfer - Original study","--night-transfer"},
    {Example::baixoDub,"Back Pressure - Baixo Dub","Back Pressure - Brazilian bass dub","--baixo-dub"},
    {Example::backPressure,"Back Pressure","Back Pressure - Club mix","--back-pressure"},
    {Example::contratempo,"Contratempo","Contratempo - Brazilian bass","--contratempo"},
    {Example::pocketDial, "Pocket Dial", "Pocket Dial - Tech house", "--pocket-dial"},
    {Example::longDivision, "Long Division", "Long Division - Progressive house", "--long-division"},
    {Example::umbraArranger, "Umbra Circuit - Section arrangements", "Umbra Circuit - Alternate arrangements", "--umbra-arranger"},
    {Example::umbraCircuit, "Umbra Circuit", "Umbra Circuit - Dubstep", "--umbra"},
    {Example::afterHours, "After Hours", "After Hours", ""},
    {Example::busMix, "After Hours - Bus mix", "After Hours - Bus mix", "--grouped"},
    {Example::keysTakes, "After Hours - Keys takes", "After Hours - Keys takes", "--takes"},
    {Example::expressive, "Glass Current", "Glass Current - Expressive MIDI", "--performance"},
    {Example::tidal, "Glass Current - Tidal edit", "Glass Current - Tidal edit", "--conductor"},
    {Example::leadPocket, "Glass Current - Lead pocket", "Glass Current - Lead pocket", "--lead-pocket"},
    {Example::porcelain, "Porcelain Room", "Porcelain Room - Spectral repair", "--porcelain"},
    {Example::elasticEdit, "Porcelain Room - Elastic edit", "Porcelain Room - Elastic edit", "--elastic"},
    {Example::chromaticTransit, "Chromatic Transit", "Chromatic Transit - Morph and freeze", "--transit"},
    {Example::platformEdit,"Chromatic Transit - Platform edit","Chromatic Transit - Platform edit","--platform"},
    {Example::nightTakes,"Glass Current - Night takes","Glass Current - Night takes","--night-takes"},
    {Example::nightRelay,"Night Relay","Night Relay - Recorded MIDI passes","--night-relay"},
    {Example::lanternEdit,"Porcelain Room - Lantern edit","Porcelain Room - Lantern edit","--lantern"}};

inline constexpr int factoryProjectMenuCommand(Example id) noexcept
{
    return 1000 + int(id);
}

inline constexpr const FactoryProject* factoryProjectFromMenuCommand(int command) noexcept
{
    for (const auto& project : examples)
        if (factoryProjectMenuCommand(project.id) == command) return &project;
    return nullptr;
}

juce::Result createFactoryProject(Example, const juce::File &, Session &);
juce::Array<juce::File> packagedExampleProjects();
} // namespace studio
