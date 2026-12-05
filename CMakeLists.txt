cmake_minimum_required(VERSION 3.25)

# ------------------------------------------------------------------------------------------
# Ondas EQ: intelligent equalizer, CLAP / VST3 for Linux. AGPL-3.0-or-later.
# ------------------------------------------------------------------------------------------

set(ONDAS_SHARED_DEPS "${CMAKE_CURRENT_SOURCE_DIR}/../deps" CACHE PATH "Shared third-party folder (JUCE, clap-juce-extensions)")
set(ONDAS_JUCE_DIR "${ONDAS_SHARED_DEPS}/JUCE-8.0.15" CACHE PATH "JUCE 8 checkout")
set(ONDAS_CLAP_JUCE_DIR "${ONDAS_SHARED_DEPS}/clap-juce-extensions" CACHE PATH "clap-juce-extensions checkout")
set(ONDAS_ZL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ZLEqualizer" CACHE PATH "ZLEqualizer checkout (DSP base)")

project(OndasEQ VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(ONDAS_BUILD_TESTS "Build the unit and parity tests" ON)

# Highway (SIMD, used by the ZLEqualizer filters): static dispatch, x86-64-v2 baseline (SSE4.2), as ZLEqualizer's SSE4.
set(HWY_FORCE_STATIC_LIBS ON CACHE BOOL "" FORCE)
set(HWY_ENABLE_CONTRIB OFF CACHE BOOL "" FORCE)
set(HWY_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
set(HWY_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(HWY_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(HWY_COMPILE_ONLY_STATIC ON CACHE BOOL "" FORCE)
set(ONDAS_ARCH_FLAGS -march=x86-64-v2 -maes -mpclmul)
add_compile_definitions(HWY_COMPILE_ONLY_STATIC)
add_compile_options(${ONDAS_ARCH_FLAGS})
add_subdirectory(${ONDAS_ZL_DIR}/highway ${PROJECT_BINARY_DIR}/highway EXCLUDE_FROM_ALL)

add_subdirectory(${ONDAS_JUCE_DIR} ${PROJECT_BINARY_DIR}/juce EXCLUDE_FROM_ALL)
add_subdirectory(${ONDAS_CLAP_JUCE_DIR} ${PROJECT_BINARY_DIR}/clap-juce-extensions EXCLUDE_FROM_ALL)

# DSP core: JUCE-free, real-time safe, tested on its own.
add_library(ondas_dsp STATIC
    src/dsp/Equalizer.cpp
    src/dsp/LinearPhase.cpp
    src/dsp/MidSide.cpp
    src/dsp/Smart.cpp
    src/dsp/SmartModel.cpp
    src/dsp/Unmask.cpp
    src/dsp/Match.cpp
    src/dsp/AnalysisFile.cpp
    src/dsp/BandFit.cpp
    src/group/GroupLink.cpp
    src/group/GroupNode.cpp
    src/group/Protocol.cpp
    src/group/Observation.cpp
    src/group/Deriver.cpp
    src/group/Dynamic.cpp
    ${ONDAS_ZL_DIR}/source/dsp/filter/iir_filter/coeff/ivantsov_coeff.cpp
    ${ONDAS_ZL_DIR}/source/dsp/filter/iir_filter/coeff/ivantsov_svf_coeff.cpp
    ${ONDAS_ZL_DIR}/source/dsp/filter/ideal_filter/coeff/ideal_coeff.cpp)
target_include_directories(ondas_dsp PUBLIC src ${ONDAS_ZL_DIR}/source ${ONDAS_ZL_DIR}/highway)
find_package(Threads REQUIRED)
target_link_libraries(ondas_dsp PUBLIC hwy Threads::Threads)

juce_add_plugin(OndasEQ
    COMPANY_NAME "Zencha"
    COMPANY_WEBSITE "https://zencha.org"
    COMPANY_EMAIL "107601402+Donmanouche@users.noreply.github.com"
    PLUGIN_MANUFACTURER_CODE Zcha
    PLUGIN_CODE Onda
    PRODUCT_NAME "Ondas EQ"
    FORMATS VST3 Standalone
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    VST3_CATEGORIES Fx EQ
    COPY_PLUGIN_AFTER_BUILD FALSE)

clap_juce_extensions_plugin(TARGET OndasEQ
    CLAP_ID "org.zencha.ondaseq"
    CLAP_FEATURES audio-effect equalizer analyzer stereo)

set(ONDAS_PLUGIN_SOURCES
    src/plugin/Parameters.cpp
    src/plugin/LinearPhaseEngine.cpp
    src/plugin/ProfileStore.cpp
    src/plugin/SmartEngine.cpp
    src/plugin/MatchEngine.cpp
    src/plugin/ReferenceLibrary.cpp
    src/plugin/TargetCatalog.cpp
    src/plugin/SpectrumTap.cpp
    src/plugin/Channels.cpp
    src/plugin/PluginProcessor.cpp
    src/plugin/PluginEditor.cpp
    src/ui/GroupView.cpp
    src/ui/Logo.cpp
    src/ui/SmartView.cpp
    src/ui/TargetBrowser.cpp
    src/ui/Look.cpp
    src/ui/EqView.cpp)
# the trained smart model built into the plug-in (used when no model file is installed)
juce_add_binary_data(OndasEQ_Data HEADER_NAME BinaryData.h NAMESPACE OndasData SOURCES resources/smart-model.json)
set_target_properties(OndasEQ_Data PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_sources(OndasEQ PRIVATE ${ONDAS_PLUGIN_SOURCES})
target_compile_definitions(OndasEQ PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0 JUCE_USE_MP3AUDIOFORMAT=1)
# link-time optimisation: off for builds with gcc 12, whose LTO can drop a static table of JUCE's Ogg Vorbis decoder
option(ONDAS_LTO "Link-time optimisation of the plug-in" ON)
target_link_libraries(OndasEQ PRIVATE ondas_dsp OndasEQ_Data
    juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
if(ONDAS_LTO)
    target_link_libraries(OndasEQ PUBLIC juce::juce_recommended_lto_flags)
endif()

if(ONDAS_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    enable_testing()
    add_executable(ondas_tests tests/test_main.cpp tests/test_filters.cpp tests/test_linear_phase.cpp tests/test_midside.cpp tests/test_dynamics.cpp tests/test_smart.cpp tests/test_unmask.cpp tests/test_group.cpp tests/test_match.cpp)
    target_link_libraries(ondas_tests PRIVATE ondas_dsp z)   # system zlib (tests only)
    add_test(NAME ondas_tests COMMAND ondas_tests)
endif()

# Development tools (not part of the published sources)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools)
# Command-line tools
juce_add_console_app(ondas_profile PRODUCT_NAME "ondas_profile")
target_sources(ondas_profile PRIVATE tools/ondas_profile/main.cpp src/plugin/ProfileStore.cpp src/plugin/ReferenceLibrary.cpp
    src/plugin/TargetCatalog.cpp)
target_compile_definitions(ondas_profile PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_USE_MP3AUDIOFORMAT=1)
target_link_libraries(ondas_profile PRIVATE ondas_dsp juce::juce_audio_formats juce::juce_recommended_config_flags)

# Editor snapshot (documentation, UI checks): the plug-in's code in a plain app.
juce_add_gui_app(ondas_snapshot PRODUCT_NAME "ondas_snapshot")
target_sources(ondas_snapshot PRIVATE tools/ondas_snapshot/main.cpp ${ONDAS_PLUGIN_SOURCES})
target_compile_definitions(ondas_snapshot PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_DISPLAY_SPLASH_SCREEN=0 JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_USE_MP3AUDIOFORMAT=1)
target_link_libraries(ondas_snapshot PRIVATE ondas_dsp OndasEQ_Data juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)

# Feature audit: every control of the three tabs, what the plug-in shows against what it does.
juce_add_gui_app(ondas_audit PRODUCT_NAME "ondas_audit")
target_sources(ondas_audit PRIVATE tools/ondas_audit/main.cpp tools/ondas_audit/scenarios.cpp ${ONDAS_PLUGIN_SOURCES})
target_compile_definitions(ondas_audit PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0 JUCE_DISPLAY_SPLASH_SCREEN=0 JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_USE_MP3AUDIOFORMAT=1)
target_link_libraries(ondas_audit PRIVATE ondas_dsp OndasEQ_Data juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)
endif()
