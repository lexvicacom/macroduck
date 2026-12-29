cmake_minimum_required(VERSION 3.20)

# Dual-mode CMakeLists.txt:
# - When included from a DuckDB extension build (via FetchContent or add_subdirectory),
#   expose macroduck_sql_extension() and do not define standalone CLI targets.
# - Otherwise, build the standalone macroduck CLI and its unit tests.
if(COMMAND build_loadable_extension)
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

set(MACRODUCK_VENDOR_REL_FILES
    "cmake/embed_sql.cmake"
    "cmake/macroduck.cmake"
    "cmake/templates/extension.cpp.in"
    "cmake/templates/extension.hpp.in"
    "runtime/include/macroduck/runtime.hpp"
    "runtime/src/runtime.cpp"
    "LICENSE"
)
set(MACRODUCK_VENDOR_ABS_FILES "")
foreach(_VF IN LISTS MACRODUCK_VENDOR_REL_FILES)
    list(APPEND MACRODUCK_VENDOR_ABS_FILES "${CMAKE_CURRENT_SOURCE_DIR}/${_VF}")
endforeach()
string(REPLACE ";" "|" MACRODUCK_VENDOR_FILES_PIPE "${MACRODUCK_VENDOR_REL_FILES}")
set(MACRODUCK_VENDOR_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/macroduck_vendor.hpp")
add_custom_command(
    OUTPUT "${MACRODUCK_VENDOR_HEADER}"
    COMMAND "${CMAKE_COMMAND}"
        "-DOUTPUT_HEADER=${MACRODUCK_VENDOR_HEADER}"
        "-DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DFILES_PIPE=${MACRODUCK_VENDOR_FILES_PIPE}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_vendor.cmake"
    DEPENDS
        ${MACRODUCK_VENDOR_ABS_FILES}
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_vendor.cmake"
    COMMENT "macroduck: embedding vendor runtime and CMake files"
    VERBATIM
)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    set(MACRODUCK_WARNINGS /W4 /permissive- /utf-8)
else()
    set(MACRODUCK_WARNINGS -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

add_library(macroduck_cli_lib STATIC
    cli/util.cpp
    cli/toml_mini.cpp
    cli/process.cpp
    cli/sqllogictest.cpp
    cli/commands.cpp
    "${MACRODUCK_VENDOR_HEADER}"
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
    target_compile_definitions(cli_tests PRIVATE
        "MACRODUCK_CLI_BIN_PATH=\"$<TARGET_FILE:macroduck>\""
    )
    add_test(NAME cli_tests COMMAND cli_tests)
    add_test(NAME cli_version COMMAND macroduck --version)

    option(MACRODUCK_BUILD_RUNTIME_TESTS "Build runtime unit tests when DuckDB C++ library is available" ON)
    if(MACRODUCK_BUILD_RUNTIME_TESTS)
        find_package(DuckDB CONFIG QUIET)
        if(DuckDB_FOUND)
            message(STATUS "Found DuckDB C++ package; enabling runtime_tests")

            set(_TEST_SQL_A "${CMAKE_CURRENT_SOURCE_DIR}/examples/sample_macros/sql/scalar_macros.sql")
            set(_TEST_SQL_B "${CMAKE_CURRENT_SOURCE_DIR}/examples/sample_macros/sql/table_macros.sql")
            set(_TEST_EMBEDDED_HPP "${CMAKE_CURRENT_BINARY_DIR}/generated/test_embedded_sql.hpp")
            add_custom_command(
                OUTPUT "${_TEST_EMBEDDED_HPP}"
                COMMAND "${CMAKE_COMMAND}"
                    "-DOUTPUT_HEADER=${_TEST_EMBEDDED_HPP}"
                    "-DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/examples/sample_macros"
                    "-DSQL_FILES_PIPE=${_TEST_SQL_A}|${_TEST_SQL_B}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_sql.cmake"
                DEPENDS
                    "${_TEST_SQL_A}"
                    "${_TEST_SQL_B}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_sql.cmake"
                VERBATIM
            )

            add_executable(runtime_tests
                tests/runtime_tests.cpp
                runtime/src/runtime.cpp
                "${_TEST_EMBEDDED_HPP}"
            )
            target_compile_features(runtime_tests PRIVATE cxx_std_20)
            set_target_properties(runtime_tests PROPERTIES
                CXX_STANDARD_REQUIRED ON
                CXX_EXTENSIONS OFF
            )
            target_include_directories(runtime_tests PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include"
                "${CMAKE_CURRENT_BINARY_DIR}/generated"
            )
            target_include_directories(runtime_tests SYSTEM PRIVATE
                ${DuckDB_INCLUDE_DIRS}
            )
            target_link_libraries(runtime_tests PRIVATE ${DuckDB_LIBRARIES})
            target_compile_options(runtime_tests PRIVATE ${MACRODUCK_WARNINGS})
            add_test(NAME runtime_tests COMMAND runtime_tests)
        else()
            message(STATUS "DuckDB C++ package not found; skipping runtime_tests")
        endif()
    endif()
endif()
