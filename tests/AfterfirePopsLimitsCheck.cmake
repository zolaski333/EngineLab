# The pops-and-bangs map's limits (calibration `afterfire.*`) on a running
# engine: the Lab Twin with its backfires on, lifted off at 3,400 rpm, as
# EngineLabAfterfireHarness drives it. Without limits the map runs the whole
# overrun and the exhaust keeps reacting after its first 0.75 s; with a
# 0.5 s duration the map stops at 0.5 s and the exhaust reacts no more after
# 0.75 s; under a maximum speed below the lift-off the map waits for the
# engine to come down, and nothing reacts before; with a minimum coolant
# temperature above the engine's, the map never runs and nothing reacts.
# Without the limits the harness refuses the flags and this fails.
#
# -DHARNESS=<EngineLabAfterfireHarness>
set(common --engines "Audio Physics Lab" --backfires --liftoff-rpm 3400 --overrun-seconds 3)

function(run_pops prefix)
    execute_process(COMMAND "${HARNESS}" ${common} ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "harness ${ARGN} failed (${result}): ${errors}\n${output}")
    endif()
    string(REGEX MATCH "map ran ([-+0-9.]+)\\.\\.([-+0-9.]+) s after lift-off \\(from ([0-9]+) rpm\\)"
        ran "${output}")
    if(NOT ran)
        message(FATAL_ERROR "no pops line in the harness output (${ARGN}):\n${output}")
    endif()
    set(${prefix}_first "${CMAKE_MATCH_1}" PARENT_SCOPE)
    set(${prefix}_rpm "${CMAKE_MATCH_3}" PARENT_SCOPE)
    string(REGEX MATCH
        "map ran for ([0-9.]+) s; reaction ([0-9.]+) kJ before the map, ([0-9.]+) kJ from its start \\+0\\.75 s"
        heat "${output}")
    if(NOT heat)
        message(FATAL_ERROR "no pops energy line in the harness output (${ARGN}):\n${output}")
    endif()
    set(${prefix}_for "${CMAKE_MATCH_1}" PARENT_SCOPE)
    set(${prefix}_before "${CMAKE_MATCH_2}" PARENT_SCOPE)
    set(${prefix}_late "${CMAKE_MATCH_3}" PARENT_SCOPE)
    message(STATUS "${prefix}: ${ran}; ${heat}")
endfunction()

run_pops(free)
if(NOT free_for GREATER 1.0 OR NOT free_late GREATER 0.05)
    message(FATAL_ERROR "without limits the map should run over a second of the overrun and the exhaust react"
        " after its first 0.75 s (ran ${free_for} s, ${free_late} kJ late): the scenario no longer pops")
endif()

run_pops(timed --pops-max-time 0.5)
if(timed_for LESS 0.45 OR timed_for GREATER 0.55)
    message(FATAL_ERROR "a 0.5 s pops duration ran the map ${timed_for} s")
endif()
if(NOT timed_late LESS 0.01)
    message(FATAL_ERROR "after a 0.5 s pops duration the exhaust still reacted ${timed_late} kJ"
        " (${free_late} kJ without the limit)")
endif()

run_pops(fast --pops-max-rpm 3200)
if(NOT free_rpm GREATER 3200)
    message(FATAL_ERROR "without limits the map should start above 3,200 rpm (it started at ${free_rpm})")
endif()
if(fast_rpm GREATER 3200 OR fast_first LESS 0.0)
    message(FATAL_ERROR "under a 3,200 rpm maximum the map started at ${fast_rpm} rpm (+${fast_first} s)")
endif()
if(NOT fast_before LESS 0.01)
    message(FATAL_ERROR "above the pops' maximum speed the exhaust reacted ${fast_before} kJ")
endif()

run_pops(cold --pops-min-coolant 130)
if(NOT cold_first LESS 0.0)
    message(FATAL_ERROR "under the pops' minimum coolant temperature the map ran (+${cold_first} s)")
endif()
if(NOT cold_before LESS 0.01)
    message(FATAL_ERROR "under the pops' minimum coolant temperature the exhaust reacted ${cold_before} kJ")
endif()
message(STATUS "pops limits: free ${free_for} s / ${free_late} kJ late; 0.5 s: ${timed_for} s / ${timed_late} kJ;"
    " 3,200 rpm: from ${fast_rpm} rpm; 130 C: none")
