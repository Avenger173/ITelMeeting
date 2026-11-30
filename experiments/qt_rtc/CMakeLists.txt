cmake_minimum_required(VERSION 3.25)
project(SmartMeetQtRtcSmoke LANGUAGES CXX)
include(../../cmake/SmartMeetMsvcDeps.cmake)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Core Gui Multimedia WebSockets Network)
set(FFMPEG_ROOT "D:/lib/ffmpeg-7.1.1-full_build-shared" CACHE PATH "FFmpeg SDK")
set(SMARTMEET_RTC_DLL_DIR "" CACHE PATH "Release bridge DLL directory")
add_executable(smartmeet_qt_rtc_smoke main.cpp ../../rtc/rtcsession.cpp ../../rtc/rtcsession.h)
target_compile_features(smartmeet_qt_rtc_smoke PRIVATE cxx_std_17)
target_compile_options(smartmeet_qt_rtc_smoke PRIVATE /utf-8)
target_include_directories(smartmeet_qt_rtc_smoke PRIVATE "${FFMPEG_ROOT}/include")
target_link_libraries(smartmeet_qt_rtc_smoke PRIVATE Qt6::Core Qt6::Gui Qt6::Multimedia
    Qt6::WebSockets Qt6::Network "${FFMPEG_ROOT}/lib/swresample.lib" "${FFMPEG_ROOT}/lib/avutil.lib")
add_custom_command(TARGET smartmeet_qt_rtc_smoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${SMARTMEET_RTC_DLL_DIR}/smartmeet_rtc_bridge.dll"
        "${SMARTMEET_RTC_DLL_DIR}/livekit.dll" "${SMARTMEET_RTC_DLL_DIR}/livekit_ffi.dll"
        "$<TARGET_FILE_DIR:smartmeet_qt_rtc_smoke>"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${FFMPEG_ROOT}/bin" "$<TARGET_FILE_DIR:smartmeet_qt_rtc_smoke>")
