cmake_minimum_required(VERSION 3.24)
project(os_shell_bar LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(NOT TARGET OsShell::UiUiSdk OR NOT TARGET OsShell::Services OR NOT TARGET OsShell::Headers)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/OsShellSdk.cmake")
endif()

add_library(os_shell_bar STATIC
    src/bar_model.cpp
    src/menu_popup.cpp
    src/overview_panel.cpp
    src/spatial_ring_panel.cpp
    src/taskbar_panel.cpp
    src/ui.cpp
    src/window_preview_popup.cpp
)
add_library(OsShell::Bar ALIAS os_shell_bar)
target_compile_features(os_shell_bar PUBLIC cxx_std_20)
set_target_properties(os_shell_bar PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_options(os_shell_bar PRIVATE -Wall -Wextra)
target_include_directories(os_shell_bar PUBLIC include PRIVATE src)
target_link_libraries(os_shell_bar PUBLIC OsShell::UiUiSdk OsShell::Services OsShell::Headers)

option(OS_SHELL_BAR_TESTS "Build the bar's unit tests and its test harness" ${PROJECT_IS_TOP_LEVEL})
if(OS_SHELL_BAR_TESTS)
    enable_testing()
    foreach(name unit_tests harness)
        add_executable(os_shell_bar_${name} tests/${name}.cpp)
        target_compile_options(os_shell_bar_${name} PRIVATE -Wall -Wextra)
        target_include_directories(os_shell_bar_${name} PRIVATE src)
        target_link_libraries(os_shell_bar_${name} PRIVATE os_shell_bar)
    endforeach()
    add_test(NAME os_shell_bar_unit COMMAND os_shell_bar_unit_tests)
endif()
