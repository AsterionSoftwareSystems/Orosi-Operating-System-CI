# Build timestamp of the Orosi identity, shared by version.cmake and the host test.
#
# orosi_build_timestamp(<out-var> <source-dir>): UTC "YYYY-MM-DD HH:MM:SSZ" from
# SOURCE_DATE_EPOCH when the environment sets it (it always wins), else the HEAD commit
# time of <source-dir>, else the current time marked "(non-reproducible)".
function(orosi_build_timestamp _out _source_dir)
    set(_ts "")
    if("$ENV{SOURCE_DATE_EPOCH}" MATCHES "^[0-9]+$")
        string(TIMESTAMP _ts "%Y-%m-%d %H:%M:%SZ" UTC)
    else()
        find_package(Git QUIET)
        if(GIT_FOUND AND EXISTS "${_source_dir}/.git")
            execute_process(
                COMMAND "${GIT_EXECUTABLE}" show -s --format=%ct HEAD
                WORKING_DIRECTORY "${_source_dir}"
                OUTPUT_VARIABLE _epoch
                RESULT_VARIABLE _result
                OUTPUT_STRIP_TRAILING_WHITESPACE
            )
            if(_result EQUAL 0 AND _epoch MATCHES "^[0-9]+$")
                set(ENV{SOURCE_DATE_EPOCH} "${_epoch}")
                string(TIMESTAMP _ts "%Y-%m-%d %H:%M:%SZ" UTC)
                unset(ENV{SOURCE_DATE_EPOCH})
            endif()
        endif()
    endif()
    if(_ts STREQUAL "")
        string(TIMESTAMP _ts "%Y-%m-%d %H:%M:%SZ (non-reproducible)" UTC)
    endif()
    set(${_out} "${_ts}" PARENT_SCOPE)
endfunction()
