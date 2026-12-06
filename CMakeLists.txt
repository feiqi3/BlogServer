cmake_minimum_required(VERSION 3.10)
project(BlogServer)

set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Choose the type of build, options are: None Debug Release RelWithDebInfo MinSizeRel.")
set(BUILD_TEST ON CACHE BOOL "Build test")
# Specify C++ standard
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
# Generate compile_commands.json for clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(CMAKE_BUILD_TYPE MATCHES "Debug")
    add_compile_definitions(FEI_DEBUG)
elseif(CMAKE_BUILD_TYPE MATCHES "Release")
    add_compile_definitions(FEI_RELEASE)
else()
    add_compile_definitions(FEI_RELEASE)
endif(CMAKE_BUILD_TYPE MATCHES "Debug")


# Set output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/debug)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/release)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/debug)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/release)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/debug)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/release)


if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/FeiLib/CMakeLists.txt")
    message(FATAL_ERROR "FeiLib is missing. Run: git submodule update --init --recursive")
endif()
if(BUILD_TEST)
    enable_testing()
endif()
set(FEILIB_BUILD_TESTS ${BUILD_TEST})
add_subdirectory(FeiLib)
if(WIN32)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
add_subdirectory(Client)
add_subdirectory(Server)
if(BUILD_TEST)
    add_subdirectory(Tests)
endif()
