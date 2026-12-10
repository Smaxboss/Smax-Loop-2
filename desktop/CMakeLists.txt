cmake_minimum_required(VERSION 3.22)
project(SmaxLoopDesktop VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(JUCE)

juce_add_gui_app(SmaxLoop
    PRODUCT_NAME "Smax Loop"
    COMPANY_NAME "Smaxboss"
    BUNDLE_ID "com.smaxboss.smaxloop"
)

target_sources(SmaxLoop PRIVATE
    src/Main.cpp
    src/LoopEngine.cpp
)

target_compile_definitions(SmaxLoop PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:SmaxLoop,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:SmaxLoop,JUCE_VERSION>"
)

target_link_libraries(SmaxLoop PRIVATE
    juce::juce_audio_utils
    juce::juce_audio_devices
    juce::juce_audio_basics
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)
