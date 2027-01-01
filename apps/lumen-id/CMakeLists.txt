# lumen-id: Native IR facial recognition engine, socket-activated daemon, CLI, and PAM module.
#
#   cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
cmake_minimum_required(VERSION 3.25)
project(lumen_id LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(LUMEN_ID_TESTS "Build lumen-id unit tests" ${PROJECT_IS_TOP_LEVEL})

find_package(PkgConfig REQUIRED)
pkg_check_modules(ONNXRUNTIME REQUIRED IMPORTED_TARGET libonnxruntime)
pkg_check_modules(PAM REQUIRED IMPORTED_TARGET pam)

add_library(lumen_id_protocol STATIC
    src/protocol.cpp
)
set_target_properties(lumen_id_protocol PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(lumen_id_protocol PUBLIC src)
target_compile_options(lumen_id_protocol PRIVATE -Wall -Wextra)

add_library(lumen_id_core STATIC
    src/ir_camera.cpp
    src/face_engine.cpp
    src/face_scan.cpp
    src/store.cpp
)
set_target_properties(lumen_id_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(lumen_id_core PUBLIC src)
target_compile_options(lumen_id_core PRIVATE -Wall -Wextra)
target_link_libraries(lumen_id_core PUBLIC lumen_id_protocol PkgConfig::ONNXRUNTIME)

add_executable(lumen-idd src/daemon_main.cpp)
target_compile_options(lumen-idd PRIVATE -Wall -Wextra)
target_link_libraries(lumen-idd PRIVATE lumen_id_core pthread)
target_link_options(lumen-idd PRIVATE -Wl,--gc-sections)

add_executable(lumen-id src/cli_main.cpp)
target_compile_options(lumen-id PRIVATE -Wall -Wextra)
target_link_libraries(lumen-id PRIVATE lumen_id_protocol)
target_link_options(lumen-id PRIVATE -Wl,--gc-sections)

add_library(pam_lumen_id MODULE src/pam_lumen_id.cpp)
set_target_properties(pam_lumen_id PROPERTIES PREFIX "" OUTPUT_NAME "pam_lumen_id")
target_compile_options(pam_lumen_id PRIVATE -Wall -Wextra -fvisibility=hidden)
target_link_libraries(pam_lumen_id PRIVATE lumen_id_protocol PkgConfig::PAM)
target_link_options(pam_lumen_id PRIVATE -Wl,--gc-sections)

if(LUMEN_ID_TESTS)
    enable_testing()
    add_executable(lumen-id-tests tests/unit_tests.cpp)
    target_compile_options(lumen-id-tests PRIVATE -Wall -Wextra)
    target_link_libraries(lumen-id-tests PRIVATE lumen_id_core PkgConfig::PAM pthread)
    # Both are tested from the outside
    add_dependencies(lumen-id-tests lumen-idd pam_lumen_id)
    target_compile_definitions(lumen-id-tests PRIVATE
        LUMEN_IDD_PATH="$<TARGET_FILE:lumen-idd>" PAM_LUMEN_ID_PATH="$<TARGET_FILE:pam_lumen_id>")
    add_test(NAME lumen-id-unit COMMAND lumen-id-tests)
endif()
