cmake_minimum_required(VERSION 3.22)
project(Tekkforge VERSION 2.0.2 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Eigener JUCE-Ordner optional: cmake -DTEKK_JUCE_DIR=C:/pfad/zu/JUCE
set(TEKK_JUCE_DIR "" CACHE PATH "Lokaler JUCE-Ordner (leer = automatisch laden)")
if(TEKK_JUCE_DIR)
    add_subdirectory(${TEKK_JUCE_DIR} juce)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        URL https://github.com/juce-framework/JUCE/archive/refs/tags/8.0.4.zip)
    FetchContent_MakeAvailable(JUCE)
endif()

juce_add_plugin(Tekkforge
    PRODUCT_NAME "Tekkforge"
    COMPANY_NAME "Tekkbox"
    PLUGIN_MANUFACTURER_CODE Tkbx
    PLUGIN_CODE Tkfg
    FORMATS VST3
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    VST3_CATEGORIES Instrument Synth)

target_sources(Tekkforge PRIVATE Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_include_directories(Tekkforge PRIVATE Source)
target_compile_definitions(Tekkforge PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)
if(MSVC)
    target_compile_options(Tekkforge PRIVATE /utf-8)
endif()
target_link_libraries(Tekkforge PRIVATE
    juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# Test fuer Presets und FX-Kette (nur lokal: cmake -DTEKK_TESTS=ON)
option(TEKK_TESTS "Zustandstest bauen" OFF)
if(TEKK_TESTS)
    juce_add_console_app(TekkforgeStateTest PRODUCT_NAME "TekkforgeStateTest")
    target_sources(TekkforgeStateTest PRIVATE Tests/state_test.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
    target_include_directories(TekkforgeStateTest PRIVATE Source)
    target_compile_definitions(TekkforgeStateTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_VersionString="test")
    target_link_libraries(TekkforgeStateTest PRIVATE juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)
endif()
