# Panel views on glass that follows its backdrop, against the compositor of uiui-linux's own tests.
set(support "${OS_SHELL_UIUI_SRC}/Platform/Linux/tests/support")
set(protocols "${OS_SHELL_UIUI_SRC}/Platform/Linux/protocols")
find_program(WAYLAND_SCANNER wayland-scanner)
pkg_check_modules(OS_WAYLAND_SERVER IMPORTED_TARGET wayland-server)
if(NOT WAYLAND_SCANNER OR NOT OS_WAYLAND_SERVER_FOUND OR NOT EXISTS "${support}/GlassCompositor.h")
    message(STATUS "adaptive_tests is left out: it needs wayland-server and the sources of uiui-linux")
    return()
endif()
foreach(xml lumen-glass-v1 wlr-layer-shell-unstable-v1)
    set(header "${CMAKE_CURRENT_BINARY_DIR}/${xml}-server-protocol.h")
    add_custom_command(OUTPUT "${header}"
        COMMAND "${WAYLAND_SCANNER}" server-header "${protocols}/${xml}.xml" "${header}"
        DEPENDS "${protocols}/${xml}.xml" VERBATIM)
    list(APPEND headers "${header}")
endforeach()
add_executable(adaptive_tests adaptive_tests.cpp ${headers})
target_compile_options(adaptive_tests PRIVATE -Wall -Wextra)
target_include_directories(adaptive_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_include_directories(adaptive_tests SYSTEM PRIVATE "${support}" "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(adaptive_tests PRIVATE
    os_shell_core OsShell::Bar OsShell::Menus OsShell::Agent
    OsShell::UiUiSdk OsShell::Services OsShell::Headers PkgConfig::OS_WAYLAND_SERVER
)
add_test(NAME adaptive_tests COMMAND adaptive_tests)
