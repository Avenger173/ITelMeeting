cmake_minimum_required(VERSION 3.25)
project(SmartMeetBeautyChecks LANGUAGES CXX)
include(../../cmake/SmartMeetMsvcDeps.cmake)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Widgets OpenGL Test)
set(OPENCV_ROOT "D:/Opencv/opencv-4.8.0-windows/opencv/build" CACHE PATH "OpenCV SDK")
add_executable(smartmeet_beauty_check test_beauty.cpp ../../gpubeautyprocessor.cpp ../../gpubeautyprocessor.h
    ../../beautysettingsdialog.cpp ../../beautysettingsdialog.h ../../beautysettings.h
    ../../desktopstyle.cpp ../../desktopstyle.h)
target_sources(smartmeet_beauty_check PRIVATE ../../facelandmarktracker.cpp ../../facelandmarktracker.h)
target_compile_features(smartmeet_beauty_check PRIVATE cxx_std_17)
target_compile_options(smartmeet_beauty_check PRIVATE /utf-8)
target_include_directories(smartmeet_beauty_check PRIVATE "${OPENCV_ROOT}/include")
target_link_libraries(smartmeet_beauty_check PRIVATE Qt6::Widgets Qt6::OpenGL Qt6::Test
    "${OPENCV_ROOT}/x64/vc16/lib/opencv_world480$<$<CONFIG:Debug>:d>.lib")
