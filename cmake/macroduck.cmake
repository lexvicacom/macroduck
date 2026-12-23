include_guard(GLOBAL)

set(MACRODUCK_CMAKE_DIR "${CMAKE_CURRENT_LIST_DIR}")
if(NOT DEFINED MACRODUCK_ROOT_DIR)
    get_filename_component(MACRODUCK_ROOT_DIR "${MACRODUCK_CMAKE_DIR}/.." ABSOLUTE)
endif()

function(_macroduck_to_pascal_case INPUT OUTPUT_VAR)
    string(REPLACE "_" ";" _PARTS "${INPUT}")
    set(_RESULT "")
    foreach(_PART IN LISTS _PARTS)
        if(_PART STREQUAL "")
            continue()
        endif()
        string(SUBSTRING "${_PART}" 0 1 _FIRST)
        string(SUBSTRING "${_PART}" 1 -1 _REST)
        string(TOUPPER "${_FIRST}" _FIRST_UPPER)
        string(APPEND _RESULT "${_FIRST_UPPER}${_REST}")
    endforeach()
    set(${OUTPUT_VAR} "${_RESULT}" PARENT_SCOPE)
endfunction()

function(macroduck_sql_extension)
    cmake_parse_arguments(ARG "DEDICATED_SCHEMA" "NAME;DESCRIPTION;VERSION" "SQL_FILES" ${ARGN})

    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "macroduck_sql_extension: unexpected arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT ARG_NAME)
        message(FATAL_ERROR "macroduck_sql_extension: NAME is required")
    endif()
    if(NOT ARG_NAME MATCHES "^[a-z][a-z0-9_]*$")
        message(FATAL_ERROR
            "macroduck_sql_extension: NAME '${ARG_NAME}' must match ^[a-z][a-z0-9_]*$")
    endif()
    if(NOT ARG_SQL_FILES)
        message(FATAL_ERROR "macroduck_sql_extension: SQL_FILES must specify at least one .sql file")
    endif()

    if(NOT COMMAND build_static_extension OR NOT COMMAND build_loadable_extension)
        message(FATAL_ERROR
            "macroduck_sql_extension: DuckDB extension build macros are not available. "
            "Invoke this from a DuckDB extension build.")
    endif()

    set(_ABS_SQL_FILES "")
    foreach(_FILE IN LISTS ARG_SQL_FILES)
        if(IS_ABSOLUTE "${_FILE}")
            set(_ABS_FILE "${_FILE}")
        else()
            get_filename_component(_ABS_FILE "${CMAKE_CURRENT_SOURCE_DIR}/${_FILE}" ABSOLUTE)
        endif()
        if(NOT EXISTS "${_ABS_FILE}")
            message(FATAL_ERROR "macroduck_sql_extension: SQL file not found: ${_ABS_FILE}")
        endif()
        list(APPEND _ABS_SQL_FILES "${_ABS_FILE}")
    endforeach()
    list(SORT _ABS_SQL_FILES)

    # Pass file list using '|' so CMake -D never splits on ';'.
    string(REPLACE ";" "|" _SQL_FILES_PIPE "${_ABS_SQL_FILES}")

    set(_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/macroduck_gen")
    file(MAKE_DIRECTORY "${_GEN_DIR}")

    set(_EMBEDDED_HEADER "${_GEN_DIR}/embedded_sql.hpp")
    add_custom_command(
        OUTPUT "${_EMBEDDED_HEADER}"
        COMMAND "${CMAKE_COMMAND}"
            "-DOUTPUT_HEADER=${_EMBEDDED_HEADER}"
            "-DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}"
            "-DSQL_FILES_PIPE=${_SQL_FILES_PIPE}"
            -P "${MACRODUCK_CMAKE_DIR}/embed_sql.cmake"
        DEPENDS ${_ABS_SQL_FILES} "${MACRODUCK_CMAKE_DIR}/embed_sql.cmake"
        COMMENT "macroduck: embedding SQL files for ${ARG_NAME}"
        VERBATIM
    )

    _macroduck_to_pascal_case("${ARG_NAME}" _PASCAL_NAME)
    set(MACRODUCK_EXT_NAME "${ARG_NAME}")
    set(MACRODUCK_CLASS_NAME "${_PASCAL_NAME}Extension")
    string(TOUPPER "${ARG_NAME}" MACRODUCK_EXT_UPPER)
    set(MACRODUCK_EMBEDDED_HEADER "embedded_sql.hpp")

    set(MACRODUCK_EXT_VERSION "${ARG_VERSION}")
    if(NOT MACRODUCK_EXT_VERSION)
        set(MACRODUCK_EXT_VERSION "")
    endif()

    set(MACRODUCK_DESCRIPTION_ESCAPED "${ARG_DESCRIPTION}")
    string(REPLACE "\\" "\\\\" MACRODUCK_DESCRIPTION_ESCAPED "${MACRODUCK_DESCRIPTION_ESCAPED}")
    string(REPLACE "\"" "\\\"" MACRODUCK_DESCRIPTION_ESCAPED "${MACRODUCK_DESCRIPTION_ESCAPED}")
    string(REPLACE "\n" "\\n" MACRODUCK_DESCRIPTION_ESCAPED "${MACRODUCK_DESCRIPTION_ESCAPED}")
    string(REPLACE "\r" "\\r" MACRODUCK_DESCRIPTION_ESCAPED "${MACRODUCK_DESCRIPTION_ESCAPED}")
    string(REPLACE "\t" "\\t" MACRODUCK_DESCRIPTION_ESCAPED "${MACRODUCK_DESCRIPTION_ESCAPED}")

    if(ARG_DEDICATED_SCHEMA)
        set(MACRODUCK_DEDICATED_SCHEMA_BOOL "true")
    else()
        set(MACRODUCK_DEDICATED_SCHEMA_BOOL "false")
    endif()

    set(_GEN_HPP "${_GEN_DIR}/${ARG_NAME}_extension.hpp")
    set(_GEN_CPP "${_GEN_DIR}/${ARG_NAME}_extension.cpp")

    configure_file("${MACRODUCK_CMAKE_DIR}/templates/extension.hpp.in" "${_GEN_HPP}" @ONLY)
    configure_file("${MACRODUCK_CMAKE_DIR}/templates/extension.cpp.in" "${_GEN_CPP}" @ONLY)

    set(_MACRODUCK_SOURCES
        "${_GEN_CPP}"
        "${_GEN_HPP}"
        "${_EMBEDDED_HEADER}"
        "${MACRODUCK_ROOT_DIR}/runtime/src/runtime.cpp"
    )

    build_static_extension("${ARG_NAME}" ${_MACRODUCK_SOURCES})
    build_loadable_extension("${ARG_NAME}" "" ${_MACRODUCK_SOURCES})

    foreach(_TARGET IN ITEMS "${ARG_NAME}_extension" "${ARG_NAME}_loadable_extension")
        if(TARGET "${_TARGET}")
            target_include_directories("${_TARGET}" PRIVATE
                "${_GEN_DIR}"
                "${MACRODUCK_ROOT_DIR}/runtime/include"
            )
            if(DEFINED DuckDB_SOURCE_DIR)
                target_include_directories("${_TARGET}" SYSTEM PRIVATE
                    "${DuckDB_SOURCE_DIR}/src/include"
                )
            endif()
        endif()
    endforeach()

    if(DEFINED DUCKDB_EXPORT_SET AND TARGET "${ARG_NAME}_extension")
        install(TARGETS "${ARG_NAME}_extension"
            EXPORT "${DUCKDB_EXPORT_SET}"
            LIBRARY DESTINATION "${INSTALL_LIB_DIR}"
            ARCHIVE DESTINATION "${INSTALL_LIB_DIR}"
        )
    endif()
endfunction()
