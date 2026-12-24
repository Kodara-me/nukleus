find_package(PkgConfig REQUIRED)
pkg_check_modules(MANAGER REQUIRED IMPORTED_TARGET
    gio-2.0>=2.80 json-glib-1.0>=1.8 libadwaita-1>=1.6 libsecret-1>=0.21 libsoup-3.0>=3.4)
find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)

set(APPLICATION_ID me.kodara.NukleusManager)
configure_file(config.h.in config.h @ONLY)

set(icons ${PROJECT_SOURCE_DIR}/assets/icons)
configure_file(manager.gresource.xml.in manager.gresource.xml @ONLY)
add_custom_command(
    OUTPUT manager-resources.c
    COMMAND ${GLIB_COMPILE_RESOURCES} --generate-source --sourcedir=${icons} --target=manager-resources.c manager.gresource.xml
    DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/manager.gresource.xml ${icons}/nukleus-manager-128.png ${icons}/nukleus-manager-512.png
    VERBATIM)

# The manager's code, shared by the program and its tests.
add_library(nukleus-manager-core STATIC
    manager-client.c
    manager-client.h
    manager-connection-dialog.c
    manager-connection-dialog.h
    manager-connection.c
    manager-connection.h
    manager-file-server.c
    manager-file-server.h
    manager-install-dialog.c
    manager-install-dialog.h
    manager-json.c
    manager-json.h
    manager-keys.c
    manager-keys.h
    manager-model-form.c
    manager-model-form.h
    manager-presets-dialog.c
    manager-presets-dialog.h
    manager-rules.c
    manager-rules.h
    manager-settings.c
    manager-settings.h
    manager-widgets.c
    manager-widgets.h
    manager-window.c
    manager-window.h
)
target_include_directories(nukleus-manager-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(nukleus-manager-core PUBLIC PkgConfig::MANAGER m)
# GObject callbacks rarely need every parameter.
target_compile_options(nukleus-manager-core PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-unused-parameter)
target_compile_definitions(nukleus-manager-core PRIVATE G_LOG_DOMAIN="nukleus-manager")

add_executable(nukleus-manager nukleus-manager-main.c ${CMAKE_CURRENT_BINARY_DIR}/manager-resources.c)
# Every executable is in build/src, where the installers, the updater of version 0.6.0 included, look for them.
set_target_properties(nukleus-manager PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/src)
target_link_libraries(nukleus-manager PRIVATE nukleus-manager-core)
target_compile_options(nukleus-manager PRIVATE -Wall -Wextra -Wno-unused-parameter)
install(TARGETS nukleus-manager RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
