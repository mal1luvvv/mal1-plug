cmake_minimum_required(VERSION 3.22)
project(AutoMasterAssistant VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(AUTOMASTER_CORE_ONLY "Build native DSP tests without JUCE" OFF)
include(CTest)
add_library(AutoMasterDsp STATIC Source/Analysis.cpp Source/MasterDsp.cpp)
set_target_properties(AutoMasterDsp PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(AutoMasterDsp PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Source")
if(MSVC)
    target_compile_options(AutoMasterDsp PRIVATE /utf-8 /W4)
endif()

if(BUILD_TESTING)
    add_executable(AutoMasterDspTest Tests/MasterDspTest.cpp)
    target_link_libraries(AutoMasterDspTest PRIVATE AutoMasterDsp)
    if(MSVC)
        target_compile_options(AutoMasterDspTest PRIVATE /utf-8)
    endif()
    add_test(NAME AutoMaster.AnalysisAndMastering COMMAND AutoMasterDspTest)
endif()

if(AUTOMASTER_CORE_ONLY)
    return()
endif()

set(JUCE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vendor/JUCE" CACHE PATH
    "Путь к локальному дереву исходников JUCE 7.x")

# ASSUMPTION: JUCE уже распакован локально. Конфигурация обходится без загрузок.
get_filename_component(juce_source "${JUCE_SOURCE_DIR}" ABSOLUTE
    BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
if(NOT EXISTS "${juce_source}/CMakeLists.txt"
   OR NOT EXISTS "${juce_source}/modules/juce_audio_utils/juce_audio_utils.h")
    message(FATAL_ERROR
        "Local JUCE 7.x sources are required. Set -DJUCE_SOURCE_DIR=<path>. "
        "Checked: ${juce_source}")
endif()

add_subdirectory("${juce_source}" "${CMAKE_CURRENT_BINARY_DIR}/JUCE" EXCLUDE_FROM_ALL)
get_directory_property(juce_version DIRECTORY "${juce_source}" DEFINITION JUCE_VERSION)
if(NOT juce_version MATCHES "^7\\.")
    message(FATAL_ERROR "JUCE 7.x is required. Detected: '${juce_version}'")
endif()

set(product_name "AutoMaster Assistant")
set(processor_sources Source/PluginProcessor.cpp Source/PluginEditor.cpp)

function(configure_automaster_target target)
    target_compile_definitions(${target}
        PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
        PRIVATE "AUTOMASTER_PRODUCT_NAME=\"${product_name}\"")
    target_link_libraries(${target}
        PRIVATE AutoMasterDsp juce::juce_audio_utils
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8)
    endif()
endfunction()

# ASSUMPTION: Фиксированные идентификаторы сохраняются при переходе к следующим этапам.
juce_add_plugin(AutoMasterAssistant
    COMPANY_NAME "AutoMaster Audio"
    BUNDLE_ID "com.automasteraudio.automasterassistant"
    PLUGIN_MANUFACTURER_CODE AuMa
    PLUGIN_CODE AmAs
    FORMATS VST3 Standalone
    VST3_CATEGORIES Fx Mastering
    PRODUCT_NAME "${product_name}"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(AutoMasterAssistant PRIVATE ${processor_sources})
configure_automaster_target(AutoMasterAssistant)

if(BUILD_TESTING)
    juce_add_console_app(AutoMasterPassthroughTest PRODUCT_NAME "AutoMaster Passthrough Test")
    target_sources(AutoMasterPassthroughTest PRIVATE
        ${processor_sources}
        Tests/PassThroughTest.cpp)
    configure_automaster_target(AutoMasterPassthroughTest)
    add_test(NAME AutoMaster.BitExactPassthrough COMMAND AutoMasterPassthroughTest)

    juce_add_console_app(AutoMasterPluginTest PRODUCT_NAME "AutoMaster Plugin Test")
    target_sources(AutoMasterPluginTest PRIVATE ${processor_sources} Tests/PluginTest.cpp)
    configure_automaster_target(AutoMasterPluginTest)
    add_test(NAME AutoMaster.PluginStateAndAnalysis COMMAND AutoMasterPluginTest)
endif()
