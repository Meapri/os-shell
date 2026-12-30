cmake_minimum_required(VERSION 3.25)
project(os_shell_agent VERSION 1.0 LANGUAGES C CXX)

option(OS_SHELL_AGENT_TESTS "Build the tests and the standalone harness" ${PROJECT_IS_TOP_LEVEL})

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/OsShellSdk.cmake")

add_library(os_shell_agent STATIC
    src/agent_hub_panel.cpp
    src/agent_logic.cpp
    src/panel_surface.cpp
    src/quick_agent_panel.cpp
    src/rgba_image.cpp
    src/task_rail.cpp
    src/tool_list.cpp
    src/transcript_view.cpp
    src/widgets.cpp
)
add_library(OsShell::Agent ALIAS os_shell_agent)
target_include_directories(os_shell_agent PUBLIC include PRIVATE src)
target_link_libraries(os_shell_agent PUBLIC OsShell::UiUiSdk OsShell::Services OsShell::Headers)
target_compile_options(os_shell_agent PRIVATE -Wall -Wextra)
set_target_properties(os_shell_agent PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)

if(OS_SHELL_AGENT_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
