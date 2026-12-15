cmake_minimum_required(VERSION 3.25)
project(SmartMeetWorkbenchChecks LANGUAGES CXX)
include(../../cmake/SmartMeetMsvcDeps.cmake)
find_package(Qt6 REQUIRED COMPONENTS Core)
add_executable(smartmeet_paths_check test_paths.cpp ../../apppaths.cpp ../../apppaths.h)
target_compile_features(smartmeet_paths_check PRIVATE cxx_std_17)
target_compile_options(smartmeet_paths_check PRIVATE /utf-8)
target_link_libraries(smartmeet_paths_check PRIVATE Qt6::Core)

find_package(Qt6 REQUIRED COMPONENTS Widgets Test)
set(CMAKE_AUTOMOC ON)
add_executable(smartmeet_workspace_check test_workspace.cpp
    ../../workspaceview.cpp ../../workspaceview.h
    ../../accountdialog.cpp ../../accountdialog.h
    ../../desktopstyle.cpp ../../desktopstyle.h
    ../../meetinginvite.cpp ../../avatarstore.cpp ../../avatarstore.h)
target_compile_features(smartmeet_workspace_check PRIVATE cxx_std_17)
target_compile_options(smartmeet_workspace_check PRIVATE /utf-8)
target_link_libraries(smartmeet_workspace_check PRIVATE Qt6::Widgets Qt6::Test)
