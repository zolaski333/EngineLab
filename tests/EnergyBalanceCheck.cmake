# Runs one wide-open-throttle point of EngineLabDynoSweepHarness with
# --energy-balance and checks the ledger it writes: the six shares of the fuel
# (brake, friction, pumping, wall heat, exhaust, unburnt) must add up to the
# fuel within 1 %, from two independent integrals (the crank's torque and the
# chambers' p-dV), and the unburnt share must agree within 3 points with the
# fuel the cylinders actually sent into the exhaust. Without the instrument
# the harness refuses the flag and this fails.
#
# -DHARNESS=<exe> -DROOT=<source dir> -DOUT=<csv path>
execute_process(
    COMMAND "${HARNESS}" --catalog-root "${ROOT}" --filter K20A --step 50000
            --settle 1 --sample 1 --energy-balance "${OUT}"
    RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "harness failed (${result}): ${errors}")
endif()
file(STRINGS "${OUT}" lines)
list(LENGTH lines count)
if(count LESS 2)
    message(FATAL_ERROR "no energy-balance row in ${OUT}")
endif()
list(GET lines 0 header)
list(GET lines 1 row)
# The engine's name is quoted and holds no comma; split both on commas.
string(REPLACE "," ";" names "${header}")
string(REPLACE "," ";" values "${row}")
function(column name out)
    list(FIND names "${name}" index)
    if(index LESS 0)
        message(FATAL_ERROR "no column ${name}")
    endif()
    list(GET values ${index} value)
    set(${out} "${value}" PARENT_SCOPE)
endfunction()
column(share_sum sum)
column(share_unburnt unburnt)
column(exhaust_fuel_share exhaustFuel)
column(share_wall wall)
column(completeness completeness)
column(share_brake brake)
message(STATUS "share_sum ${sum}, unburnt ${unburnt}, exhaust fuel ${exhaustFuel}, "
               "wall ${wall}, completeness ${completeness}, brake ${brake}")
# CMake's math() is integer only: compare in units of 1e-4.
foreach(name sum unburnt exhaustFuel wall completeness brake)
    if(NOT "${${name}}" MATCHES "^-?[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR "${name} is not a number: ${${name}}")
    endif()
    string(REGEX REPLACE "^(-?)([0-9]+)\\.([0-9][0-9][0-9][0-9]).*$" "\\1\\2\\3" scaled "${${name}}")
    math(EXPR ${name}_e4 "${scaled}")
endforeach()
math(EXPR closure "${sum_e4} - 10000")
math(EXPR fuelGap "${unburnt_e4} - ${exhaustFuel_e4}")
if(closure GREATER 100 OR closure LESS -100)
    message(FATAL_ERROR "the shares add up to ${sum} of the fuel, not 1 +/- 0.01")
endif()
if(fuelGap GREATER 300 OR fuelGap LESS -300)
    message(FATAL_ERROR "unburnt ${unburnt} against ${exhaustFuel} of fuel sent to the exhaust")
endif()
if(wall_e4 LESS_EQUAL 0 OR completeness_e4 LESS_EQUAL 5000 OR completeness_e4 GREATER 10000
        OR brake_e4 LESS_EQUAL 1000)
    message(FATAL_ERROR "implausible ledger: wall ${wall}, completeness ${completeness}, brake ${brake}")
endif()

# The gas networks close too: every joule through the valves, out of the pipes,
# into the turbine and the walls is named to within 0.1 % of the fuel, and the
# cylinders' box to within 0.5 %. A leak of 2 % of the outflow must be seen, or
# the check checks nothing.
function(scaled_column text name out)
    string(REPLACE "," ";" values "${text}")
    list(FIND names "${name}" index)
    if(index LESS 0)
        message(FATAL_ERROR "no column ${name}")
    endif()
    list(GET values ${index} value)
    if(NOT "${value}" MATCHES "^-?[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR "${name} is not a number: ${value}")
    endif()
    # "-0.0053" -> -53: the leading zeros are cut, or math() reads octal.
    string(REGEX REPLACE "^(-?)([0-9]+)\\.([0-9][0-9][0-9][0-9]).*$" "\\1;\\2\\3" parts "${value}")
    string(REGEX MATCH "[0-9]+$" digits "${parts}")
    string(REGEX REPLACE "^0+([0-9])" "\\1" digits "${digits}")
    if("${value}" MATCHES "^-")
        math(EXPR digits "0 - ${digits}")
    endif()
    set(${out} ${digits} PARENT_SCOPE)
endfunction()
scaled_column("${row}" network_gap networkGap)
scaled_column("${row}" cyl_gap cylinderGap)
scaled_column("${row}" exh_from_cylinders exhaustIn)
message(STATUS "in 1e-4 of the fuel: networks' gap ${networkGap}, cylinders' gap ${cylinderGap}, into the exhaust ${exhaustIn}")
if(networkGap GREATER 10 OR networkGap LESS -10)
    message(FATAL_ERROR "the gas networks lose or make ${networkGap}e-4 of the fuel's energy")
endif()
if(cylinderGap GREATER 50 OR cylinderGap LESS -50)
    message(FATAL_ERROR "the cylinders lose or make ${cylinderGap}e-4 of the fuel's energy")
endif()
if(exhaustIn LESS_EQUAL 1000)
    message(FATAL_ERROR "no exhaust energy in the ledger")
endif()
execute_process(
    COMMAND "${HARNESS}" --catalog-root "${ROOT}" --filter K20A --step 50000
            --settle 1 --sample 1 --energy-balance "${OUT}.leak.csv" --energy-leak 0.02
    RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "harness with a leak failed (${result}): ${errors}")
endif()
file(STRINGS "${OUT}.leak.csv" lines)
list(GET lines 1 leakRow)
scaled_column("${leakRow}" network_gap leakGap)
message(STATUS "with 2 % of the outflow left out: ${leakGap}")
if(leakGap GREATER -30)
    message(FATAL_ERROR "a 2 % leak reads ${leakGap}e-4 of the fuel: the check is blind")
endif()
