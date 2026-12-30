# os-lock: the lock screen of the session.
# libos_lock_ui.a: its view controller and PAM worker, without the lock. os-lock-preview shows it in a plain window.
#
#   cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
#   cmake --install build --prefix ~/.local
cmake_minimum_required(VERSION 3.25)
project(os_lock LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(OS_LOCK_TESTS "Build the unit tests" ${PROJECT_IS_TOP_LEVEL})

# While uiui-linux is being rebuilt its archives are gone for some minutes, and OsShellSdk.cmake would quietly
# compile all of it here instead.
set(uiui_archive "/home/naen/Projects/uiui-linux/.build-linux/libUiUi.a")
if(OS_SHELL_UIUI_BUILD)
    set(uiui_archive "${OS_SHELL_UIUI_BUILD}/libUiUi.a")
endif()
if(NOT TARGET OsShell::UiUiSdk AND NOT EXISTS "${uiui_archive}"
   AND NOT (DEFINED OS_SHELL_USE_PREBUILT_SDK AND NOT OS_SHELL_USE_PREBUILT_SDK))
    message(FATAL_ERROR "${uiui_archive} is missing. Build uiui-linux first, or set OS_SHELL_USE_PREBUILT_SDK=OFF.")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/OsShellSdk.cmake")
# The wallpaper's painter and the panels' view helpers
if(NOT TARGET os_shell_core)
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../src/core" "${CMAKE_CURRENT_BINARY_DIR}/core" EXCLUDE_FROM_ALL)
endif()
find_package(PkgConfig REQUIRED)
pkg_check_modules(OS_LOCK_PKGS REQUIRED IMPORTED_TARGET pam cairo-ft fontconfig xkbcommon)

add_library(os_lock_ui STATIC
    src/clock_view.cpp
    src/face_id_painter.cpp
    src/glass_writing.cpp
    src/greetd_auth.cpp
    src/ime_watch.cpp
    src/ink.cpp
    src/lock_screen_controller.cpp
    src/lumen_id_client.cpp
    src/lumen_id_pill.cpp
    src/media_card.cpp
    src/minute_clock.cpp
    src/pam_auth.cpp
    src/password_field.cpp
    src/password_input.cpp
    src/person_view.cpp
    src/power_bar.cpp
    src/secret.cpp
    src/silk_wallpaper_view.cpp
    src/stats_console.cpp
    src/status_pills.cpp
    src/view_helpers.cpp
)
add_library(OsShell::LockUi ALIAS os_lock_ui)
target_include_directories(os_lock_ui PUBLIC src)
# GlassGroupView, which melts many shapes into one piece of glass, has no public header
target_include_directories(os_lock_ui SYSTEM PRIVATE "${OS_SHELL_UIUI_SRC}")
target_compile_options(os_lock_ui PRIVATE -Wall -Wextra)
target_link_libraries(os_lock_ui PUBLIC os_shell_core OsShell::UiUiSdk OsShell::Services OsShell::Headers PkgConfig::OS_LOCK_PKGS)

add_executable(os-lock src/main.cpp)
target_compile_options(os-lock PRIVATE -Wall -Wextra)
target_link_libraries(os-lock PRIVATE os_lock_ui)
target_link_options(os-lock PRIVATE -Wl,--gc-sections)
install(TARGETS os-lock RUNTIME DESTINATION bin)

# Locks before the machine sleeps; systemd/os-lock-sleep.service runs it
pkg_check_modules(OS_LOCK_SYSTEMD REQUIRED IMPORTED_TARGET libsystemd)
add_executable(os-lock-sleep src/sleep_main.cpp)
target_compile_options(os-lock-sleep PRIVATE -Wall -Wextra)
target_link_libraries(os-lock-sleep PRIVATE PkgConfig::OS_LOCK_SYSTEMD)
install(TARGETS os-lock-sleep RUNTIME DESTINATION bin)

add_executable(os-lock-preview src/preview_main.cpp)
target_compile_options(os-lock-preview PRIVATE -Wall -Wextra)
target_link_libraries(os-lock-preview PRIVATE os_lock_ui)
target_link_options(os-lock-preview PRIVATE -Wl,--gc-sections)

if(OS_LOCK_TESTS)
    enable_testing()
    add_executable(os-lock-tests tests/unit_tests.cpp)
    target_compile_options(os-lock-tests PRIVATE -Wall -Wextra)
    target_link_libraries(os-lock-tests PRIVATE os_lock_ui)
    add_test(NAME os-lock-unit COMMAND os-lock-tests)

    # A private Hyprland in a sandbox. Needs a GPU, bubblewrap and grim.
    option(OS_LOCK_COMPOSITOR_TESTS "Add the nested compositor test to ctest" OFF)
    if(OS_LOCK_COMPOSITOR_TESTS)
        add_test(NAME os-lock-e2e COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e.sh"
            "$<TARGET_FILE:os-lock-preview>" "${CMAKE_CURRENT_BINARY_DIR}/e2e-output")
        add_test(NAME os-lock-session COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/lock-session.sh"
            "$<TARGET_FILE:os-lock>" "${CMAKE_CURRENT_BINARY_DIR}/session-output")
    endif()
endif()
