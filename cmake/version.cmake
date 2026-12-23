include_guard(GLOBAL)

function(macroduck_resolve_version SOURCE_DIR)
    set(_VERSION_FULL "")
    set(_GIT_COMMIT "")

    find_program(_GIT_EXECUTABLE git)
    set(_IN_GIT_REPO FALSE)
    if(_GIT_EXECUTABLE)
        execute_process(
            COMMAND "${_GIT_EXECUTABLE}" -C "${SOURCE_DIR}" rev-parse --is-inside-work-tree
            OUTPUT_VARIABLE _GIT_CHECK_OUT
            ERROR_QUIET
            OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE _GIT_CHECK_RC
        )
        if(_GIT_CHECK_RC EQUAL 0 AND _GIT_CHECK_OUT STREQUAL "true")
            set(_IN_GIT_REPO TRUE)
        endif()
    endif()

    if(_IN_GIT_REPO)
        if(EXISTS "${SOURCE_DIR}/.git/HEAD" AND NOT IS_DIRECTORY "${SOURCE_DIR}/.git/HEAD")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SOURCE_DIR}/.git/HEAD")
        endif()
        execute_process(
            COMMAND "${_GIT_EXECUTABLE}" -C "${SOURCE_DIR}" rev-parse --short HEAD
            OUTPUT_VARIABLE _GIT_COMMIT
            ERROR_QUIET
            OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE _COMMIT_RC
        )
        if(NOT _COMMIT_RC EQUAL 0 OR _GIT_COMMIT STREQUAL "")
            set(_GIT_COMMIT "unknown")
        endif()
    endif()

    if(DEFINED MACRODUCK_VERSION AND NOT "${MACRODUCK_VERSION}" STREQUAL "")
        string(REGEX REPLACE "^v" "" _VERSION_FULL "${MACRODUCK_VERSION}")
    elseif(_IN_GIT_REPO)
        execute_process(
            COMMAND "${_GIT_EXECUTABLE}" -C "${SOURCE_DIR}" describe --tags --match "v[0-9]*" --dirty
            OUTPUT_VARIABLE _GIT_DESC
            ERROR_QUIET
            OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE _DESC_RC
        )
        if(_DESC_RC EQUAL 0 AND NOT _GIT_DESC STREQUAL "")
            string(REGEX REPLACE "^v" "" _VERSION_FULL "${_GIT_DESC}")
        else()
            set(_DIRTY "")
            execute_process(
                COMMAND "${_GIT_EXECUTABLE}" -C "${SOURCE_DIR}" status --porcelain
                OUTPUT_VARIABLE _GIT_STATUS
                ERROR_QUIET
                OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE _STATUS_RC
            )
            if(_STATUS_RC EQUAL 0 AND NOT _GIT_STATUS STREQUAL "")
                set(_DIRTY "-dirty")
            endif()
            set(_VERSION_FULL "0.0.0-dev+${_GIT_COMMIT}${_DIRTY}")
        endif()
    endif()

    if(_VERSION_FULL STREQUAL "" OR _GIT_COMMIT STREQUAL "")
        set(_ARCHIVAL_FILE "${SOURCE_DIR}/cmake/git_archival.txt")
        if(EXISTS "${_ARCHIVAL_FILE}")
            file(READ "${_ARCHIVAL_FILE}" _ARCHIVAL_TEXT)
            if(_VERSION_FULL STREQUAL "")
                if(_ARCHIVAL_TEXT MATCHES "ref-names: ([^\r\n]+)")
                    set(_REF_NAMES "${CMAKE_MATCH_1}")
                    if(NOT _REF_NAMES MATCHES "\\\$Format:")
                        if(_REF_NAMES MATCHES "tag: v([0-9][^,\r\n]*)")
                            set(_VERSION_FULL "${CMAKE_MATCH_1}")
                        endif()
                    endif()
                endif()
            endif()
            if(_GIT_COMMIT STREQUAL "")
                if(_ARCHIVAL_TEXT MATCHES "commit: ([^\r\n]+)")
                    set(_ARCHIVE_COMMIT "${CMAKE_MATCH_1}")
                    if(NOT _ARCHIVE_COMMIT MATCHES "\\\$Format:" AND NOT _ARCHIVE_COMMIT STREQUAL "")
                        set(_GIT_COMMIT "${_ARCHIVE_COMMIT}")
                    endif()
                endif()
            endif()
            if(_VERSION_FULL STREQUAL "" AND NOT _GIT_COMMIT STREQUAL "")
                set(_VERSION_FULL "0.0.0-dev+${_GIT_COMMIT}")
            endif()
        endif()
    endif()

    if(_VERSION_FULL STREQUAL "")
        set(_VERSION_FULL "0.0.0-unknown")
    endif()
    if(_GIT_COMMIT STREQUAL "")
        set(_GIT_COMMIT "unknown")
    endif()

    if(_VERSION_FULL MATCHES "^([0-9]+\\.[0-9]+\\.[0-9]+)")
        set(_VERSION_NUMERIC "${CMAKE_MATCH_1}")
    elseif(_VERSION_FULL MATCHES "^([0-9]+\\.[0-9]+)")
        set(_VERSION_NUMERIC "${CMAKE_MATCH_1}.0")
    else()
        set(_VERSION_NUMERIC "0.0.0")
    endif()

    set(MACRODUCK_VERSION_FULL "${_VERSION_FULL}" PARENT_SCOPE)
    set(MACRODUCK_VERSION_NUMERIC "${_VERSION_NUMERIC}" PARENT_SCOPE)
    set(MACRODUCK_GIT_COMMIT "${_GIT_COMMIT}" PARENT_SCOPE)
endfunction()
