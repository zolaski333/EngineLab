# A tag can be moved; the commit it named when it was checked cannot. The tag
# stays in GIT_TAG because a shallow clone cannot ask for a commit by its hash.
# A builder's own copy (FETCHCONTENT_SOURCE_DIR_<NAME>) is only warned about.
function(enginelab_require_dependency_commit name expected)
    string(TOUPPER "${name}" upper)
    string(TOLOWER "${name}" lower)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${${lower}_SOURCE_DIR}" rev-parse HEAD
        OUTPUT_VARIABLE found OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE failed)
    if(failed OR NOT found)
        message(WARNING "${name}: its commit cannot be read, so it is not checked")
    elseif(NOT found STREQUAL expected)
        set(severity FATAL_ERROR)
        if(FETCHCONTENT_SOURCE_DIR_${upper})
            set(severity WARNING)
        endif()
        message(${severity} "${name} is at commit ${found}, not the ${expected} EngineLab was checked with")
    endif()
endfunction()
