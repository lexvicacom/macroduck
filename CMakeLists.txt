cmake_minimum_required(VERSION 3.20)

# Dual-mode CMakeLists.txt:
# - When included from a DuckDB extension build (via FetchContent or add_subdirectory),
#   expose macroduck_sql_extension() and do not define standalone CLI targets.
# - Otherwise, build the standalone macroduck CLI and its unit tests.
if(COMMAND build_loadable_extension)
    set(MACRODUCK_ROOT_DIR "${CMAKE_CURRENT_LIST_DIR}" CACHE INTERNAL "Root directory of macroduck")
    include("${CMAKE_CURRENT_LIST_DIR}/cmake/macroduck.cmake")
    return()
endif()

set(MACRODUCK_VERSION "" CACHE STRING "Override macroduck version string (defaults to git describe)")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/version.cmake")
macroduck_resolve_version("${CMAKE_CURRENT_SOURCE_DIR}")

project(macroduck VERSION ${MACRODUCK_VERSION_NUMERIC} LANGUAGES CXX)

message(STATUS "macroduck version: ${MACRODUCK_VERSION_FULL}")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/templates/version.hpp.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/macroduck_version.hpp"
    @ONLY
)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    set(MACRODUCK_WARNINGS /W4 /permissive- /utf-8)
else()
    set(MACRODUCK_WARNINGS -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

add_library(macroduck_cli_lib STATIC
    cli/toml_mini.cpp
    cli/process.cpp
    cli/sqllogictest.cpp
    cli/commands.cpp
)
target_compile_features(macroduck_cli_lib PUBLIC cxx_std_20)
set_target_properties(macroduck_cli_lib PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
target_include_directories(macroduck_cli_lib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/cli"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
target_compile_options(macroduck_cli_lib PRIVATE ${MACRODUCK_WARNINGS})

add_executable(macroduck cli/main.cpp)
target_compile_features(macroduck PRIVATE cxx_std_20)
set_target_properties(macroduck PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
target_link_libraries(macroduck PRIVATE macroduck_cli_lib)
target_compile_options(macroduck PRIVATE ${MACRODUCK_WARNINGS})

include(CTest)
if(BUILD_TESTING)
    add_executable(cli_tests tests/cli_tests.cpp)
    target_compile_features(cli_tests PRIVATE cxx_std_20)
    set_target_properties(cli_tests PROPERTIES
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )
    target_link_libraries(cli_tests PRIVATE macroduck_cli_lib)
    target_compile_options(cli_tests PRIVATE ${MACRODUCK_WARNINGS})
    add_test(NAME cli_tests COMMAND cli_tests)
    add_test(NAME cli_version COMMAND macroduck --version)
endif()
