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

# The installers, run on directories of their own with fake tools: nothing on the host changes.
if(UNIX)
    add_test(NAME nukleus-storage-migration-test
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/NukleusStorageMigrationTest.sh ${PROJECT_SOURCE_DIR})
    add_test(NAME nukleus-cmake-install-test
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/NukleusCMakeInstallTest.sh ${PROJECT_BINARY_DIR})
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME nukleus-updater-test
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/NukleusUpdaterTest.sh ${PROJECT_SOURCE_DIR})
    add_test(NAME nukleus-get-test
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/NukleusGetTest.sh ${PROJECT_SOURCE_DIR}/scripts/get-nukleus.sh)
    if(NUKLEUS_BUILD_MANAGER)
        add_test(NAME nukleus-installer-test
            COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/NukleusInstallerTest.sh
                    ${PROJECT_SOURCE_DIR} $<TARGET_FILE:nukleusd> $<TARGET_FILE:nukleus-manager> $<TARGET_FILE:nukleus-web>)
    endif()
endif()
# The Windows installer and uninstaller, run with -DryRun against a fake build directory.
if(WIN32)
    find_program(NUKLEUS_POWERSHELL NAMES pwsh powershell)
    if(NUKLEUS_POWERSHELL)
        add_test(NAME nukleus-windows-installer-test
            COMMAND ${NUKLEUS_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
                    -File ${CMAKE_CURRENT_SOURCE_DIR}/NukleusWindowsInstallerTest.ps1 ${PROJECT_SOURCE_DIR})
    else()
        message(STATUS "PowerShell not found: nukleus-windows-installer-test is not registered")
    endif()
endif()

# The frozen Qt SDK, against a fake service of its own.
if(NUKLEUS_BUILD_QT_SDK)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Network Test WebSockets)
    add_executable(nukleus-sdk-test ServiceSdkTest.cpp)
    set_target_properties(nukleus-sdk-test PROPERTIES AUTOMOC ON)
    target_link_libraries(nukleus-sdk-test PRIVATE Nukleus::SDK Qt6::Network Qt6::Test Qt6::WebSockets)
    add_test(NAME nukleus-sdk-test COMMAND nukleus-sdk-test)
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
