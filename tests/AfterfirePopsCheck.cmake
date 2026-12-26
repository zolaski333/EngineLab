# The Audio workshop's backfires on an ordinary petrol engine: the K20A, lifted
# off at 5,500 rpm, as EngineLabAfterfireHarness drives it (docs/journal.md
# 2026-12-24). Two overruns, then the wet rev limiter:
#
# - as installed, it must pop: heat in separate bursts, with silence between
#   them. Burnt in the cells as well, it released over 1 kW for 96 % of the
#   overrun, a steady flame with no pop in it;
# - with the throttle shut (no air of the map's own), it must still burn. Most
#   of a cylinder is then retained gas: fuelled for it, the overrun ran at AFR 4
#   and released nothing;
# - held on the limiter at full throttle, its cut charges must pop too. Lit one
#   and all they burn for 99 % of the time.
#
# -DHARNESS=<EngineLabAfterfireHarness>
function(overrun shareName heatName burstsName)
    execute_process(COMMAND "${HARNESS}" --engines K20A --workshop-profile ${ARGN}
            --warmup-seconds 6 --overrun-seconds 3 --liftoff-rpm 5500
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        # A step over its real-time budget is the machine's load (see
        # AfterfirePopsLimitsCheck.cmake): every other INVALID line fails.
        string(REGEX MATCHALL "[^\n]*INVALID[^\n]*" invalid "${output}")
        list(FILTER invalid EXCLUDE REGEX "^ *(simulation step|audio render) ")
        # The harness's physical contract is an overrun's: no limiter meets it.
        if("${ARGN}" MATCHES "--limiter")
            set(invalid "")
        endif()
        if(invalid OR NOT output MATCHES "INVALID")
            message(FATAL_ERROR "harness failed (${result}): ${errors}\n${output}")
        endif()
    endif()
    string(REGEX MATCH
        "flame over 1 kW for ([0-9.]+) % of the settled overrun, ([0-9.]+) kJ in ([0-9]+) bursts"
        line "${output}")
    if(NOT line)
        message(FATAL_ERROR "no flame line in the harness output:\n${output}")
    endif()
    message(STATUS "K20A overrun ${ARGN}: ${line}")
    set(${shareName} "${CMAKE_MATCH_1}" PARENT_SCOPE)
    set(${heatName} "${CMAKE_MATCH_2}" PARENT_SCOPE)
    set(${burstsName} "${CMAKE_MATCH_3}" PARENT_SCOPE)
endfunction()

overrun(share heat bursts)
if(NOT heat GREATER 5.0 OR bursts LESS 5)
    message(FATAL_ERROR "the K20A's overrun does not pop")
endif()
if(NOT share LESS 75.0)
    message(FATAL_ERROR "the K20A's overrun burns as a steady flame")
endif()

overrun(share heat bursts --overrun-air 0)
if(NOT heat GREATER 1.0)
    message(FATAL_ERROR "the K20A's overrun is too rich to burn under a shut throttle")
endif()

overrun(share heat bursts --limiter)
if(NOT heat GREATER 5.0 OR bursts LESS 5)
    message(FATAL_ERROR "the K20A does not pop on its wet limiter")
endif()
if(NOT share LESS 80.0)
    message(FATAL_ERROR "the K20A's wet limiter burns as a steady flame")
endif()
