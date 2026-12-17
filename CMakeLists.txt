cmake_minimum_required(VERSION 3.22)

project(ClassicVienna290 VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 1. Fetch or link JUCE 7/8
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    add_subdirectory(JUCE juce)
else()
    include(FetchContent)
    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        8.0.4
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(JUCE)
endif()

# 2. Asset Obfuscation Pre-Build Hook & BinaryData Generation
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(RAW_ASSET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/assets")
set(SHIELDED_ASSET_DIR "${CMAKE_CURRENT_BINARY_DIR}/shielded_assets")

file(MAKE_DIRECTORY "${SHIELDED_ASSET_DIR}")

execute_process(
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/pack_assets.py"
            "${RAW_ASSET_DIR}"
            "${SHIELDED_ASSET_DIR}"
    RESULT_VARIABLE PACK_STATUS
)

if (NOT PACK_STATUS EQUAL 0)
    message(FATAL_ERROR "Asset obfuscation failed.")
endif()

file(GLOB SHIELDED_ASSETS "${SHIELDED_ASSET_DIR}/*.bin")

juce_add_binary_data(PluginAssets
    SOURCES
        ${SHIELDED_ASSETS}
)

# 3. Create the Plugin Target
set(PLUGIN_FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND PLUGIN_FORMATS AU)
endif()

if(DEFINED ENV{CI})
    set(AUTO_COPY_AFTER_BUILD FALSE)
else()
    set(AUTO_COPY_AFTER_BUILD TRUE)
endif()

set(SFAL_ICON_BIG   "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/exported/png/classic_290_1024.png")
set(SFAL_ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/exported/png/classic_290_128.png")
if(EXISTS "${SFAL_ICON_BIG}" AND EXISTS "${SFAL_ICON_SMALL}")
    set(SFAL_ICON_ARGS ICON_BIG "${SFAL_ICON_BIG}" ICON_SMALL "${SFAL_ICON_SMALL}")
endif()

juce_add_plugin(ClassicVienna290
    VERSION 2.0.0
    COMPANY_NAME "Signal Forge Audio Labs"
    BUNDLE_ID "com.SignalForgeAudioLabs.ClassicVienna290"
    DESCRIPTION "97-Key Concert Grand Piano"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD ${AUTO_COPY_AFTER_BUILD}
    PLUGIN_MANUFACTURER_CODE Sfal
    PLUGIN_CODE Cv90
    FORMATS ${PLUGIN_FORMATS}
    PRODUCT_NAME "Classic Vienna 290"
    ${SFAL_ICON_ARGS}
)

# 4. Source Files & Include Directories
target_sources(ClassicVienna290
    PRIVATE
        src/PluginProcessor.cpp
        src/PluginProcessor.h
        src/PluginEditor.cpp
        src/PluginEditor.h
        src/BsendorferMicDSP.cpp
        src/BsendorferMicDSP.h
        src/MicAssetLoader.h
        src/PianoHarpViewComponent.h
        src/Parameters.h
        src/SoundFontEngine.h
        src/PianoAcousticEngine.h
        src/DamperClunkModel.h
        src/LicenseManager.h
        src/CenterMonitorView.h
        src/AssetShield.h
        src/IRShieldLoader.h
        src/UIConfig.h
        libs/tsf.h
)

target_include_directories(ClassicVienna290
    PRIVATE
        src
        libs
)

# Pass ASSETS_DIRECTORY macro so the GUI knows the local relative path in debug builds
target_compile_definitions(ClassicVienna290
    PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        ASSETS_DIR_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets"
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(ClassicVienna290
        PUBLIC
            JUCE_ALSA=1
            JUCE_JACK=1
    )
    target_compile_options(ClassicVienna290 PUBLIC -ffunction-sections -fdata-sections)
    target_link_options(ClassicVienna290 PUBLIC "-Wl,--gc-sections")
endif()

# 5. Link JUCE Modules & Assets
target_link_libraries(ClassicVienna290
    PRIVATE
        PluginAssets
        ${CMAKE_DL_LIBS}
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_cryptography
        juce::juce_dsp
        juce::juce_gui_basics
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
