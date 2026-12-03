#include "FactoryProjects.h"
#include "UmbraDemo.h"
#include "LongDivision.h"
#include "PocketDial.h"
#include "Contratempo.h"
#include "Counterweight.h"
#include "CounterweightLowRipple.h"
#include "LooseChange.h"
#include "Switchyard.h"
#include "SwitchyardSecondSignal.h"
#include "Latchkey.h"
#include "Copperline.h"
#include "OffAxis.h"
#include "BlindCorner.h"
#include "ServiceEntrance.h"
#include "EmptyLift.h"
#include "MeterRoom.h"
#include "PressureLock.h"
#include "ColdSleeve.h"
#include "NightClutch.h"
#include "ShaftLight.h"
#include "SecondShadow.h"
#include "GlassKiln.h"
#include "StillCurrent.h"
#include "ArcFurnace.h"
#include "SlipAngle.h"
#include "SoftRelay.h"
#include "SignalBloom.h"
#include "NorthWindow.h"
#include "HeatMirage.h"
#include "HeatMirageRework.h"
#include "NightTransfer.h"
#include "NightTransferRework.h"
#include "AftertouchClub.h"
#include "ChromaticDemo.h"
#include "CompDemo.h"
#include "PerformanceDemo.h"
#include "PhrasingDemo.h"
#include "PorcelainDemo.h"
#include "TidalDemo.h"
#include <filesystem>

namespace studio
{
juce::Array<juce::File> packagedExampleProjects()
{
    using juce::File;
    namespace fs = std::filesystem;
    const auto app = File::getSpecialLocation(File::currentApplicationFile);
    std::error_code error;
    const auto installed = fs::canonical(fs::u8path(app.getFullPathName().toRawUTF8()), error);
    if (error) return {};

    const auto appFolder = File(juce::String::fromUTF8(installed.u8string().c_str())).getParentDirectory();
    const auto archivesIn = [](const File& folder) -> juce::Array<File> {
        const auto examplesFolder = folder.getChildFile("Example Projects");
        if (examplesFolder.isSymbolicLink()) return {};
        auto archives = examplesFolder.findChildFiles(File::findFiles | File::ignoreHiddenFiles, false, "*.undercutpack");
        archives.removeIf([](const File& file) { return file.isSymbolicLink(); });
        return archives;
    };
    auto archives = archivesIn(appFolder);
   #if JUCE_MAC
    // Release builds carry the examples inside the app bundle, so dragging the app alone keeps them.
    if (archives.isEmpty())
        archives = archivesIn(File(juce::String::fromUTF8(installed.u8string().c_str())).getChildFile("Contents/Resources"));
   #endif
    const auto platform = appFolder.getFileName();
    if (archives.isEmpty() && (platform == "macOS" || platform == "Windows" || platform == "Linux"))
        archives = archivesIn(appFolder.getParentDirectory());
    archives.sort();
    return archives;
}

juce::Result createFactoryProject(Example example, const juce::File &folder, Session &session)
{
    switch (example)
    {
    case Example::counterweight:return makeCounterweight(folder,session);
    case Example::counterweightLowRipple:return makeCounterweightLowRipple(folder,session);
    case Example::looseChange:return makeLooseChange(folder,session);
    case Example::switchyard:return makeSwitchyard(folder,session);
    case Example::switchyardSecondSignal:return makeSwitchyardSecondSignal(folder,session);
    case Example::latchkey:return makeLatchkey(folder,session);
    case Example::copperline:return makeCopperline(folder,session);
    case Example::offAxis:return makeOffAxis(folder,session);
    case Example::offAxisSwing:return makeOffAxis(folder,session,true);
    case Example::blindCorner:return makeBlindCorner(folder,session);
    case Example::serviceEntrance:return makeServiceEntrance(folder,session);
    case Example::emptyLift:return makeEmptyLift(folder,session);
    case Example::meterRoom:return makeMeterRoom(folder,session);
    case Example::pressureLock:return makePressureLock(folder,session);
    case Example::coldSleeve:return makeColdSleeve(folder,session);
    case Example::nightClutch:return makeNightClutch(folder,session);
    case Example::shaftLight:return makeShaftLight(folder,session);
    case Example::secondShadow:return makeSecondShadow(folder,session);
    case Example::glassKiln:return makeGlassKiln(folder,session);
    case Example::glassKilnStereo:return makeGlassKiln(folder,session,true);
    case Example::stillCurrent:return makeStillCurrent(folder,session);
    case Example::stillCurrentKeySpace:return makeStillCurrent(folder,session,true);
    case Example::arcFurnace:return makeArcFurnace(folder,session);
    case Example::arcFurnaceMastering:return makeArcFurnace(folder,session,true);
    case Example::slipAngle:return makeSlipAngle(folder,session);
    case Example::slipAngleWidth:return makeSlipAngle(folder,session,true);
    case Example::softRelay:return makeSoftRelay(folder,session);
    case Example::signalBloom:return makeSignalBloom(folder,session);
    case Example::northWindow:return makeNorthWindow(folder,session);
    case Example::heatMirage:return makeHeatMirage(folder,session);
    case Example::nightTransfer:return makeNightTransfer(folder,session);
    case Example::heatMirageClub:return makeHeatMirageRework(folder,session);
    case Example::nightTransferMinimal:return makeNightTransferRework(folder,session);
    case Example::baixoDub:return makeAftertouchClub(folder,session,false,true);
    case Example::backPressure:return makeAftertouchClub(folder,session);
    case Example::contratempo:return makeContratempo(folder,session);
    case Example::pocketDial:return makePocketDial(folder,session);
    case Example::longDivision:return makeLongDivision(folder,session);
    case Example::umbraArranger:return makeUmbraDemo(folder,session,true);
    case Example::umbraCircuit:return makeUmbraDemo(folder,session);
    case Example::lanternEdit:return makePorcelainDemo(folder,session,false,true);
    case Example::nightRelay:return makeNightRelay(folder,session);
    case Example::nightTakes:return makePerformanceDemo(folder,session,true);
    case Example::platformEdit:return makeChromaticDemo(folder,session,true);
    case Example::chromaticTransit:
        return makeChromaticDemo(folder, session);
    case Example::afterHours:
        return makeDemo(folder, session);
    case Example::busMix:
        return makeDemo(folder, session, true);
    case Example::keysTakes:
        return makeCompDemo(folder, session);
    case Example::expressive:
        return makePerformanceDemo(folder, session);
    case Example::tidal:
    case Example::leadPocket:
        return makeTidalDemo(folder, session, example == Example::leadPocket);
    case Example::porcelain:
    case Example::elasticEdit:
        return makePorcelainDemo(folder, session, example == Example::elasticEdit);
    }
    return juce::Result::fail("Unknown example project.");
}
} // namespace studio
