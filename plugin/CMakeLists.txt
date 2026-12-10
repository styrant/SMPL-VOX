cmake_minimum_required(VERSION 3.22)
project(SMPL_VOX VERSION 1.5.7)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE 9.0.7. Pass -DJUCE_DIR=/path/to/JUCE to use a local checkout; otherwise it is fetched.
set(JUCE_DIR "" CACHE PATH "Path to a local JUCE checkout")
if(JUCE_DIR)
    add_subdirectory(${JUCE_DIR} ${CMAKE_BINARY_DIR}/JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 9.0.7
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# host-native right-click menu with plugin items (see cmake/PatchJuce.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/PatchJuce.cmake)
if(JUCE_DIR)
    smpl_patch_juce("${JUCE_DIR}")
else()
    smpl_patch_juce("${juce_SOURCE_DIR}")
endif()

option(SMPL_VOX_STANDALONE "Also build the standalone app (future editor)" OFF)
set(SMPL_FORMATS VST3)
if(APPLE)
    list(APPEND SMPL_FORMATS AU)
endif()
if(SMPL_VOX_STANDALONE)
    list(APPEND SMPL_FORMATS Standalone)
endif()

juce_add_plugin(SMPL_VOX
    COMPANY_NAME "SMPL"
    PLUGIN_MANUFACTURER_CODE Smpl
    PLUGIN_CODE Slvl
    FORMATS ${SMPL_FORMATS}
    PRODUCT_NAME "SMPL VOX"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Dynamics
    NEEDS_WEB_BROWSER FALSE
    NEEDS_CURL FALSE)

target_sources(SMPL_VOX PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

set(SMPL_BUILD "0" CACHE STRING "CI build number (0 = local build); used by the update check")
target_compile_definitions(SMPL_VOX PUBLIC
    SMPL_BUILD=${SMPL_BUILD}
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(SMPL_VOX
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# Offline DSP test (no JUCE needed)
add_executable(engine_test tests/engine_test.cpp)
add_executable(res_test tests/res_test.cpp)
add_executable(limit_test tests/limit_test.cpp)

# Editor snapshot test (renders the UI with audio flowing; used to check the analyzer and layout)
option(SMPL_VOX_SNAPSHOT_TEST "Build the editor snapshot test" OFF)
if(SMPL_VOX_SNAPSHOT_TEST)
    add_executable(editor_snapshot tests/editor_snapshot.cpp)
    target_include_directories(editor_snapshot PRIVATE $<TARGET_PROPERTY:SMPL_VOX,INCLUDE_DIRECTORIES>)
    target_compile_definitions(editor_snapshot PRIVATE $<TARGET_PROPERTY:SMPL_VOX,COMPILE_DEFINITIONS>)
    target_link_libraries(editor_snapshot PRIVATE SMPL_VOX juce::juce_recommended_config_flags)
endif()

# SMPL Capture: renders test signals through any VST3 while stepping its parameters (training / modelling data)
option(SMPL_CAPTURE "Build the smpl-capture tool" ON)
if(SMPL_CAPTURE)
    juce_add_gui_app(smpl_capture PRODUCT_NAME "SMPL Capture" COMPANY_NAME "SMPL" VERSION 0.17.0)
    target_sources(smpl_capture PRIVATE capture/CaptureApp.cpp)
    set_target_properties(smpl_capture PROPERTIES OUTPUT_NAME "smpl-capture")
    target_compile_definitions(smpl_capture PRIVATE
        JUCE_PLUGINHOST_VST3=1
        JUCE_USE_FLAC=1
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_DISPLAY_SPLASH_SCREEN=0)
    target_link_libraries(smpl_capture PRIVATE
        juce::juce_audio_processors
        juce::juce_audio_formats
        juce::juce_dsp
        juce::juce_cryptography
        juce::juce_gui_extra
        juce::juce_recommended_config_flags)
endif()
