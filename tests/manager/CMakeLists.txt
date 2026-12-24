# The rules of the manager, in C, against those of the service, in C++.
add_executable(nukleus-manager-rules-test RulesTest.cpp)
target_link_libraries(nukleus-manager-rules-test PRIVATE nukleus-manager-core nukleus-protocol nukleus-service nukleus-warnings)
target_include_directories(nukleus-manager-rules-test PRIVATE ../unit)
target_compile_definitions(nukleus-manager-rules-test PRIVATE NUKLEUS_PROTOCOL_RECORDS="${PROJECT_SOURCE_DIR}/tests/protocol")
add_test(NAME nukleus-manager-rules-test COMMAND nukleus-manager-rules-test)

# The window itself, on a virtual display, with a real nukleusd. It has no session bus: neither the user's keyring nor
# their desktop settings can be reached.
find_program(XVFB_RUN xvfb-run)
if(NOT XVFB_RUN)
    message(WARNING "xvfb-run was not found: the window of the manager is not tested")
    return()
endif()
add_executable(nukleus-manager-window-test WindowTest.cpp memory-keys.c memory-keys.h)
target_link_libraries(nukleus-manager-window-test PRIVATE nukleus-manager-core nukleus-test-support nukleus-warnings)
target_include_directories(nukleus-manager-window-test PRIVATE ../unit)
foreach(part RANGE 0 3)
    # Tests that start together would otherwise look for a free display at the same number.
    math(EXPR display "90 + ${part} * 10")
    add_test(NAME nukleus-manager-window-test-${part}
        COMMAND ${XVFB_RUN} -a -n ${display} -s "-screen 0 1280x1024x24" $<TARGET_FILE:nukleus-manager-window-test> ${part} 4)
    set_tests_properties(nukleus-manager-window-test-${part} PROPERTIES ENVIRONMENT
        "DBUS_SESSION_BUS_ADDRESS=disabled:;GDK_BACKEND=x11;GSK_RENDERER=cairo;GTK_A11Y=none;GSETTINGS_BACKEND=memory;ADW_DISABLE_PORTAL=1;LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/leaks.supp")
endforeach()
