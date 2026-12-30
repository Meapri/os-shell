add_executable(core_unit_tests unit_tests.cpp)
target_compile_options(core_unit_tests PRIVATE -Wall -Wextra)
target_link_libraries(core_unit_tests PRIVATE os_shell_core)
target_include_directories(core_unit_tests PRIVATE "${OS_SHELL_ROOT}/services/tests") # check.hpp
target_compile_definitions(core_unit_tests PRIVATE OS_SHELL_CTL="$<TARGET_FILE:os-shell-ctl>")
add_dependencies(core_unit_tests os-shell-ctl)
add_test(NAME core_unit_tests COMMAND core_unit_tests)

# The panels with real services, for e2e/run.sh. Needs a compositor.
add_executable(core_harness harness.cpp)
target_compile_options(core_harness PRIVATE -Wall -Wextra)
target_link_libraries(core_harness PRIVATE os_shell_core)
