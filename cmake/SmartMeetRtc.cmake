# The official SDK is /MD Release-only. Always isolate it behind a C ABI DLL,
# including when the Qt application is /MDd Debug.
set(SMARTMEET_LIVEKIT_SDK_ROOT "${CMAKE_SOURCE_DIR}/build/webrtc/sdk/1.13.1/livekit-sdk-windows-x64-1.13.1"
    CACHE PATH "LiveKit 1.13.1 Windows x64 release SDK")
option(SMARTMEET_ENABLE_RTC "Build the LiveKit native media bridge" OFF)
if(SMARTMEET_ENABLE_RTC)
    if(NOT MSVC OR NOT EXISTS "${SMARTMEET_LIVEKIT_SDK_ROOT}/bin/livekit.dll")
        message(FATAL_ERROR "RTC currently requires MSVC x64 and SMARTMEET_LIVEKIT_SDK_ROOT (see rtc/README.md)")
    endif()
    include(ExternalProject)
    if(POLICY CMP0112)
        cmake_policy(SET CMP0112 NEW)
    endif()
    find_program(SMARTMEET_RTC_NINJA NAMES ninja HINTS "D:/MinGW/mingw64/bin")
    if(NOT SMARTMEET_RTC_NINJA)
        message(FATAL_ERROR "Ninja is required for the separate Release bridge build")
    endif()
    set(SMARTMEET_RTC_BRIDGE_DIR "${CMAKE_BINARY_DIR}/rtc-native-release")
    ExternalProject_Add(smartmeet_rtc_native
        SOURCE_DIR "${CMAKE_SOURCE_DIR}/rtc/native"
        BINARY_DIR "${SMARTMEET_RTC_BRIDGE_DIR}"
        CMAKE_GENERATOR Ninja
        CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release
            "-DCMAKE_MAKE_PROGRAM=${SMARTMEET_RTC_NINJA}"
            "-DLIVEKIT_SDK_ROOT=${SMARTMEET_LIVEKIT_SDK_ROOT}"
        BUILD_ALWAYS TRUE INSTALL_COMMAND "")
    add_custom_target(smartmeet_rtc_runtime ALL
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${SMARTMEET_RTC_BRIDGE_DIR}/smartmeet_rtc_bridge.dll"
            "${SMARTMEET_LIVEKIT_SDK_ROOT}/bin/livekit.dll"
            "${SMARTMEET_LIVEKIT_SDK_ROOT}/bin/livekit_ffi.dll"
            "$<TARGET_FILE_DIR:SmartMeet>"
        DEPENDS smartmeet_rtc_native)
    add_dependencies(SmartMeet smartmeet_rtc_runtime)
    install(FILES "${SMARTMEET_RTC_BRIDGE_DIR}/smartmeet_rtc_bridge.dll"
        "${SMARTMEET_LIVEKIT_SDK_ROOT}/bin/livekit.dll"
        "${SMARTMEET_LIVEKIT_SDK_ROOT}/bin/livekit_ffi.dll" DESTINATION bin)
endif()
