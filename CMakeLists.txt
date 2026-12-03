cmake_minimum_required(VERSION 3.22)
project(Undercut VERSION 0.136.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>")
    # Standard C++ rules for lambdas and ?:, as Clang and GCC apply them. MSVC's defaults reject constexpr locals used
    # in lambdas, misread `this` in nested lambdas, and decay arrays chosen with ?: to pointers.
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/permissive->" "$<$<COMPILE_LANGUAGE:CXX>:/Zc:lambda>")
endif()

set(JUCE_SOURCE_DIR "" CACHE PATH "Use an existing JUCE 8.0.12 checkout")
if(JUCE_SOURCE_DIR)
    add_subdirectory("${JUCE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/juce" EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.12 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
    set_property(DIRECTORY "${juce_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)
endif()
if(JUCE_SOURCE_DIR)
    set(undercut_juce_dir "${JUCE_SOURCE_DIR}")
else()
    set(undercut_juce_dir "${juce_SOURCE_DIR}")
endif()
juce_add_binary_data(StudioFonts HEADER_NAME StudioFontData.h NAMESPACE StudioFontData SOURCES
    Assets/Fonts/Inter-Regular.ttf Assets/Fonts/Inter-Medium.ttf Assets/Fonts/InterDisplay-SemiBold.ttf Assets/Fonts/IBMPlexMono-Regular.ttf)
juce_add_binary_data(StudioArtwork HEADER_NAME StudioArtwork.h NAMESPACE StudioArtwork SOURCES
    Assets/Artwork/AfterHours.jpg Assets/Artwork/GlassCurrent.jpg Assets/Artwork/PorcelainRoom.jpg
    Assets/Artwork/ChromaticTransit.jpg Assets/Artwork/UmbraCircuit.jpg
    Assets/Identity/Undercut.svg Assets/Identity/UndercutMark.svg)
juce_add_binary_data(DivisionLibrary HEADER_NAME DivisionAssets.h NAMESPACE DivisionAssets SOURCES Assets/Examples/LongDivision/LongDivisionAssets.zip)
juce_add_binary_data(StudioSessions HEADER_NAME UndercutSessionData.h NAMESPACE UndercutSessionData SOURCES
    Assets/Examples/NightRelay/SessionBefore.undercut Assets/Examples/NightRelay/Clock.json
    Assets/Examples/NightRelay/Journal.data Assets/Examples/NightRelay/Performance.mid)
juce_add_binary_data(StudioFixtures HEADER_NAME StudioFixtureData.h NAMESPACE StudioFixtureData SOURCES Tests/Fixtures/short-stereo-tone.mp3)
add_subdirectory(Source/Transfer)
add_subdirectory(Plugins)
target_link_libraries(StudioBuiltins INTERFACE StudioFonts)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Identity/UndercutIcon.png")
set(undercut_needs_curl OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # JUCE's built-in Linux HTTP client cannot connect to the HTTPS generation endpoints.
    set(undercut_needs_curl ON)
endif()
juce_add_gui_app(Undercut
    PRODUCT_NAME "Undercut"
    COMPANY_NAME "Undercut"
    BUNDLE_ID "audio.undercut"
    NEEDS_CURL ${undercut_needs_curl}
    DOCUMENT_EXTENSIONS undercut undercutpack
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Identity/UndercutIcon.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Record your microphone or audio interface into an armed audio track.")
target_sources(Undercut PRIVATE
    # Application
    Source/BeatMapCommands.cpp
    Source/ElasticCommands.cpp
    Source/ClipGainCommands.cpp
    Source/MidiCompCommands.cpp
    Source/FreezeCommands.cpp
    Source/Main.cpp
    Source/ProjectTransferCommands.cpp
    Source/SamplerCommands.cpp
    Source/SectionCommands.cpp
    Source/OfflineCommands.cpp

    # Project model
    Source/Model/Automation.cpp
    Source/Model/BeatMapping.cpp
    Source/Model/PitchMidi.cpp
    Source/Model/AudioQuantize.cpp
    Source/Model/ClipBatch.cpp
    Source/Model/SendThrows.cpp
    Source/Model/Freeze.cpp
    Source/Model/ClipGain.cpp
    Source/Model/FreezeHistory.cpp
    Source/Model/Elastic.cpp
    Source/Model/ElasticDemo.cpp
    Source/Model/Comp.cpp
    Source/Model/CompDemo.cpp
    Source/Model/Conductor.cpp
    Source/Model/ConductorClock.cpp
    Source/Model/CycleRecording.cpp
    Source/Model/Demo.cpp
    Source/Model/Groove.cpp
    Source/Model/InstrumentOutputs.cpp
    Source/Model/MidiConductor.cpp
    Source/Model/MidiExpression.cpp
    Source/Model/MidiComp.cpp
    Source/Model/MidiCycle.cpp
    Source/Model/MidiTakeFiles.cpp
    Source/Model/PhrasingDemo.cpp
    Source/Model/NightRelayDemo.cpp
    Source/Model/MidiFiles.cpp
    Source/Model/PerformanceDemo.cpp
    Source/Model/Session.cpp
    Source/Model/TidalDemo.cpp
    Source/Model/LanternDemo.cpp
    Source/Model/PorcelainDemo.cpp
    Source/Model/DubstepBass.cpp
    Source/Model/DubstepDrums.cpp
    Source/Model/ProjectMedia.cpp
    Source/Model/PublishFile.cpp
    Source/Model/ChannelRack.cpp
    Source/Model/EffectComparisonArchive.cpp
    Source/Model/PartFitAuditionArchive.cpp
    Source/Model/ProjectTransfer.cpp
    Source/Model/StemImport.cpp
    Source/Model/SectionMarkers.cpp
    Source/Model/SectionMidi.cpp
    Source/Model/SectionEdit.cpp
    Source/Model/SectionAutomation.cpp
    Source/Model/ProductionNotes.cpp
    Source/Model/SamplerConversion.cpp
    Source/Model/SamplerSlices.cpp
    Source/Model/SamplerStateFiles.cpp
    Source/Model/CounterweightKit.cpp
    Source/Model/Counterweight.cpp
    Source/Model/CounterweightLowRipple.cpp
    Source/Model/LooseChange.cpp
    Source/Model/Switchyard.cpp
    Source/Model/SwitchyardSecondSignal.cpp
    Source/Model/Latchkey.cpp
    Source/Model/Copperline.cpp
    Source/Model/HeatMirage.cpp
    Source/Model/NightTransfer.cpp
    Source/Model/HeatMirageRework.cpp
    Source/Model/NightTransferRework.cpp
    Source/Model/OffAxis.cpp
    Source/Model/BlindCorner.cpp
    Source/Model/ServiceEntrance.cpp
    Source/Model/EmptyLift.cpp
    Source/Model/MeterRoom.cpp
    Source/Model/PressureLock.cpp
    Source/Model/ColdSleeve.cpp
    Source/Model/NightClutch.cpp
    Source/Model/ShaftLight.cpp
    Source/Model/SecondShadow.cpp
    Source/Model/GlassKiln.cpp
    Source/Model/StillCurrent.cpp
    Source/Model/ArcFurnace.cpp
    Source/Model/SlipAngle.cpp
    Source/Model/SoftRelay.cpp
    Source/Model/SignalBloom.cpp
    Source/Model/NorthWindow.cpp
    Source/Model/AftertouchClub.cpp
    Source/Model/BackPressureVoices.cpp
    Source/Model/Contratempo.cpp
    Source/Model/PocketDial.cpp
    Source/Model/LongDivision.cpp
    Source/Model/UmbraDemo.cpp
    Source/Model/FactoryProjects.cpp
    Source/Model/ChromaticDemo.cpp

    # Audio engine
    Source/Engine/AudioCapture.cpp
    Source/Engine/ClipLevels.cpp
    Source/Engine/ClipConsolidation.cpp
    Source/Engine/MidiTakeCompare.cpp
    Source/Engine/ProjectDevices.cpp
    Source/Engine/Engine.cpp
    Source/Engine/LatencyReport.cpp
    Source/Engine/ElasticAudio.cpp
    Source/Engine/FreezeRender.cpp
    Source/Engine/LoudnessMeter.cpp
    Source/Engine/MasterDelivery.cpp
    Source/Engine/PresetInterchange.cpp
    Source/Engine/ReferenceAudition.cpp
    Source/Engine/ReferenceToneMatch.cpp
    Source/Engine/ReferenceReceipt.cpp
    Source/Engine/SectionPrint.cpp
    Source/Engine/TrackPrint.cpp
    Source/Engine/Render.cpp
    Source/Engine/RenderAnalysis.cpp
    Source/Engine/ResamplingKernel.cpp

    # Native interface
    Source/UI/Arrangement.cpp
    Source/UI/AutomationEnvelope.cpp
    Source/UI/BeatMapWindow.cpp
    Source/UI/PitchMidiWindow.cpp
    Source/UI/BeatReferencePlayer.cpp
    Source/UI/ConductorLane.cpp
    Source/UI/DeviceWindow.cpp
    Source/UI/LatencyDesk.cpp
    Source/UI/WarpWindow.cpp
    Source/UI/StudioElastic.cpp
    Source/UI/StudioMidiTakes.cpp
    Source/UI/MidiTakeEditor.cpp
    Source/UI/StudioClipGain.cpp
    Source/UI/StudioSends.cpp
    Source/UI/ClipLevelsWindow.cpp
    Source/UI/ClipGainEditor.cpp
    Source/UI/ControlRoom.cpp
    Source/UI/AudioPerformanceWindow.cpp
    Source/UI/StudioFreeze.cpp
    Source/UI/FreezeHistoryWindow.cpp
    Source/UI/GenerateWindow.cpp
    Source/UI/InstrumentOutputsWindow.cpp
    Source/UI/MidiPerformanceLane.cpp
    Source/UI/Mixer.cpp
    Source/UI/ParameterBrowser.cpp
    Source/UI/ReferenceWindow.cpp
    Source/UI/ProjectMediaWindow.cpp
    Source/UI/StudioInstrumentOutputs.cpp
    Source/UI/StudioChannelRack.cpp
    Source/UI/StudioDeviceCompare.cpp
    Source/UI/StudioVersionCompare.cpp
    Source/UI/SongSectionsWindow.cpp
    Source/UI/StudioSections.cpp
    Source/UI/StudioSectionExport.cpp
    Source/UI/StudioTrackPrint.cpp
    Source/UI/SamplerSliceWindow.cpp
    Source/UI/ChromaticSampleWindow.cpp
    Source/UI/PadKitWindow.cpp
    Source/UI/ProductionNotesWindow.cpp
    Source/UI/StudioProductionNotes.cpp
    Source/UI/ExampleBrowser.cpp
    Source/UI/StudioExamples.cpp
    Source/UI/StudioSampler.cpp
    Source/UI/StudioRecovery.cpp
    Source/UI/StudioTransfer.cpp
    Source/UI/Studio.cpp
    Source/UI/StudioAutomation.cpp
    Source/UI/StudioPresets.cpp
    Source/UI/TakeLaneEditor.cpp
    Source/UI/TimelineCommands.cpp

    # Generation
    Source/AI/KeyStore.cpp
    Source/AI/Lyria.cpp
    Source/AI/StableAudio.cpp
    Source/AI/TakeScore.cpp
    Source/AI/ScoreGuide.cpp
    Source/AI/RhythmGuide.cpp

    # Qualification
    Tests/AutomationChecks.cpp
    Tests/AutomationCurveChecks.cpp
    Tests/AutomationUiChecks.cpp
    Tests/BeaconChecks.cpp
    Tests/BeatMapUiChecks.cpp
    Tests/BeatMappingChecks.cpp
    Tests/PitchMidiChecks.cpp
    Tests/BusChecks.cpp
    Tests/CompChecks.cpp
    Tests/ConductorChecks.cpp
    Tests/ConductorEngineChecks.cpp
    Tests/ConductorUiChecks.cpp
    Tests/CyclePlacementChecks.cpp
    Tests/ExactPointChecks.cpp
    Tests/GrooveChecks.cpp
    Tests/HaloChecks.cpp
    Tests/InstrumentOutputRenderChecks.cpp
    Tests/InstrumentOutputsChecks.cpp
    Tests/InstrumentPerformanceChecks.cpp
    Tests/LinearPhaseChecks.cpp
    Tests/LatencyDeskChecks.cpp
    Tests/AudioQuantizeChecks.cpp
    Tests/ElasticModelChecks.cpp
    Tests/FreezeModelChecks.cpp
    Tests/FreezeRenderChecks.cpp
    Tests/RiderChecks.cpp
    Tests/ClipLevelsChecks.cpp
    Tests/ClipGainChecks.cpp
    Tests/ClipGainRenderChecks.cpp
    Tests/ClipGainUiChecks.cpp
    Tests/ControlRoomUiChecks.cpp
    Tests/ParallaxChecks.cpp
    Tests/ParallaxUiChecks.cpp
    Tests/MidiCompChecks.cpp
    Tests/MidiCycleChecks.cpp
    Tests/MidiTakeUiChecks.cpp
    Tests/KeyLiftChecks.cpp
    Tests/SpatialTakeChecks.cpp
    Tests/StereoMonitorChecks.cpp
    Tests/StereoReportChecks.cpp
    Tests/FreezeUiChecks.cpp
    Tests/VectorMorphUiChecks.cpp
    Tests/VectorMorphChecks.cpp
    Tests/ElasticRenderChecks.cpp
    Tests/WarpUiChecks.cpp
    Tests/FrequencyProcessingChecks.cpp
    Tests/LoudnessChecks.cpp
    Tests/LyriaChecks.cpp
    Tests/StableAudioChecks.cpp
    Tests/MidiExpressionChecks.cpp
    Tests/MidiHotEditChecks.cpp
    Tests/MidiLearnChecks.cpp
    Tests/MidiPerformanceChecks.cpp
    Tests/MixerLayoutChecks.cpp
    Tests/MultibandChecks.cpp
    Tests/NoteAuditionChecks.cpp
    Tests/SpectralAnalyserChecks.cpp
    Tests/SpectralMonitorChecks.cpp
    Tests/SpectralDynamicsChecks.cpp
    Tests/SpectralFrequencyUiChecks.cpp
    Tests/SpectralGraphChecks.cpp
    Tests/SpectralWorkbenchChecks.cpp
    Tests/ParametricChecks.cpp
    Tests/PresetChecks.cpp
    Tests/SectionEditChecks.cpp
    Tests/SectionAutomationChecks.cpp
    Tests/SongSectionsUiChecks.cpp
    Tests/SectionMidiExportChecks.cpp
    Tests/SamplerStateFileChecks.cpp
    Tests/SamplerSliceChecks.cpp
    Tests/ProductionNotesUiChecks.cpp
    Tests/PocketDialChecks.cpp
    Tests/MeridianUiChecks.cpp
    Tests/MeridianChecks.cpp
    Tests/SectionDeliveryChecks.cpp
    Tests/ChannelRackChecks.cpp
    Tests/PackageChecks.cpp
    Tests/ProjectTransferChecks.cpp
    Tests/ProjectMediaUiChecks.cpp
    Tests/ProjectMediaChecks.cpp
    Tests/ProjectDevicesChecks.cpp
    Tests/ProjectVersionChecks.cpp
    Tests/QuantizeChecks.cpp
    Tests/RangeChecks.cpp
    Tests/ReferenceChecks.cpp
    Tests/RenderAnalysisChecks.cpp
    Tests/EchoChecks.cpp
    Tests/MotionEffectsChecks.cpp
    Tests/AlloySaturatorChecks.cpp
    Tests/PulseDuckChecks.cpp
    Tests/CrestTransientChecks.cpp
    Tests/PendulumPanChecks.cpp
    Tests/ResamplingChecks.cpp
    Tests/ScoreGuideChecks.cpp
    Tests/SendChecks.cpp
    Tests/SendUiChecks.cpp
    Tests/SidechainChecks.cpp
    Tests/Smoke.cpp
    Tests/TakeLaneChecks.cpp
    Tests/TimelineCommandChecks.cpp
    Tests/ClipAutomationCopyChecks.cpp
    Tests/TimelineViewChecks.cpp
    Tests/VectorStackChecks.cpp
    Tests/VectorStackUiChecks.cpp
    Tests/VectorChecks.cpp
    Tests/WriteModeChecks.cpp)
if(APPLE)
    target_link_libraries(Undercut PRIVATE "-framework Security")
elseif(WIN32)
    target_link_libraries(Undercut PRIVATE advapi32)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(UNDERCUT_SECRET_SERVICE QUIET IMPORTED_TARGET libsecret-1>=0.19)
    if(TARGET PkgConfig::UNDERCUT_SECRET_SERVICE)
        target_compile_definitions(Undercut PRIVATE UNDERCUT_HAS_LIBSECRET=1)
        target_link_libraries(Undercut PRIVATE PkgConfig::UNDERCUT_SECRET_SERVICE)
        add_executable(UndercutLinuxKeyStoreProbe EXCLUDE_FROM_ALL Tests/LinuxKeyStoreProbe.cpp Source/AI/KeyStore.cpp)
        target_compile_definitions(UndercutLinuxKeyStoreProbe PRIVATE UNDERCUT_HAS_LIBSECRET=1 JUCE_USE_CURL=0)
        target_link_libraries(UndercutLinuxKeyStoreProbe PRIVATE juce::juce_core PkgConfig::UNDERCUT_SECRET_SERVICE)
    endif()
endif()
set_property(SOURCE Source/Main.cpp APPEND PROPERTY COMPILE_DEFINITIONS UNDERCUT_VERSION="${PROJECT_VERSION}")
target_compile_definitions(Undercut PRIVATE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=$<BOOL:${undercut_needs_curl}> JUCE_USE_MP3AUDIOFORMAT=1 JUCE_PLUGINHOST_VST3=1 JUCE_VST3_CAN_REPLACE_VST2=0)
if(WIN32)
    option(UNDERCUT_ENABLE_ASIO "Include ASIO device support from JUCE's bundled SDK" OFF)
    target_compile_definitions(Undercut PRIVATE JUCE_ASIO=$<BOOL:${UNDERCUT_ENABLE_ASIO}>)
endif()
# Pre-rendered elastic clips use the same pinned stretcher on both desktops.
add_library(UndercutClipStretch INTERFACE)
if(APPLE)
    target_compile_definitions(UndercutClipStretch INTERFACE SIGNALSMITH_USE_ACCELERATE)
    target_link_libraries(UndercutClipStretch INTERFACE "-framework Accelerate")
elseif(WIN32)
    target_compile_definitions(UndercutClipStretch INTERFACE SIGNALSMITH_USE_PFFFT _USE_MATH_DEFINES)
    target_link_libraries(UndercutClipStretch INTERFACE UndercutFrequencyFFT)
endif()
target_link_libraries(Undercut PRIVATE UndercutClipStretch juce::juce_cryptography)
target_link_libraries(Undercut PRIVATE UndercutPackage DivisionLibrary StudioArtwork StudioSessions StudioFixtures StudioBuiltins juce::juce_audio_utils juce::juce_dsp
    juce::juce_recommended_config_flags)
enable_testing()
add_test(NAME StudioRoundTrip COMMAND "$<TARGET_FILE:Undercut>" --self-test)

add_test(NAME StudioVST3RoundTrip COMMAND "$<TARGET_FILE:Undercut>" --self-test
    --vst-folder "${CMAKE_BINARY_DIR}/Plugins" --report "${CMAKE_BINARY_DIR}/vst3-checks.txt")
if(undercut_needs_curl)
    add_executable(UndercutLinuxHttpsProbe EXCLUDE_FROM_ALL Tests/LinuxHttpsProbe.cpp)
    target_link_libraries(UndercutLinuxHttpsProbe PRIVATE juce::juce_core juce::pkgconfig_JUCE_CURL_LINUX_DEPS)
    target_compile_definitions(UndercutLinuxHttpsProbe PRIVATE JUCE_USE_CURL=$<BOOL:${undercut_needs_curl}>)
endif()
if(APPLE)
    add_custom_command(TARGET Undercut POST_BUILD
        COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:Undercut>" VERBATIM)
    install(DIRECTORY "$<TARGET_BUNDLE_DIR:Undercut>" DESTINATION . USE_SOURCE_PERMISSIONS)
else()
    install(TARGETS Undercut RUNTIME DESTINATION .)
endif()
if(WIN32)
    add_executable(UndercutProjectFiles WIN32 Source/Tools/UndercutProjectFiles.cpp)
    set_target_properties(UndercutProjectFiles PROPERTIES OUTPUT_NAME "Undercut Project Files")
    target_link_libraries(UndercutProjectFiles PRIVATE advapi32 shell32 user32)
    add_executable(UndercutProjectOpenProbe EXCLUDE_FROM_ALL Tests/WindowsProjectOpenProbe.cpp)
    target_link_libraries(UndercutProjectOpenProbe PRIVATE advapi32 shell32)
    if(MINGW)
        target_link_options(UndercutProjectFiles PRIVATE -municode -static)
        target_link_options(UndercutProjectOpenProbe PRIVATE -municode -static)
    endif()
    add_dependencies(Undercut UndercutProjectFiles)
    install(TARGETS UndercutProjectFiles RUNTIME DESTINATION Tools)
endif()
foreach(device IN ITEMS Ember Drift Contour Press Beacon Prism Spectral VectorPoly Halo Parallax TideRider Meridian Echo Orbit Sweep Grain Alloy Pulse Crest Pendulum)
    get_target_property(bundle ${device}_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
    install(DIRECTORY "${bundle}" DESTINATION VST3 USE_SOURCE_PERMISSIONS)
endforeach()

set(example_sources "${CMAKE_CURRENT_SOURCE_DIR}/Assets/Examples/Packaged")
set(example_checksums "${example_sources}/SHA256SUMS")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${example_checksums}")
file(STRINGS "${example_checksums}" example_manifest)
set(example_archives)
foreach(entry IN LISTS example_manifest)
    if(NOT entry MATCHES "^([a-f0-9]+)  ([A-Za-z0-9][A-Za-z0-9 -]*[.]undercutpack)$")
        message(FATAL_ERROR "Invalid packaged example entry: ${entry}")
    endif()
    set(archive "${example_sources}/${CMAKE_MATCH_2}")
    file(SHA256 "${archive}" example_digest)
    if(NOT example_digest STREQUAL "${CMAKE_MATCH_1}")
        message(FATAL_ERROR "Packaged example checksum mismatch: ${archive}")
    endif()
    list(APPEND example_archives "${archive}")
endforeach()
if(NOT example_archives)
    message(FATAL_ERROR "The packaged example manifest is empty")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${example_archives})
install(FILES ${example_archives} DESTINATION "Example Projects" COMPONENT PackagedExamples)
function(install_example_preview filename expected_digest)
    set(preview "${example_sources}/${filename}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${preview}")
    file(SHA256 "${preview}" digest)
    if(NOT digest STREQUAL expected_digest)
        message(FATAL_ERROR "Packaged listening preview checksum mismatch: ${filename}")
    endif()
    install(FILES "${preview}" DESTINATION "Example Projects" COMPONENT PackagedExamples)
endfunction()
install_example_preview("Night Current - Afterimage A-B.wav" "d44a3ca7fa5a721075bee9542fff9fba2403e81699af20fd02b81d3c012676bc")
install_example_preview("Low Relay.mp3" "5ad5dc82a3b352e15301c2aaa31a75615f57e438eb1e42d29ec896663524e4b6")
install_example_preview("Tread Signal.mp3" "b4b1e6862810121fc42cfe675d22c8612cf7fb8bc6f606687e669cc953a21ddc")

# License texts for Undercut and everything compiled into it. See THIRD-PARTY-NOTICES.md.
install(FILES LICENSE DESTINATION Licenses RENAME Undercut-LICENSE.txt)
install(FILES THIRD-PARTY-NOTICES.md DESTINATION Licenses)
install(FILES Assets/Fonts/Inter-OFL.txt Assets/Fonts/IBMPlexMono-OFL.txt DESTINATION Licenses)
install(FILES Source/Engine/third_party/signalsmith/Stretch-LICENSE.txt Source/Engine/third_party/signalsmith/Linear-LICENSE.txt DESTINATION Licenses)
set(juce_license_texts
    "JUCE-LICENSE.md|LICENSE.md"
    "VST3-SDK-LICENSE.txt|modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt"
    "zlib-LICENSE.txt|modules/juce_core/zip/zlib/LICENSE"
    "FLAC-LICENSE.txt|modules/juce_audio_formats/codecs/flac/Flac Licence.txt"
    "Ogg-Vorbis-LICENSE.txt|modules/juce_audio_formats/codecs/oggvorbis/Ogg Vorbis Licence.txt"
    "libpng-LICENSE.txt|modules/juce_graphics/image_formats/pnglib/LICENSE"
    "libjpeg-README.txt|modules/juce_graphics/image_formats/jpglib/README"
    "HarfBuzz-COPYING.txt|modules/juce_graphics/fonts/harfbuzz/COPYING"
    "SheenBidi-LICENSE.txt|modules/juce_graphics/unicode/sheenbidi/LICENSE")
if(WIN32 AND UNDERCUT_ENABLE_ASIO)
    list(APPEND juce_license_texts "ASIO-SDK-LICENSE.txt|modules/juce_audio_devices/native/asio/LICENSE.txt")
endif()
foreach(entry IN LISTS juce_license_texts)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 license_name)
    list(GET parts 1 license_source)
    if(NOT EXISTS "${undercut_juce_dir}/${license_source}")
        message(FATAL_ERROR "JUCE license text is missing: ${license_source}")
    endif()
    install(FILES "${undercut_juce_dir}/${license_source}" DESTINATION Licenses RENAME "${license_name}")
endforeach()


add_executable(TideRender Source/Tools/TideRender.cpp)
set_target_properties(TideRender PROPERTIES OUTPUT_NAME "Tide Render")
if(MINGW)
    target_link_options(TideRender PRIVATE -municode -static)
endif()
install(TARGETS TideRender RUNTIME DESTINATION Tools)
if(MSVC)
    # Paths longer than 259 characters, on PCs where Windows allows them.
    target_sources(Undercut PRIVATE Source/LongPaths.manifest)
    target_sources(TideRender PRIVATE Source/LongPaths.manifest)
endif()
