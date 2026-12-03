# Compile these sources with each host's JUCE flags and runtime library.
add_library(StudioBuiltins INTERFACE)
target_sources(StudioBuiltins INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/Builtins.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Registry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Meridian.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/MeridianFactory.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/MeridianEditor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Rider.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/RiderEditor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Editor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Effects.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Halo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/HaloEditor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Echo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/MotionEffects.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/AlloySaturator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/PulseDuck.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/CrestTransient.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/PendulumPan.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Beacon.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Instruments.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/ParametricEQ.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SpectralDynamics.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/ParametricEditor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Multiband.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Parallax.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/ParallaxEditor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/VectorSynth.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/VectorEditor.cpp")
target_include_directories(StudioBuiltins INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(StudioBuiltins INTERFACE juce::juce_audio_processors juce::juce_audio_formats juce::juce_cryptography juce::juce_dsp)

if(WIN32)
    add_subdirectory(third_party/pffft)
    target_link_libraries(StudioBuiltins INTERFACE UndercutFrequencyFFT)
    install(FILES third_party/pffft/LICENSE.txt DESTINATION Licenses RENAME PFFFT-LICENSE.txt)
endif()

# Each VST3 binary has a different identity and factory, but the same DSP and
# JUCE implementation. Keep each module's normal headers/defines/frameworks
# while compiling its implementation once for the plug-in suite.
add_library(StudioPluginRuntime STATIC "../Source/Engine/ResamplingKernel.cpp")
target_link_libraries(StudioPluginRuntime PRIVATE StudioBuiltins juce::juce_audio_plugin_client
    juce::juce_recommended_config_flags)
target_compile_definitions(StudioPluginRuntime PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_SHARED_CODE=1 JucePlugin_Build_VST3=1)
set_target_properties(StudioPluginRuntime PROPERTIES POSITION_INDEPENDENT_CODE TRUE
    VISIBILITY_INLINES_HIDDEN TRUE CXX_VISIBILITY_PRESET hidden C_VISIBILITY_PRESET hidden)
foreach(module IN ITEMS juce_audio_processors juce_audio_processors_headless juce_audio_basics
                        juce_audio_formats juce_cryptography juce_gui_extra juce_gui_basics juce_graphics juce_events juce_core juce_data_structures juce_dsp)
    get_target_property(module_sources ${module} INTERFACE_SOURCES)
    if(module_sources)
        set_property(TARGET ${module} PROPERTY INTERFACE_SOURCES
            "$<$<NOT:$<BOOL:$<TARGET_PROPERTY:STUDIO_USES_PLUGIN_RUNTIME>>>:${module_sources}>")
    endif()
endforeach()

add_custom_target(StudioPluginSuite)
function(add_studio_device target id product code is_instrument category)
    juce_add_plugin(${target}
        PRODUCT_NAME "${product}"
        COMPANY_NAME "Undercut"
        BUNDLE_ID "audio.undercut.${id}"
        PLUGIN_MANUFACTURER_CODE SgHs
        PLUGIN_CODE ${code}
        IS_SYNTH ${is_instrument}
        NEEDS_MIDI_INPUT ${is_instrument}
        NEEDS_MIDI_OUTPUT FALSE
        COPY_PLUGIN_AFTER_BUILD FALSE
        FORMATS VST3
        VST3_CATEGORIES ${category})
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Entry.cpp")
    target_compile_definitions(${target} PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
    target_compile_definitions(${target} PRIVATE STUDIO_ENTRY_${target}=1)
    set_property(TARGET ${target} PROPERTY STUDIO_USES_PLUGIN_RUNTIME TRUE)
    target_link_libraries(${target} PRIVATE StudioPluginRuntime juce::juce_recommended_config_flags)
    if(APPLE)
        # The manifest helper writes a resource after JUCE's initial ad hoc signature.
        add_custom_command(TARGET ${target}_VST3 POST_BUILD
            COMMAND /usr/bin/codesign --force --sign - --timestamp=none "$<TARGET_BUNDLE_DIR:${target}_VST3>"
            VERBATIM)
    endif()
    add_dependencies(StudioPluginSuite ${target}_VST3)
endfunction()

add_studio_device(Ember   synth      "Ember Synth"       Emb1 TRUE  "Instrument;Synth")
add_studio_device(Drift   pad        "Drift Pad"         Drf1 TRUE  "Instrument;Synth")
add_studio_device(Contour eq         "Contour EQ"        Cnq1 FALSE "Fx;EQ")
add_studio_device(Press   compressor "Press Compressor"  Prs1 FALSE "Fx;Dynamics")
add_studio_device(Beacon  limiter    "Beacon Limiter"    Bcn1 FALSE "Fx;Dynamics")

add_studio_device(Prism multiband "Prism Multiband" Pmb1 FALSE "Fx;Dynamics")
add_studio_device(Spectral spectral-eq "Spectral EQ" Spe1 FALSE "Fx;EQ")
add_studio_device(VectorPoly vector "Vector Poly" Vec1 TRUE "Instrument;Synth")
add_studio_device(Halo reverb "Halo Reverb" Hal1 FALSE "Fx;Reverb")

add_studio_device(Parallax parallax "Parallax" Par1 FALSE "Fx;Spatial")

add_studio_device(TideRider tide-rider "Tide Rider" Tid1 FALSE "Fx;Dynamics")

add_studio_device(Meridian meridian "Meridian" Mer1 TRUE "Instrument;Sampler")

add_studio_device(Echo echo "Echo Delay" Ech1 FALSE "Fx;Delay")
add_studio_device(Orbit chorus "Orbit Chorus" Orb1 FALSE "Fx;Modulation")
add_studio_device(Sweep flanger "Sweep Flanger" Flg1 FALSE "Fx;Modulation")
add_studio_device(Grain crusher "Grain Crusher" Grn1 FALSE "Fx;Distortion")
add_studio_device(Alloy saturator "Alloy Saturator" Alo1 FALSE "Fx;Distortion")
add_studio_device(Pulse pulse-duck "Pulse Duck" Pls1 FALSE "Fx;Dynamics")
add_studio_device(Crest transient "Crest Transient" Crs1 FALSE "Fx;Dynamics")
add_studio_device(Pendulum pendulum "Pendulum Pan" Pen1 FALSE "Fx;Modulation")
