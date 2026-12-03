cmake_minimum_required(VERSION 3.22)
project(GlassCurrentAudit VERSION 1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>")
endif()
if(NOT JUCE_SOURCE_DIR)
    message(FATAL_ERROR "Set JUCE_SOURCE_DIR to a JUCE 8.0.12 checkout")
endif()
get_filename_component(studio_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
add_subdirectory("${JUCE_SOURCE_DIR}" juce EXCLUDE_FROM_ALL)
juce_add_binary_data(GlassFonts HEADER_NAME StudioFontData.h NAMESPACE StudioFontData SOURCES
    "${studio_root}/Assets/Fonts/Inter-Regular.ttf" "${studio_root}/Assets/Fonts/Inter-Medium.ttf"
    "${studio_root}/Assets/Fonts/InterDisplay-SemiBold.ttf" "${studio_root}/Assets/Fonts/IBMPlexMono-Regular.ttf")
juce_add_console_app(GlassAudit PRODUCT_NAME GlassAudit)
target_sources(GlassAudit PRIVATE GlassAudit.cpp "${studio_root}/Source/Engine/PresetInterchange.cpp"
    "${studio_root}/Source/Engine/RenderAnalysis.cpp" "${studio_root}/Source/Engine/LoudnessMeter.cpp"
    "${studio_root}/Plugins/VectorSynth.cpp" "${studio_root}/Plugins/VectorEditor.cpp")
target_include_directories(GlassAudit PRIVATE "${studio_root}")
target_compile_definitions(GlassAudit PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(GlassAudit PRIVATE GlassFonts juce::juce_audio_processors juce::juce_audio_formats juce::juce_recommended_config_flags)
