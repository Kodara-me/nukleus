# Protocol v3 in standard C++: the types and rules shared by the daemon, the command line and the web service.
find_package(nlohmann_json 3.11 REQUIRED)

add_library(nukleus-protocol STATIC
    include/nukleus/protocol/Json.h
    include/nukleus/protocol/ModelOptions.h
    include/nukleus/protocol/ModelRouting.h
    include/nukleus/protocol/Progress.h
    include/nukleus/protocol/PromptStyle.h
    include/nukleus/protocol/Text.h
    src/Json.cpp
    src/ModelOptions.cpp
    src/ModelRouting.cpp
    src/Progress.cpp
    src/PromptStyle.cpp
    src/Text.cpp
)
target_include_directories(nukleus-protocol PUBLIC include)
target_link_libraries(nukleus-protocol PUBLIC nlohmann_json::nlohmann_json PRIVATE nukleus-warnings)
