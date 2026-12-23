# Starts the program from folders whose names Windows' code page can and cannot
# spell, from that folder and from another one, and reads what it found there
# (`--startup-report`). The catalogue holds one engine under a name of its own,
# so the build tree's catalogue cannot stand in for the folder's.
# -DROOT=<source dir> -DAPP=<EngineLab.exe> -DWORK=<scratch dir>
set(engine "Accent Probe")
file(REMOVE_RECURSE "${WORK}")
file(READ "${ROOT}/engines/03_gm_ls3_like.engine.yaml" yaml)
string(REGEX REPLACE "\n  name: [^\n]*" "\n  name: ${engine}" yaml "${yaml}")
string(REGEX REPLACE "\n( *)cylinder_ids:" "\n\\1impulse_response: assets/ir/exhaust_street.wav\n\\1cylinder_ids:" yaml "${yaml}")
set(failed "")
foreach(name IN ITEMS "plain" "Zoé" "OmegaΩ")
    set(folder "${WORK}/${name}")
    file(MAKE_DIRECTORY "${folder}/engines")
    file(COPY "${APP}" "${ROOT}/parts" "${ROOT}/assets" DESTINATION "${folder}")
    file(WRITE "${folder}/engines/probe.engine.yaml" "${yaml}")
    get_filename_component(program "${APP}" NAME)
    foreach(start IN ITEMS "${folder}" "${WORK}")
        set(report "${WORK}/report.txt")
        file(REMOVE "${report}")
        execute_process(COMMAND "${folder}/${program}" --startup-report "${report}"
            WORKING_DIRECTORY "${start}" RESULT_VARIABLE code TIMEOUT 30)
        set(text "")
        if(EXISTS "${report}")
            file(READ "${report}" text)
        endif()
        message(STATUS "${name} from ${start}: exit ${code}\n${text}")
        if(NOT code EQUAL 0 OR NOT text MATCHES "engine=${engine}[\r\n]"
           OR NOT text MATCHES "version=${VERSION}[\r\n]"
           OR NOT text MATCHES "impulse_response=IR 1/1 loaded" OR text MATCHES "accuracy_rows=0")
            list(APPEND failed "${name} from ${start} (exit ${code})")
        endif()
    endforeach()
endforeach()
file(REMOVE_RECURSE "${WORK}")
if(failed)
    message(FATAL_ERROR "not started from its own folder: ${failed}")
endif()
