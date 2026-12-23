# Fails when `src/` converts a path through Windows' active code page:
# `path::string()`, a path built from `toStdString()`, or a JUCE file from
# narrow path text. foundation/PathText.hpp and the app's pathOf() and
# fileOf() keep every character. Run as a script with -DROOT=<source dir>.
file(GLOB_RECURSE files "${ROOT}/src/*.cpp" "${ROOT}/src/*.hpp")
list(FILTER files EXCLUDE REGEX "/tests/|/PathText\\.hpp$")
set(found "")
foreach(file IN LISTS files)
    file(STRINGS "${file}" lines ENCODING UTF-8
        REGEX "[.](generic_)?string\\(\\)|filesystem::path[({][^;]*toStdString\\(\\)|YAML::LoadFile\\(")
    foreach(line IN LISTS lines)
        string(APPEND found "\n  ${file}: ${line}")
    endforeach()
endforeach()
list(LENGTH files count)
if(NOT count GREATER 100)
    message(FATAL_ERROR "only ${count} files read: wrong ROOT?")
endif()
if(found)
    message(FATAL_ERROR "path converted through the active code page (use pathText):${found}")
endif()
message(STATUS "path conversions: ${count} files clean")
