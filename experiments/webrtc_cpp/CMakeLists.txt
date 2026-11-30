cmake_minimum_required(VERSION 3.25)
project(SmartMeetRtcProbe LANGUAGES CXX)

set(LIVEKIT_SDK_ROOT "" CACHE PATH "Extracted LiveKit Windows x64 release SDK")
if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "This probe validates the Windows/MSVC release SDK")
endif()
if(NOT EXISTS "${LIVEKIT_SDK_ROOT}/bin/livekit.dll")
    message(FATAL_ERROR "Set LIVEKIT_SDK_ROOT to the extracted SDK directory")
endif()
if(CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "Release SDK ABI" FORCE)
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    message(FATAL_ERROR "The bundled SDK is Release-only; use -DCMAKE_BUILD_TYPE=Release")
endif()

# The official release export names its FFI dependency without exporting a target.
add_library(livekit_ffi SHARED IMPORTED)
set_target_properties(livekit_ffi PROPERTIES
    IMPORTED_IMPLIB "${LIVEKIT_SDK_ROOT}/lib/livekit_ffi.dll.lib"
    IMPORTED_LOCATION "${LIVEKIT_SDK_ROOT}/bin/livekit_ffi.dll")
find_package(LiveKit 1.13.1 EXACT CONFIG REQUIRED
    PATHS "${LIVEKIT_SDK_ROOT}/lib/cmake/LiveKit" NO_DEFAULT_PATH)

add_executable(smartmeet_rtc_probe main.cpp)
target_compile_features(smartmeet_rtc_probe PRIVATE cxx_std_17)
set_property(TARGET smartmeet_rtc_probe PROPERTY MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
target_compile_definitions(smartmeet_rtc_probe PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(smartmeet_rtc_probe PRIVATE /utf-8 /W4 /EHsc)
target_link_libraries(smartmeet_rtc_probe PRIVATE LiveKit::livekit winmm)
add_custom_command(TARGET smartmeet_rtc_probe POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${LIVEKIT_SDK_ROOT}/bin/livekit.dll"
        "${LIVEKIT_SDK_ROOT}/bin/livekit_ffi.dll"
        "$<TARGET_FILE_DIR:smartmeet_rtc_probe>")
