# One ctest entry per TEST(), each in its own process, so `ctest -j` runs them side by side.
function(os_services_test name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE os_services)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    target_compile_definitions(${name} PRIVATE OS_SERVICES_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${name}.cpp)
    file(STRINGS ${name}.cpp cases REGEX "^TEST\\(")
    foreach(case IN LISTS cases)
        string(REGEX REPLACE "^TEST\\((.*)\\).*" "\\1" case "${case}")
        add_test(NAME ${name}.${case} COMMAND ${ARGN} $<TARGET_FILE:${name}> ${case})
        set_tests_properties(${name}.${case} PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    endforeach()
endfunction()

os_services_test(unit_tests)
os_services_test(bus_tests dbus-run-session --config-file=${CMAKE_CURRENT_SOURCE_DIR}/bus.conf --)
os_services_test(agent_tests)
os_services_test(live_smoke)

# ToplevelService, ScreencopyService and HyprlandService actions need a compositor to play with
pkg_get_variable(WAYLAND_PROTOCOLS wayland-protocols pkgdatadir)
pkg_get_variable(WAYLAND_SCANNER wayland-scanner wayland_scanner)
set(XDG_SHELL ${WAYLAND_PROTOCOLS}/stable/xdg-shell/xdg-shell.xml)

# ScreencopyService against a compositor of our own, for what a real one does only at a bad moment
pkg_check_modules(WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server)
os_services_test(screencopy_tests)
target_link_libraries(screencopy_tests PRIVATE PkgConfig::WAYLAND_SERVER)
target_include_directories(screencopy_tests PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
foreach(xml ${SHELL_PROTOCOLS}/wlr-screencopy-unstable-v1.xml
        ${WAYLAND_PROTOCOLS}/staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml
        ${WAYLAND_PROTOCOLS}/staging/ext-image-capture-source/ext-image-capture-source-v1.xml
        ${WAYLAND_PROTOCOLS}/staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml)
    get_filename_component(name ${xml} NAME_WE)
    add_custom_command(OUTPUT ${name}-server-protocol.h
        COMMAND ${WAYLAND_SCANNER} server-header ${xml} ${name}-server-protocol.h
        DEPENDS ${xml} VERBATIM)
    target_sources(screencopy_tests PRIVATE ${name}-server-protocol.h)
endforeach()

add_custom_command(OUTPUT xdg-shell-client-protocol.h xdg-shell-protocol.c
    COMMAND ${WAYLAND_SCANNER} client-header ${XDG_SHELL} xdg-shell-client-protocol.h
    COMMAND ${WAYLAND_SCANNER} private-code ${XDG_SHELL} xdg-shell-protocol.c
    DEPENDS ${XDG_SHELL} VERBATIM)
add_executable(test_window test_window.cpp xdg-shell-client-protocol.h xdg-shell-protocol.c)
target_include_directories(test_window PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(test_window PRIVATE wayland-client)

os_services_test(nested_tests dbus-run-session --config-file=${CMAKE_CURRENT_SOURCE_DIR}/bus.conf --
    ${CMAKE_CURRENT_SOURCE_DIR}/nested.sh)
target_compile_definitions(nested_tests PRIVATE OS_SERVICES_TEST_WINDOW="$<TARGET_FILE:test_window>")
add_dependencies(nested_tests test_window)
get_property(all DIRECTORY PROPERTY TESTS)
list(FILTER all INCLUDE REGEX "^nested_tests")
set_tests_properties(${all} PROPERTIES RESOURCE_LOCK compositor) # one at a time
