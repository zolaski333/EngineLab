# The pops-and-bangs map's limits (calibration `afterfire.*`) on a running
# engine: the Lab Twin with its backfires on, lifted off near 3,800 rpm, as
# EngineLabAfterfireHarness drives it. Without limits the map runs the whole
# overrun and the exhaust keeps reacting from 1 s after the lift-off; with a
# 0.5 s duration the map stops at 0.5 s and nothing reacts from 1 s on;
# under a maximum speed the map waits for the engine to come down, and
# nothing reacts before it starts; with a minimum coolant temperature above
# the engine's, the map never runs and nothing reacts. The first 1 s is left
# out: the lift's own last charges react once the fuel cut latches, map or
# not. Without the limits the harness refuses the flags and this fails.
#
# -DHARNESS=<EngineLabAfterfireHarness>
set(common --engines "Audio Physics Lab" --backfires --liftoff-rpm 3400)
# Under the map's free start (~3,850 rpm), over the speed at the tip-in (~3,300).
set(MAXIMUM_RPM 3500)

function(run_pops prefix)
    execute_process(COMMAND "${HARNESS}" ${common} ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        # A step over its real-time budget is the machine's load, not the
        # limits (one GCC CI step read 111 % beside two other tests): every
        # other INVALID line still fails.
        string(REGEX MATCHALL "[^\n]*INVALID[^\n]*" invalid "${output}")
        list(FILTER invalid EXCLUDE REGEX "^ *(simulation step|audio render) ")
        if(invalid OR NOT output MATCHES "INVALID")
            message(FATAL_ERROR "harness ${ARGN} failed (${result}): ${errors}\n${output}")
        endif()
        message(STATUS "harness ${ARGN}: over its real-time budget on this machine, not checked here")
    endif()
    string(REGEX MATCH "map ran ([-+0-9.]+)\\.\\.([-+0-9.]+) s after lift-off \\(from ([0-9]+) rpm\\)"
        ran "${output}")
    if(NOT ran)
        message(FATAL_ERROR "no pops line in the harness output (${ARGN}):\n${output}")
    endif()
    set(${prefix}_first "${CMAKE_MATCH_1}" PARENT_SCOPE)
    set(${prefix}_rpm "${CMAKE_MATCH_3}" PARENT_SCOPE)
    string(REGEX MATCH
        "map ran for ([0-9.]+) s; reaction ([0-9.]+) kJ from 1 s after lift-off to the map, ([0-9.]+) kJ from 1 s after lift-off \\(([0-9]+) rpm at the tip-in\\)"
        heat "${output}")
    if(NOT heat)
        message(FATAL_ERROR "no pops energy line in the harness output (${ARGN}):\n${output}")
    endif()
    set(${prefix}_for "${CMAKE_MATCH_1}" PARENT_SCOPE)
    set(${prefix}_before "${CMAKE_MATCH_2}" PARENT_SCOPE)
    set(${prefix}_late "${CMAKE_MATCH_3}" PARENT_SCOPE)
    set(${prefix}_end "${CMAKE_MATCH_4}" PARENT_SCOPE)
    message(STATUS "${prefix}: ${ran}; ${heat}")
endfunction()

run_pops(free --overrun-seconds 3)
if(NOT free_for GREATER 1.0 OR NOT free_late GREATER 0.5)
    message(FATAL_ERROR "without limits the map should run over a second of the overrun and the exhaust react"
        " from 1 s after the lift-off (ran ${free_for} s, ${free_late} kJ): the scenario no longer pops")
endif()

run_pops(timed --overrun-seconds 3 --pops-max-time 0.5)
if(timed_for LESS 0.45 OR timed_for GREATER 0.55)
    message(FATAL_ERROR "a 0.5 s pops duration ran the map ${timed_for} s")
endif()
if(NOT timed_late LESS 0.01)
    message(FATAL_ERROR "after a 0.5 s pops duration the exhaust still reacted ${timed_late} kJ"
        " (${free_late} kJ without the limit)")
endif()

run_pops(fast --overrun-seconds 3 --pops-max-rpm ${MAXIMUM_RPM})
if(NOT free_rpm GREATER ${MAXIMUM_RPM})
    message(FATAL_ERROR "without limits the map should start above ${MAXIMUM_RPM} rpm (it started at ${free_rpm})")
endif()
if(fast_first LESS 1.0 OR fast_rpm GREATER ${MAXIMUM_RPM})
    message(FATAL_ERROR "under a ${MAXIMUM_RPM} rpm maximum the map started at ${fast_rpm} rpm (${fast_first} s after the lift-off)")
endif()
if(NOT fast_before LESS 0.01)
    message(FATAL_ERROR "above the pops' maximum speed the exhaust reacted ${fast_before} kJ")
endif()

run_pops(cold --overrun-seconds 3 --pops-min-coolant 130)
if(NOT cold_first LESS 0.0)
    message(FATAL_ERROR "under the pops' minimum coolant temperature the map ran (from ${cold_first} s)")
endif()
if(NOT cold_late LESS 0.01)
    message(FATAL_ERROR "under the pops' minimum coolant temperature the exhaust reacted ${cold_late} kJ")
endif()
message(STATUS "pops limits: free ${free_for} s / ${free_late} kJ; 0.5 s: ${timed_for} s / ${timed_late} kJ;"
    " ${MAXIMUM_RPM} rpm: from ${fast_rpm} rpm at ${fast_first} s; 130 C: none")
