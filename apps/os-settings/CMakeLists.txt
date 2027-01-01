cmake_minimum_required(VERSION 3.24)
project(os-settings LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/OsShellSdk.cmake")

# Without a window: configuration, IPC and command line
add_library(os-settings-core STATIC
    src/BluetoothSound.cpp
    src/GlassTint.cpp
    src/InputsConfig.cpp
    src/LumenIdScan.cpp
    src/Options.cpp
    src/SingleInstance.cpp
    src/WindowButtons.cpp
)
target_include_directories(os-settings-core PUBLIC src)
target_compile_options(os-settings-core PRIVATE -Wall -Wextra)
target_link_libraries(os-settings-core PUBLIC OsShell::Services)

# The window says itself that it draws its own title bar
find_package(PkgConfig REQUIRED)
pkg_get_variable(OS_SETTINGS_SCANNER wayland-scanner wayland_scanner)
set(DECORATION_XML "${CMAKE_CURRENT_LIST_DIR}/../../protocols/kde-server-decoration.xml")
set(DECORATION_DIR "${CMAKE_CURRENT_BINARY_DIR}/protocols")
file(MAKE_DIRECTORY "${DECORATION_DIR}")
add_custom_command(
    OUTPUT "${DECORATION_DIR}/kde-server-decoration-client-protocol.h" "${DECORATION_DIR}/kde-server-decoration-protocol.c"
    COMMAND ${OS_SETTINGS_SCANNER} client-header "${DECORATION_XML}" "${DECORATION_DIR}/kde-server-decoration-client-protocol.h"
    COMMAND ${OS_SETTINGS_SCANNER} private-code "${DECORATION_XML}" "${DECORATION_DIR}/kde-server-decoration-protocol.c"
    DEPENDS "${DECORATION_XML}" VERBATIM)

add_executable(os-settings
    "${DECORATION_DIR}/kde-server-decoration-client-protocol.h"
    "${DECORATION_DIR}/kde-server-decoration-protocol.c"
    src/Cards.cpp
    src/Controls.cpp
    src/LineProcess.cpp
    src/Model.cpp
    src/OwnTitleBar.cpp
    src/Pages.cpp
    src/SettingsView.cpp
    src/Sheets.cpp
    src/Style.cpp
    src/main.cpp
)
target_compile_options(os-settings PRIVATE -Wall -Wextra)
target_include_directories(os-settings PRIVATE "${DECORATION_DIR}")
target_link_libraries(os-settings PRIVATE os-settings-core OsShell::UiUiSdk OsShell::Headers)
if(NOT OS_SHELL_USE_PREBUILT_SDK)
    # UiUi's own headers do not answer to these warnings.
    target_include_directories(os-settings SYSTEM PRIVATE
        $<TARGET_PROPERTY:UiUi,INTERFACE_INCLUDE_DIRECTORIES>
        $<TARGET_PROPERTY:IPRCore,INTERFACE_INCLUDE_DIRECTORIES>
        $<TARGET_PROPERTY:UiUiLinuxHost,INTERFACE_INCLUDE_DIRECTORIES>
    )
endif()
target_link_options(os-settings PRIVATE -Wl,--gc-sections)
install(TARGETS os-settings RUNTIME DESTINATION bin)

include(CTest)
if(BUILD_TESTING)
    add_executable(os-settings-tests tests/unit_tests.cpp)
    target_compile_options(os-settings-tests PRIVATE -Wall -Wextra)
    target_link_libraries(os-settings-tests PRIVATE os-settings-core)
    add_test(NAME os-settings-unit COMMAND os-settings-tests)

    add_executable(os-settings-process-tests tests/line_process_tests.cpp src/LineProcess.cpp)
    target_include_directories(os-settings-process-tests PRIVATE src)
    target_compile_options(os-settings-process-tests PRIVATE -Wall -Wextra)
    target_link_libraries(os-settings-process-tests PRIVATE OsShell::UiUiSdk)
    add_test(NAME os-settings-process COMMAND os-settings-process-tests)

    # Its own Hyprland in a sandbox (tests/e2e.sh). Needs a GPU, bubblewrap and grim.
    option(OS_SETTINGS_COMPOSITOR_TESTS "Add the nested compositor test to ctest" OFF)
    if(OS_SETTINGS_COMPOSITOR_TESTS)
        add_test(NAME os-settings-e2e COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e.sh"
            "$<TARGET_FILE:os-settings>" "${CMAKE_CURRENT_BINARY_DIR}/e2e-output")
    endif()
endif()
