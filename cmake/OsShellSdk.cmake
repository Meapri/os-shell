# Frozen SDK import helper for os-shell and os-settings.
# Default: links prebuilt Release static archives for 2-second incremental builds across parallel tracks.
# Set -DOS_SHELL_USE_PREBUILT_SDK=OFF for a full clean-room from-source build.

option(OS_SHELL_USE_PREBUILT_SDK "Link prebuilt uiui-linux and os_services static archives" ON)
set(OS_SHELL_UIUI_SRC "/home/naen/Projects/uiui-linux" CACHE PATH "Path to uiui-linux source tree")
set(OS_SHELL_UIUI_BUILD "${OS_SHELL_UIUI_SRC}/.build-linux" CACHE PATH "Path to prebuilt uiui-linux build tree")
set(OS_SHELL_ROOT "/home/naen/Projects/os-shell" CACHE PATH "Path to os-shell repository root")
set(OS_SHELL_SERVICES_BUILD "${OS_SHELL_ROOT}/services/build" CACHE PATH "Path to prebuilt os_services build tree")

if(NOT TARGET OsShell::UiUiSdk)
    if(OS_SHELL_USE_PREBUILT_SDK AND EXISTS "${OS_SHELL_UIUI_BUILD}/libUiUi.a")
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(OS_UIUI_PKGS REQUIRED IMPORTED_TARGET
            "wayland-client>=1.22" xkbcommon
            "librsvg-2.0>=2.52" cairo fontconfig harfbuzz freetype2 icu-uc libturbojpeg vulkan
        )
        add_library(OsShell_UiUiSdk INTERFACE)
        add_library(OsShell::UiUiSdk ALIAS OsShell_UiUiSdk)
        target_compile_features(OsShell_UiUiSdk INTERFACE cxx_std_20)
        target_compile_definitions(OsShell_UiUiSdk INTERFACE VK_USE_PLATFORM_WAYLAND_KHR=1)
        target_include_directories(OsShell_UiUiSdk SYSTEM INTERFACE
            "${OS_SHELL_UIUI_SRC}/Platform/Linux/include"
            "${OS_SHELL_UIUI_SRC}/include"
            "${OS_SHELL_UIUI_SRC}/Typeset/include"
            "${OS_SHELL_UIUI_SRC}/External/IPR/Source/Platform"
            "${OS_SHELL_UIUI_SRC}/External/IPR/Source/Core"
            "${OS_SHELL_UIUI_SRC}/External/IPR/Source/Clipper2/include"
            "${OS_SHELL_UIUI_BUILD}/_deps/iprvulkanheaders-src/include"
        )
        target_link_libraries(OsShell_UiUiSdk INTERFACE
            "${OS_SHELL_UIUI_BUILD}/Platform/Linux/libUiUiLinuxHost.a"
            "${OS_SHELL_UIUI_BUILD}/libUiUi.a"
            "${OS_SHELL_UIUI_BUILD}/Typeset/libTypeset.a"
            "${OS_SHELL_UIUI_BUILD}/Platform/Linux/libUiUiWayland.a"
            "${OS_SHELL_UIUI_BUILD}/IPR/Source/Platform/Vulkan/libIPRVulkan.a"
            "${OS_SHELL_UIUI_BUILD}/IPR/libIPRCore.a"
            "${OS_SHELL_UIUI_BUILD}/IPR/libIPRClipper2.a"
            "${OS_SHELL_UIUI_BUILD}/IPR/Source/Platform/Vulkan/libIPRVulkanResources.a"
            PkgConfig::OS_UIUI_PKGS
            m
        )
    else()
        if(NOT TARGET UiUi)
            add_subdirectory("${OS_SHELL_UIUI_SRC}" "${CMAKE_BINARY_DIR}/_uiui" EXCLUDE_FROM_ALL)
        endif()
        add_library(OsShell_UiUiSdk INTERFACE)
        add_library(OsShell::UiUiSdk ALIAS OsShell_UiUiSdk)
        target_compile_features(OsShell_UiUiSdk INTERFACE cxx_std_20)
        target_link_libraries(OsShell_UiUiSdk INTERFACE UiUi::UiUi UiUi::LinuxHost IPRCore IPRVulkan)
    endif()
endif()

if(NOT TARGET OsShell::Services)
    if(OS_SHELL_USE_PREBUILT_SDK AND EXISTS "${OS_SHELL_SERVICES_BUILD}/libos_services.a")
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(OS_SVC_PKGS REQUIRED IMPORTED_TARGET
            "libsystemd>=250" "wayland-client>=1.22" cairo "librsvg-2.0>=2.52"
        )
        add_library(OsShell_Services INTERFACE)
        add_library(OsShell::Services ALIAS OsShell_Services)
        target_compile_features(OsShell_Services INTERFACE cxx_std_20)
        target_include_directories(OsShell_Services SYSTEM INTERFACE
            "${OS_SHELL_ROOT}/services/include"
        )
        target_link_libraries(OsShell_Services INTERFACE
            "${OS_SHELL_SERVICES_BUILD}/libos_services.a"
            PkgConfig::OS_SVC_PKGS
        )
    else()
        if(NOT TARGET os_services)
            add_subdirectory("${OS_SHELL_ROOT}/services" "${CMAKE_BINARY_DIR}/_services" EXCLUDE_FROM_ALL)
        endif()
        add_library(OsShell_Services INTERFACE)
        add_library(OsShell::Services ALIAS OsShell_Services)
        target_link_libraries(OsShell_Services INTERFACE os_services::os_services)
    endif()
endif()

if(NOT TARGET OsShell::Headers)
    add_library(OsShell_Headers INTERFACE)
    add_library(OsShell::Headers ALIAS OsShell_Headers)
    target_compile_features(OsShell_Headers INTERFACE cxx_std_20)
    target_include_directories(OsShell_Headers INTERFACE "${OS_SHELL_ROOT}/include")
endif()
