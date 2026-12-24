add_subdirectory(protocol)

find_package(Threads REQUIRED)
find_package(Boost 1.86 REQUIRED COMPONENTS filesystem process)
find_package(CURL REQUIRED)
find_package(JPEG REQUIRED)
find_package(PNG 1.6 REQUIRED)

# What the executables share: files, processes, logs, the command line and, on Windows, the Service Control Manager
# host.
add_library(nukleus-service STATIC
    service/ChildProcess.cpp
    service/ChildProcess.h
    service/CommandLine.cpp
    service/CommandLine.h
    service/Files.cpp
    service/Files.h
    service/Log.cpp
    service/Log.h
    service/ServiceHost.h
    service/Timer.h
    service/Url.cpp
    service/Url.h
    service/WebSocket.cpp
    service/WebSocket.h
)
if(WIN32)
    target_sources(nukleus-service PRIVATE service/WindowsServiceHost.cpp)
    target_compile_definitions(nukleus-service PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(nukleus-service PUBLIC advapi32 ole32 shell32 ws2_32)
endif()
target_include_directories(nukleus-service PUBLIC service)
target_link_libraries(nukleus-service
    PUBLIC nukleus-protocol Boost::filesystem Boost::process Threads::Threads
    PRIVATE nukleus-warnings)

# The daemon's code, shared by nukleusd and its unit tests.
add_library(nukleus-daemon-core STATIC
    daemon/AnimationJobs.cpp
    daemon/ChatJobs.cpp
    daemon/ChildProcessJob.cpp
    daemon/ChildProcessJob.h
    daemon/DaemonJob.h
    daemon/Download.cpp
    daemon/Download.h
    daemon/FfmpegRunner.cpp
    daemon/FfmpegRunner.h
    daemon/GenerationRequest.h
    daemon/ImageHeader.cpp
    daemon/ImageHeader.h
    daemon/ImageJobs.cpp
    daemon/LlamaCompletionRunner.cpp
    daemon/LlamaCompletionRunner.h
    daemon/LlamaRequests.cpp
    daemon/LlamaRequests.h
    daemon/LlamaServerRunner.cpp
    daemon/LlamaServerRunner.h
    daemon/LoopbackHttp.cpp
    daemon/LoopbackHttp.h
    daemon/LoraTrainerRunner.cpp
    daemon/LoraTrainerRunner.h
    daemon/ModelCatalog.cpp
    daemon/ModelCatalog.h
    daemon/ModelRequests.cpp
    daemon/NukleusDaemon.cpp
    daemon/NukleusDaemon.h
    daemon/ProcessTree.cpp
    daemon/ProcessTree.h
    daemon/RequestRules.cpp
    daemon/RequestRules.h
    daemon/SdCliProgressParser.cpp
    daemon/SdCliProgressParser.h
    daemon/SdCliRunner.cpp
    daemon/SdCliRunner.h
    daemon/ServicePaths.cpp
    daemon/ServicePaths.h
    daemon/ToolOutput.cpp
    daemon/ToolOutput.h
    daemon/TrainingJobs.cpp
)
target_include_directories(nukleus-daemon-core PUBLIC daemon)
target_link_libraries(nukleus-daemon-core PUBLIC nukleus-service PRIVATE CURL::libcurl nukleus-warnings)

add_executable(nukleusd daemon/nukleusd-main.cpp)
target_link_libraries(nukleusd PRIVATE nukleus-daemon-core nukleus-warnings)

# The client side of the protocol, for the programs that talk to nukleusd.
add_library(nukleus-client STATIC
    client/LocalFileServer.cpp
    client/LocalFileServer.h
    client/ModelList.cpp
    client/ModelList.h
    client/ServiceConnection.cpp
    client/ServiceConnection.h
)
target_include_directories(nukleus-client PUBLIC client)
target_link_libraries(nukleus-client PUBLIC nukleus-service PRIVATE nukleus-warnings)

add_library(nukleus-cli STATIC cli/ModelCommands.cpp cli/ModelCommands.h)
target_include_directories(nukleus-cli PUBLIC cli)
target_link_libraries(nukleus-cli PUBLIC nukleus-client PRIVATE nukleus-warnings)
add_executable(nukleusctl cli/nukleusctl-main.cpp)
target_link_libraries(nukleusctl PRIVATE nukleus-cli nukleus-warnings)
install(TARGETS nukleusctl RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# The web interface. Its page is built into the program.
file(GLOB web_ui CONFIGURE_DEPENDS web/ui/*)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/StaticFiles.cpp
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/web/ui -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/StaticFiles.cpp
            -P ${CMAKE_CURRENT_SOURCE_DIR}/web/EmbedFiles.cmake
    DEPENDS ${web_ui} web/EmbedFiles.cmake
    VERBATIM)
add_library(nukleus-web-core STATIC
    ${CMAKE_CURRENT_BINARY_DIR}/StaticFiles.cpp
    web/Backend.cpp
    web/Backend.h
    web/HostRules.cpp
    web/HostRules.h
    web/HttpServer.cpp
    web/HttpServer.h
    web/ImageUpload.cpp
    web/ImageUpload.h
    web/JobStore.cpp
    web/JobStore.h
    web/Multipart.cpp
    web/Multipart.h
    web/StaticFiles.h
    web/WebConfig.cpp
    web/WebConfig.h
    web/WebService.cpp
    web/WebService.h
)
target_include_directories(nukleus-web-core PUBLIC web)
target_link_libraries(nukleus-web-core PUBLIC nukleus-client PRIVATE JPEG::JPEG PNG::PNG nukleus-warnings)
add_executable(nukleus-web web/nukleus-web-main.cpp)
target_link_libraries(nukleus-web PRIVATE nukleus-web-core nukleus-warnings)

install(TARGETS nukleus-web nukleusd RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/nukleus)

if(NUKLEUS_BUILD_MANAGER)
    add_subdirectory(manager)
endif()
if(NUKLEUS_BUILD_QT_SDK)
    add_subdirectory(sdk)
endif()
