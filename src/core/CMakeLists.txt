# libos_shell_core.a: control socket, shared UI helpers and the light overlay panels of os-shell, and the
# os-shell-ctl command. Builds alone, with its tests, or as part of the shell.
cmake_minimum_required(VERSION 3.25)
project(os_shell_core VERSION 1.0 LANGUAGES C CXX)

option(OS_SHELL_CORE_TESTS "Build the tests" ${PROJECT_IS_TOP_LEVEL})

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/OsShellSdk.cmake")

add_library(os_shell_core STATIC
    src/cover_image.cpp
    src/edge_bubbles_panel.cpp
    src/ipc_server.cpp
    src/osd_panel.cpp
    src/shell_commands.cpp
    src/snap_preview_panel.cpp
    src/ui_helpers.cpp
    src/wallpaper_panel.cpp
    src/window_corner_controls.cpp
)
add_library(OsShell::Core ALIAS os_shell_core)
target_include_directories(os_shell_core PUBLIC include)
target_compile_features(os_shell_core PUBLIC cxx_std_20)
target_compile_options(os_shell_core PRIVATE -Wall -Wextra)
target_link_libraries(os_shell_core PUBLIC OsShell::UiUiSdk OsShell::Services OsShell::Headers)

# Hyprland starts it for every key press. Static and without the SDK, it runs in a fraction of a millisecond.
add_executable(os-shell-ctl cli/os_shell_ctl.cpp)
target_include_directories(os-shell-ctl PRIVATE include)
target_compile_options(os-shell-ctl PRIVATE -Wall -Wextra -ffunction-sections -fdata-sections)
target_link_options(os-shell-ctl PRIVATE -static -s -Wl,--gc-sections)
install(TARGETS os-shell-ctl RUNTIME DESTINATION bin)

if(OS_SHELL_CORE_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
