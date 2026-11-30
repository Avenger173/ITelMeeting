cmake_minimum_required(VERSION 3.25)
project(SmartMeetRtcBridge LANGUAGES CXX)
include(../../cmake/SmartMeetMsvcDeps.cmake)
set(LIVEKIT_SDK_ROOT "" CACHE PATH "Extracted LiveKit 1.13.1 Windows SDK")
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    message(FATAL_ERROR "Build the SDK bridge separately with MSVC Release (/MD)")
endif()
add_library(livekit_ffi SHARED IMPORTED)
set_target_properties(livekit_ffi PROPERTIES
    IMPORTED_IMPLIB "${LIVEKIT_SDK_ROOT}/lib/livekit_ffi.dll.lib"
    IMPORTED_LOCATION "${LIVEKIT_SDK_ROOT}/bin/livekit_ffi.dll")
find_package(LiveKit 1.13.1 EXACT CONFIG REQUIRED
    PATHS "${LIVEKIT_SDK_ROOT}/lib/cmake/LiveKit" NO_DEFAULT_PATH)
add_library(smartmeet_rtc_bridge SHARED rtc_bridge.cpp rtc_bridge.h)
target_compile_features(smartmeet_rtc_bridge PRIVATE cxx_std_17)
set_property(TARGET smartmeet_rtc_bridge PROPERTY MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
target_compile_definitions(smartmeet_rtc_bridge PRIVATE SMRTC_BUILD NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(smartmeet_rtc_bridge PRIVATE /utf-8 /W4 /EHsc)
target_link_libraries(smartmeet_rtc_bridge PRIVATE LiveKit::livekit)
add_custom_command(TARGET smartmeet_rtc_bridge POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${LIVEKIT_SDK_ROOT}/bin/livekit.dll" "${LIVEKIT_SDK_ROOT}/bin/livekit_ffi.dll"
        "$<TARGET_FILE_DIR:smartmeet_rtc_bridge>")
