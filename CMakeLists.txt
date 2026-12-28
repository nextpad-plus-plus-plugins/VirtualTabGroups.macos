cmake_minimum_required(VERSION 3.20)
project(VirtualTabGroups VERSION 1.0.0 LANGUAGES CXX OBJCXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64")

set(NPP_MACOS_DIR "${CMAKE_SOURCE_DIR}/../../notepad-plus-plus-macos")
set(SCINTILLA_INCLUDE "${NPP_MACOS_DIR}/scintilla/include")
set(NPP_PLUGIN_INCLUDE "${NPP_MACOS_DIR}/src")

add_library(VirtualTabGroups SHARED
    src/PluginEntry.mm
    src/VtgPanel.mm
    src/VtgJson.cpp
    src/VtgModel.cpp
    src/VtgStore.cpp
)
target_include_directories(VirtualTabGroups PRIVATE
    ${NPP_PLUGIN_INCLUDE}
    ${SCINTILLA_INCLUDE}
    src)
target_link_libraries(VirtualTabGroups PRIVATE "-framework Cocoa")
target_compile_options(VirtualTabGroups PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
set_target_properties(VirtualTabGroups PROPERTIES PREFIX "" SUFFIX ".dylib")
# Stamp version into the dylib Mach-O current_version (Plugins Admin reads it).
target_link_options(VirtualTabGroups PRIVATE "-Wl,-current_version,${PROJECT_VERSION}")
set(PLUGIN_INSTALL_DIR "$ENV{HOME}/Library/Application Support/Nextpad++/plugins/VirtualTabGroups")
install(TARGETS VirtualTabGroups DESTINATION "${PLUGIN_INSTALL_DIR}")

# Engine unit tests (host-arch only, not part of the plugin)
add_executable(vtg_test EXCLUDE_FROM_ALL
    test/vtg_test.cpp
    src/VtgJson.cpp
    src/VtgModel.cpp
    src/VtgStore.cpp)
target_include_directories(vtg_test PRIVATE src)
