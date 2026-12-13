cmake_minimum_required(VERSION 3.24)

project(SmaxLoopRoot VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)
include(FetchContent)

# Pin JUCE to a known release; do not silently track a moving branch.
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
    src/app/Main.cpp
    src/audio/AudioDeviceDiscovery.cpp
    src/audio/AudioDeviceSetupService.cpp
    src/audio/AudioCallbackBridge.cpp
    src/audio/AudioEngine.cpp
)

if(NOT DEFINED VELOPACK_INCLUDE_DIR OR NOT DEFINED VELOPACK_LIBRARY)
    message(FATAL_ERROR "Velopack C++ SDK is required. Set VELOPACK_INCLUDE_DIR and VELOPACK_LIBRARY.")
endif()

target_include_directories(SmaxLoop PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    "${VELOPACK_INCLUDE_DIR}"
)

target_link_libraries(SmaxLoop PRIVATE "${VELOPACK_LIBRARY}")

target_compile_features(SmaxLoop PRIVATE cxx_std_20)

target_compile_definitions(SmaxLoop PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
)

target_link_libraries(SmaxLoop PRIVATE
    juce::juce_gui_extra
    juce::juce_audio_utils
)

if(WIN32)
    target_link_libraries(SmaxLoop PRIVATE mfplat mfreadwrite mfuuid ole32)
endif()

if(BUILD_TESTING)
    add_executable(smaxloop_root_tests
        tests/RootSmokeTest.cpp
    )
    target_include_directories(smaxloop_root_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    target_compile_features(smaxloop_root_tests PRIVATE cxx_std_20)
    add_test(NAME smaxloop_root_smoke COMMAND smaxloop_root_tests)
endif()
