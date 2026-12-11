cmake_minimum_required(VERSION 3.22)
project(SmaxLoopDesktop VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

set(VELOPACK_VERSION "1.3.39-g8d2844f")
FetchContent_Declare(velopack_libc
    URL "https://github.com/velopack/velopack/releases/download/${VELOPACK_VERSION}/velopack_libc_${VELOPACK_VERSION}.zip"
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(velopack_libc)
file(GLOB_RECURSE VELOPACK_HEADERS "${velopack_libc_SOURCE_DIR}/Velopack.h" "${velopack_libc_SOURCE_DIR}/include/Velopack.h")
if(NOT VELOPACK_HEADERS)
    message(FATAL_ERROR "Velopack.h was not found in the Velopack SDK archive.")
endif()
get_filename_component(VELOPACK_INCLUDE_DIR "${VELOPACK_HEADERS}" DIRECTORY)
file(GLOB_RECURSE VELOPACK_DLLS "${velopack_libc_SOURCE_DIR}/*.dll")
if(NOT VELOPACK_DLLS)
    message(FATAL_ERROR "Velopack runtime DLL was not found in the SDK archive.")
endif()

if(DEFINED ENV{SMAX_APP_VERSION})
    set(SMAX_APP_VERSION "$ENV{SMAX_APP_VERSION}")
else()
    set(SMAX_APP_VERSION "0.1.0-beta.1")
endif()

set(SMAX_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/smax-loop-icon.png")
if(NOT EXISTS "${SMAX_ICON}")
    message(FATAL_ERROR "Smax Loop icon PNG is missing. Run desktop/scripts/generate-icons.py before configuring.")
endif()

juce_add_gui_app(SmaxLoop PRODUCT_NAME "Smax Loop" COMPANY_NAME "Smaxboss" BUNDLE_ID "com.smaxboss.smaxloop" ICON_BIG "${SMAX_ICON}" ICON_SMALL "${SMAX_ICON}")
target_sources(SmaxLoop PRIVATE src/Main.cpp)
target_include_directories(SmaxLoop PRIVATE "${VELOPACK_INCLUDE_DIR}")
target_compile_definitions(SmaxLoop PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 SMAX_VERSION="${SMAX_APP_VERSION}" SMAX_UPDATE_REPO="https://github.com/Smaxboss/Smax-Loop-2")
target_link_libraries(SmaxLoop PRIVATE juce::juce_audio_utils juce::juce_audio_devices juce::juce_recommended_config_flags juce::juce_recommended_warning_flags mfplat mfreadwrite mfuuid ole32)
foreach(VELOPACK_DLL IN LISTS VELOPACK_DLLS)
    add_custom_command(TARGET SmaxLoop POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${VELOPACK_DLL}" "$<TARGET_FILE_DIR:SmaxLoop>")
endforeach()

# Fast, backend-independent tests for the new project and transport foundation.
enable_testing()
add_executable(SmaxLoopCoreTests tests/CoreTests.cpp)
target_include_directories(SmaxLoopCoreTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME SmaxLoopCoreTests COMMAND SmaxLoopCoreTests)
