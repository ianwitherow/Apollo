# PATCH_COMMAND for the fetched Boost: Boost.Locale's CMakeLists passes include/boost/locale.hpp to
# source_group(TREE ".../include/boost/locale"), which CMake 4.5+ rejects ("is not a prefix of file").
# source_group only arranges files in IDE views, so dropping that one header from the tree is harmless.
# Runs in the Boost source directory. Idempotent.
set(_file "${CMAKE_CURRENT_SOURCE_DIR}/libs/locale/CMakeLists.txt")
if(NOT EXISTS "${_file}")
    return()
endif()
file(READ "${_file}" _content)
set(_needle "list(FILTER sources_inc EXCLUDE REGEX \"^src/\")")
set(_fix "list(FILTER sources_inc EXCLUDE REGEX \"locale\\\\.hpp$\")")
string(FIND "${_content}" "${_fix}" _already)
if(_already EQUAL -1)
    string(REPLACE "${_needle}" "${_needle}\n${_fix}" _content "${_content}")
    file(WRITE "${_file}" "${_content}")
endif()
