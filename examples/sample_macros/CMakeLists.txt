cmake_minimum_required(VERSION 3.20)

if(DEFINED MACRODUCK_SOURCE_DIR AND EXISTS "${MACRODUCK_SOURCE_DIR}/cmake/macroduck.cmake")
    include("${MACRODUCK_SOURCE_DIR}/cmake/macroduck.cmake")
elseif(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../cmake/macroduck.cmake")
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/macroduck.cmake")
else()
    include(FetchContent)
    FetchContent_Declare(
        macroduck
        URL https://github.com/lexvicacom/macroduck/releases/download/v0.1.0/macroduck-v0.1.0-src.tar.gz
        # URL_HASH SHA256=<paste from release SHA256SUMS.txt>
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(macroduck)
endif()

macroduck_sql_extension(
    NAME sample_macros
    VERSION "0.1.0"
    DESCRIPTION "Sample SQL macro extension built with macroduck"
    SQL_FILES
        sql/scalar_macros.sql
        sql/table_macros.sql
)
