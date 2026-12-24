if(NOT BUILD_TESTING)
    return()
endif()

# Stand-ins for the engines, so that no test ever runs one installed on the host.
add_executable(nukleus-fake-tool fakes/FakeTool.cpp)
target_link_libraries(nukleus-fake-tool PRIVATE nukleus-service nukleus-warnings)
add_executable(nukleus-fake-llama-server fakes/FakeLlamaServer.cpp)
target_link_libraries(nukleus-fake-llama-server PRIVATE nukleus-service nukleus-warnings)
add_executable(nukleus-fake-lora-trainer fakes/FakeLoraTrainer.cpp)
target_link_libraries(nukleus-fake-lora-trainer PRIVATE nukleus-warnings)

# What drives a nukleusd executable in a directory of its own.
add_library(nukleus-test-support STATIC support/TestDaemon.cpp support/TestDaemon.h)
target_include_directories(nukleus-test-support PUBLIC support)
target_link_libraries(nukleus-test-support PUBLIC nukleus-service PRIVATE nukleus-warnings)
target_compile_definitions(nukleus-test-support PRIVATE
    NUKLEUSD_EXECUTABLE="$<TARGET_FILE:nukleusd>"
    NUKLEUS_FAKE_TOOL="$<TARGET_FILE:nukleus-fake-tool>"
    NUKLEUS_FAKE_LLAMA_SERVER="$<TARGET_FILE:nukleus-fake-llama-server>"
    NUKLEUS_FAKE_LORA_TRAINER="$<TARGET_FILE:nukleus-fake-lora-trainer>")
add_dependencies(nukleus-test-support nukleusd nukleus-fake-tool nukleus-fake-llama-server nukleus-fake-lora-trainer)

# Plays every scenario and compares what a client observes with the transcripts of version 0.6.0 in protocol/.
add_executable(nukleus-behavior-test
    behavior/AnimationScenarios.cpp
    behavior/BehaviorTest.cpp
    behavior/ChatScenarios.cpp
    behavior/ImageScenarios.cpp
    behavior/ModelScenarios.cpp
    behavior/Scene.cpp
    behavior/Scene.h
    behavior/ServiceScenarios.cpp
    behavior/TrainingScenarios.cpp
)
target_link_libraries(nukleus-behavior-test PRIVATE nukleus-test-support nukleus-warnings)
target_compile_definitions(nukleus-behavior-test PRIVATE NUKLEUS_PROTOCOL_RECORDS="${CMAKE_CURRENT_SOURCE_DIR}/protocol")
add_test(NAME nukleus-behavior-test COMMAND nukleus-behavior-test)

add_executable(nukleus-service-test unit/Check.h unit/ServiceTest.cpp)
target_link_libraries(nukleus-service-test PRIVATE nukleus-daemon-core nukleus-warnings)
add_test(NAME nukleus-service-test COMMAND nukleus-service-test)

add_executable(nukleus-cli-test unit/Check.h unit/ModelCommandsTest.cpp)
target_link_libraries(nukleus-cli-test PRIVATE nukleus-cli nukleus-test-support nukleus-warnings)
add_test(NAME nukleus-cli-test COMMAND nukleus-cli-test)

find_package(PNG 1.6 REQUIRED)
add_executable(nukleus-web-test unit/Check.h unit/WebServiceTest.cpp)
target_link_libraries(nukleus-web-test PRIVATE nukleus-web-core nukleus-test-support nukleus-warnings PNG::PNG)
add_test(NAME nukleus-web-test COMMAND nukleus-web-test)

if(NUKLEUS_BUILD_MANAGER)
    add_subdirectory(manager)
endif()

# Linux ties the tools to the daemon through the kernel; the job object is Windows' own.
if(WIN32)
    add_executable(nukleus-job-holder fakes/JobHolder.cpp)
    target_link_libraries(nukleus-job-holder PRIVATE nukleus-daemon-core nukleus-warnings)
    add_executable(nukleus-job-object-test unit/JobObjectTest.cpp)
    target_link_libraries(nukleus-job-object-test PRIVATE nukleus-test-support nukleus-warnings)
    target_compile_definitions(nukleus-job-object-test PRIVATE NUKLEUS_JOB_HOLDER="$<TARGET_FILE:nukleus-job-holder>")
    add_dependencies(nukleus-job-object-test nukleus-job-holder)
    add_test(NAME nukleus-job-object-test COMMAND nukleus-job-object-test)
endif()
