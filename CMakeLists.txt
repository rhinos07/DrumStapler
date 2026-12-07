cmake_minimum_required(VERSION 3.22)

# macOS: one binary for Intel and Apple Silicon unless the caller overrides it.
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "Minimum macOS version")
if(APPLE AND NOT CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS architectures")
endif()

# Windows: link the C++ runtime statically, so no extra runtime installer is necessary.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Hosts report the numeric version. The GitHub tag adds the beta suffix.
project(DrumStapler VERSION 0.9.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(DRUMSTAPLER_BUILD_TESTS "Build the headless test program" ON)

# JUCE: use a local checkout if JUCE_DIR is given, otherwise download a pinned release.
if(DEFINED JUCE_DIR)
    add_subdirectory(${JUCE_DIR} ${CMAKE_BINARY_DIR}/JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.9
        GIT_SHALLOW ON)
    FetchContent_MakeAvailable(JUCE)
endif()

set(DRUMSTAPLER_SOURCES
    Source/Parameters.cpp
    Source/SampleData.cpp
    Source/DrumVoice.cpp
    Source/LayerFx.cpp
    Source/Flanger.cpp
    Source/ModShift.cpp
    Source/Digitize.cpp
    Source/StereoTools.cpp
    Source/FxChain.cpp
    Source/PluginProcessor.cpp
    Source/StackerImport.cpp
    Source/EnvelopeEditor.cpp
    Source/ChannelPages.cpp
    Source/UnitInput.cpp
    Source/MacroPage.cpp
    Source/IconButton.cpp
    Source/PluginEditor.cpp)

set(DRUMSTAPLER_MODULES
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_audio_formats
    juce::juce_dsp
    juce::juce_gui_extra)

if(APPLE)
    set(DRUMSTAPLER_FORMATS VST3 AU Standalone)
else()
    set(DRUMSTAPLER_FORMATS VST3 Standalone)
endif()

juce_add_plugin(DrumStapler
    COMPANY_NAME "Carsten"
    PRODUCT_NAME "DrumStapler"
    PLUGIN_MANUFACTURER_CODE Crst
    PLUGIN_CODE Dstp
    FORMATS ${DRUMSTAPLER_FORMATS}
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    ICON_BIG Resources/icon-1024.png
    ICON_SMALL Resources/icon-48.png
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Instrument Drum
    AU_MAIN_TYPE kAudioUnitType_MusicDevice)

target_sources(DrumStapler PRIVATE ${DRUMSTAPLER_SOURCES})

# The logo of the interface (logo-fuer-dunkel.svg from ui-konzept/logo/final). The test program
# builds the editor too, so it links the same data.
juce_add_binary_data(DrumStaplerData SOURCES
    Resources/logo-fuer-dunkel.svg
    Resources/factory_presets.xml
    Resources/kick_attack.wav
    Resources/snare_body.wav
    Resources/clap_burst.wav
    Resources/hat_metal.wav
    Resources/rim_click.wav
    Resources/shaker.wav)

target_compile_definitions(DrumStapler PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(DrumStapler
    PRIVATE ${DRUMSTAPLER_MODULES} DrumStaplerData
    PUBLIC juce::juce_recommended_config_flags
           juce::juce_recommended_lto_flags
           juce::juce_recommended_warning_flags)

if(DRUMSTAPLER_BUILD_TESTS)
    juce_add_console_app(DrumStaplerTest PRODUCT_NAME "DrumStaplerTest")
    target_sources(DrumStaplerTest PRIVATE ${DRUMSTAPLER_SOURCES} Tests/RenderTest.cpp)
    target_include_directories(DrumStaplerTest PRIVATE Source)
    target_compile_definitions(DrumStaplerTest PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        DRUMSTAPLER_HEADLESS_TEST=1)
    target_link_libraries(DrumStaplerTest
        PRIVATE ${DRUMSTAPLER_MODULES} DrumStaplerData
                juce::juce_recommended_config_flags)

    # main() of the test keeps many processors on the stack: more than the 1 MB that Windows
    # gives by default. Use 8 MB, the usual size on macOS and Linux.
    if(MSVC)
        target_link_options(DrumStaplerTest PRIVATE "/STACK:8388608")
    endif()
endif()
