cmake_minimum_required(VERSION 3.25)
project(os_services VERSION 1.0 LANGUAGES C CXX)

option(OS_SERVICES_TESTS "Build the tests" ${PROJECT_IS_TOP_LEVEL})
option(OS_SERVICES_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SYSTEMD REQUIRED IMPORTED_TARGET libsystemd>=250)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client>=1.22)
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)
pkg_check_modules(RSVG REQUIRED IMPORTED_TARGET librsvg-2.0>=2.52)
pkg_get_variable(WAYLAND_PROTOCOLS wayland-protocols pkgdatadir)
pkg_get_variable(WAYLAND_SCANNER wayland-scanner wayland_scanner)

if(OS_SERVICES_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    add_link_options(-fsanitize=address,undefined)
endif()

# ---- Wayland protocols ----

set(PROTOCOL_DIR ${CMAKE_CURRENT_BINARY_DIR}/protocols)
file(MAKE_DIRECTORY ${PROTOCOL_DIR})
function(wayland_protocol out xml)
    get_filename_component(name ${xml} NAME_WE)
    set(header ${PROTOCOL_DIR}/${name}-client-protocol.h)
    set(code ${PROTOCOL_DIR}/${name}-protocol.c)
    add_custom_command(OUTPUT ${header} ${code}
        COMMAND ${WAYLAND_SCANNER} client-header ${xml} ${header}
        COMMAND ${WAYLAND_SCANNER} private-code ${xml} ${code}
        DEPENDS ${xml} VERBATIM)
    set(${out} ${${out}} ${header} ${code} PARENT_SCOPE)
endfunction()

set(PROTOCOLS)
set(SHELL_PROTOCOLS ${CMAKE_CURRENT_SOURCE_DIR}/../protocols)
wayland_protocol(PROTOCOLS ${SHELL_PROTOCOLS}/wlr-foreign-toplevel-management-unstable-v1.xml)
wayland_protocol(PROTOCOLS ${SHELL_PROTOCOLS}/wlr-screencopy-unstable-v1.xml)
wayland_protocol(PROTOCOLS ${CMAKE_CURRENT_SOURCE_DIR}/protocols/hyprland-toplevel-mapping-v1.xml)
wayland_protocol(PROTOCOLS ${CMAKE_CURRENT_SOURCE_DIR}/protocols/hyprland-workspace-image-capture-source-v1.xml)
foreach(name ext-foreign-toplevel-list ext-image-capture-source ext-image-copy-capture ext-workspace)
    wayland_protocol(PROTOCOLS ${WAYLAND_PROTOCOLS}/staging/${name}/${name}-v1.xml)
endforeach()

# ---- Library ----

add_library(os_services STATIC
    src/agent_service.cpp
    src/bus.cpp
    src/desktop_apps_service.cpp
    src/event_loop.cpp
    src/hangul.cpp
    src/hyprland_service.cpp
    src/icon_resolver.cpp
    src/json.cpp
    src/mpris_service.cpp
    src/notification_service.cpp
    src/paths.cpp
    src/prefs.cpp
    src/process.cpp
    src/reactor.cpp
    src/screencopy_service.cpp
    src/sni_tray_service.cpp
    src/system_control_service.cpp
    src/toplevel_service.cpp
    src/unix_socket.cpp
    src/wayland_connection.cpp
    ${PROTOCOLS})
target_compile_features(os_services PUBLIC cxx_std_20)
add_library(os_services::os_services ALIAS os_services)
target_include_directories(os_services PUBLIC include PRIVATE ${PROTOCOL_DIR})
target_link_libraries(os_services PUBLIC PkgConfig::SYSTEMD PkgConfig::WAYLAND PRIVATE PkgConfig::CAIRO PkgConfig::RSVG)
target_compile_options(os_services PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-missing-field-initializers>)
set_target_properties(os_services PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(OS_SERVICES_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
