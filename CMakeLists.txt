# os-shell: the desktop shell as one process, and os-shell-ctl, which sends it commands.
#
#   cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
#   cmake --install build --prefix ~/.local
#
# tests/e2e/run-integrated.sh runs the installed binary in a private compositor.
cmake_minimum_required(VERSION 3.25)
project(os_shell VERSION 1.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(OS_SHELL_TESTS "Build the unit tests of the shell and its panels" ON)
option(OS_SHELL_BUILD_SETTINGS "Build and install the settings app too" OFF)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/OsShellSdk.cmake")
if(NOT OS_SHELL_USE_PREBUILT_SDK)
    # The SDK's own headers do not answer to our warnings
    foreach(target UiUi UiUiLinuxHost UiUiWayland Typeset IPRCore IPRVulkan IPRClipper2 os_services)
        if(TARGET ${target})
            set_target_properties(${target} PROPERTIES SYSTEM ON)
        endif()
    endforeach()
endif()

foreach(library CORE BAR MENUS AGENT)
    set(OS_SHELL_${library}_TESTS ${OS_SHELL_TESTS} CACHE BOOL "" FORCE)
endforeach()
if(OS_SHELL_TESTS)
    enable_testing()
endif()

add_subdirectory(src/core)
add_subdirectory(src/bar)
add_subdirectory(src/menus)
add_subdirectory(src/agent)
if(OS_SHELL_BUILD_SETTINGS)
    set(BUILD_TESTING ${OS_SHELL_TESTS} CACHE BOOL "" FORCE)
    add_subdirectory(apps/os-settings)
endif()

add_executable(os-shell src/main.cpp src/daemon/click_catcher.cpp src/daemon/shell.cpp)
target_compile_options(os-shell PRIVATE -Wall -Wextra)
target_include_directories(os-shell PRIVATE src)
target_link_libraries(os-shell PRIVATE
    os_shell_core OsShell::Bar OsShell::Menus OsShell::Agent
    OsShell::UiUiSdk OsShell::Services OsShell::Headers
)
target_link_options(os-shell PRIVATE -Wl,--gc-sections)
install(TARGETS os-shell RUNTIME DESTINATION bin)

if(OS_SHELL_TESTS)
    add_subdirectory(tests/unit)
endif()
