cmake_minimum_required(VERSION 3.22)
project(SmaxLoopDesktopV2 VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
set(JUCE_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
set(JUCE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(JUCE)

add_library(SmaxLoopCore
    src/core/ProjectState.cpp
    src/core/Transport.cpp
)
target_include_directories(SmaxLoopCore PUBLIC src)
target_compile_features(SmaxLoopCore PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(SmaxLoopCore PRIVATE /W4 /permissive-)
else()
    target_compile_options(SmaxLoopCore PRIVATE -Wall -Wextra -Wpedantic)
endif()

juce_add_gui_app(SmaxLoopV2
    PRODUCT_NAME "Smax Loop"
    COMPANY_NAME "Smaxboss"
    BUNDLE_ID "com.smaxboss.smaxloop.v2"
)
target_sources(SmaxLoopV2 PRIVATE src/app/Main.cpp)
target_link_libraries(SmaxLoopV2 PRIVATE
    SmaxLoopCore
    juce::juce_audio_utils
    juce::juce_audio_devices
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)
target_compile_definitions(SmaxLoopV2 PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
)

enable_testing()
add_executable(SmaxLoopCoreTests tests/CoreTests.cpp)
target_link_libraries(SmaxLoopCoreTests PRIVATE SmaxLoopCore)
add_test(NAME SmaxLoopCoreTests COMMAND SmaxLoopCoreTests)
