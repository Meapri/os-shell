# os_shell_menus: Start menu, Spotlight launcher, control center, toasts and session menu.
#   cmake -S src/menus -B src/menus/build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build src/menus/build
cmake_minimum_required(VERSION 3.25)
project(os_shell_menus LANGUAGES C CXX)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/OsShellSdk.cmake")

add_library(os_shell_menus STATIC
    src/audio_outputs.cpp
    src/calculator.cpp
    src/control_center_panel.cpp
    src/glass_controls.cpp
    src/kit.cpp
    src/launcher_panel.cpp
    src/model.cpp
    src/notifications_panel.cpp
    src/panel_surface.cpp
    src/session_menu_panel.cpp
    src/start_menu_panel.cpp
)
add_library(OsShell::Menus ALIAS os_shell_menus)
target_compile_features(os_shell_menus PUBLIC cxx_std_20)
target_compile_options(os_shell_menus PRIVATE -Wall -Wextra)
# Of the bar only its measures, which are constants in a header
target_include_directories(os_shell_menus PUBLIC include PRIVATE src ../bar/include)
target_link_libraries(os_shell_menus PUBLIC OsShell::Headers OsShell::UiUiSdk OsShell::Services)
set_target_properties(os_shell_menus PROPERTIES CXX_EXTENSIONS OFF)

option(OS_SHELL_MENUS_TESTS "Build the tests and the sandboxed demo of the menus" ${PROJECT_IS_TOP_LEVEL})
if(OS_SHELL_MENUS_TESTS)
    enable_testing()
    add_executable(os-shell-menus-tests tests/unit_tests.cpp)
    add_executable(os-shell-menus-demo tests/demo.cpp)
    foreach(target os-shell-menus-tests os-shell-menus-demo)
        target_compile_options(${target} PRIVATE -Wall -Wextra)
        target_include_directories(${target} PRIVATE src ../bar/include)
        target_link_libraries(${target} PRIVATE os_shell_menus)
        set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    endforeach()
    add_test(NAME os-shell-menus-tests COMMAND os-shell-menus-tests)
endif()
