# unit_tests need no compositor. compositor_tests run the panels in a private headless Hyprland with the
# installed glass plugin, input method and agent daemon (e2e/sandbox.sh); nothing reaches the live session.
add_executable(os-shell-agent-unit-tests unit_tests.cpp)
target_include_directories(os-shell-agent-unit-tests PRIVATE ../src)
target_compile_definitions(os-shell-agent-unit-tests PRIVATE
    TEST_ENGINE="${CMAKE_CURRENT_SOURCE_DIR}/e2e/fake_claude.sh")

add_executable(os-shell-agent-harness harness.cpp)

foreach(target os-shell-agent-unit-tests os-shell-agent-harness)
    target_compile_options(${target} PRIVATE -Wall -Wextra)
    target_link_libraries(${target} PRIVATE os_shell_agent)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
endforeach()

file(STRINGS unit_tests.cpp cases REGEX "^TEST\\(")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS unit_tests.cpp)
foreach(case IN LISTS cases)
    string(REGEX REPLACE "^TEST\\((.*)\\).*" "\\1" case "${case}")
    add_test(NAME agent.${case} COMMAND os-shell-agent-unit-tests ${case})
    set_tests_properties(agent.${case} PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
endforeach()

option(OS_SHELL_AGENT_COMPOSITOR_TESTS "Add the nested compositor scenes to ctest" OFF)
if(OS_SHELL_AGENT_COMPOSITOR_TESTS)
    foreach(scene quick hub idle settled glass look contrast-quick contrast-hub)
        add_test(NAME agent.compositor.${scene} COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/e2e/sandbox.sh"
            $<TARGET_FILE_DIR:os-shell-agent-harness> "${CMAKE_CURRENT_BINARY_DIR}/e2e-output/${scene}" ${scene}.sh)
        set_tests_properties(agent.compositor.${scene} PROPERTIES RESOURCE_LOCK compositor TIMEOUT 180)
    endforeach()
endif()
