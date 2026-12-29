cmake_minimum_required(VERSION 3.22)

project(OpenHatter VERSION 4.11.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    add_compile_options(/utf-8)
    add_compile_definitions(_USE_MATH_DEFINES NOMINMAX)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(
            $<$<COMPILE_LANGUAGE:CXX>:/clang:-fdelayed-template-parsing>
            $<$<COMPILE_LANGUAGE:CXX>:/clang:-Wno-delayed-template-parsing-in-cxx20>)
    endif()
endif()

option(OH_BUILD_PLUGIN "Build the plugin" ON)
option(OH_BUILD_TESTS "Build the unit tests" ON)

include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/OpenAMSuite.cmake)

add_library(openhatter_core STATIC
    Source/Core/HatSynth.cpp
    Source/Core/Effects.cpp
    Source/Core/HatEngine.cpp)
target_include_directories(openhatter_core PUBLIC Source/Core)
set_target_properties(openhatter_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(openhatter_core PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2> $<$<NOT:$<CONFIG:Debug>>:/clang:-O3>)
    else()
        target_compile_options(openhatter_core PRIVATE $<$<NOT:$<CONFIG:Debug>>:/O2> $<$<NOT:$<CONFIG:Debug>>:/Oi> $<$<NOT:$<CONFIG:Debug>>:/Ot>)
    endif()
else()
    target_compile_options(openhatter_core PRIVATE $<$<NOT:$<CONFIG:Debug>>:-O3>)
endif()

if(OH_BUILD_PLUGIN)
    FetchContent_Declare(juce
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.9
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(juce)

    juce_add_binary_data(HatterAssets SOURCES assets/cymbal-motion.svg)
    set_target_properties(HatterAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)

    juce_add_plugin(OpenHatter
        COMPANY_NAME "Alan Marcero"
        BUNDLE_ID "com.alanmarcero.openhatter"
        PRODUCT_NAME "openHatter"
        PLUGIN_MANUFACTURER_CODE Amrc
        PLUGIN_CODE Ohat
        FORMATS VST3 AU LV2 Standalone
        LV2URI "https://github.com/alanmarcero/openHatter"
        VST3_CATEGORIES Instrument Drum Synth
        AU_MAIN_TYPE kAudioUnitType_MusicDevice
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS FALSE
        COPY_PLUGIN_AFTER_BUILD FALSE
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png")

    target_sources(OpenHatter PRIVATE
        Source/Plugin/Parameters.cpp
        Source/Plugin/Presets.cpp
        Source/Plugin/EdmLookAndFeel.cpp
        Source/Plugin/Controls.cpp
        Source/Plugin/Panels.cpp
        Source/Plugin/PluginProcessor.cpp
        Source/Plugin/PluginEditor.cpp
        Source/suite/AbCompare.cpp
        Source/suite/ParameterUndo.cpp
        Source/suite/PresetBrowser.cpp
        Source/suite/PresetLibrary.cpp
        Source/suite/WavDragButton.cpp
        Source/suite/SuiteBar.cpp)

    target_include_directories(OpenHatter PRIVATE
        Source/Core
        Source/Plugin
        Source/suite)

    target_compile_definitions(OpenHatter PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0)

    if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(OpenHatter PRIVATE $<$<NOT:$<CONFIG:Debug>>:/clang:-O3>)
    endif()
    set(OH_LTO_FLAGS juce::juce_recommended_lto_flags)
    if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set(OH_LTO_FLAGS "")
    endif()

    target_link_libraries(OpenHatter
        PRIVATE
            openhatter_core
            HatterAssets
            juce::juce_audio_processors
            juce::juce_audio_utils
            juce::juce_gui_basics
        PUBLIC
            juce::juce_recommended_config_flags
            ${OH_LTO_FLAGS}
            juce::juce_recommended_warning_flags)

    openam_configure_audio_drivers(OpenHatter)
    openam_attach_low_latency_standalone(OpenHatter "${CMAKE_CURRENT_SOURCE_DIR}/Source/suite/LowLatencyStandaloneApp.cpp")
    openam_add_clap_target(OpenHatter "com.alanmarcero.openhatter" instrument drum synthesizer)
    openam_sign_macos_bundles(OpenHatter)
endif()

if(OH_BUILD_TESTS)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.9.1
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(Catch2)

    add_executable(openhatter_tests
        Tests/HatSynthTests.cpp
        Tests/EffectsTests.cpp
        Tests/HatEngineTests.cpp)

    target_include_directories(openhatter_tests PRIVATE Tests)
    target_link_libraries(openhatter_tests PRIVATE openhatter_core Catch2::Catch2WithMain)

    enable_testing()
    include(Catch)
    catch_discover_tests(openhatter_tests)

    if(OH_BUILD_PLUGIN)
        add_executable(openhatter_plugin_tests Tests/PluginTests.cpp Tests/SuiteTests.cpp)
        target_include_directories(openhatter_plugin_tests PRIVATE
            Source/Plugin Source/Core Source/suite
            $<TARGET_PROPERTY:OpenHatter,INCLUDE_DIRECTORIES>)
        target_compile_definitions(openhatter_plugin_tests PRIVATE $<TARGET_PROPERTY:OpenHatter,COMPILE_DEFINITIONS>)
        target_link_libraries(openhatter_plugin_tests PRIVATE OpenHatter Catch2::Catch2WithMain)
        catch_discover_tests(openhatter_plugin_tests)
    endif()
endif()
