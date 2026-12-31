execute_process(COMMAND "${CLI}" "${INPUT}" --inspect --limit 12 --progress-every 2
    OUTPUT_VARIABLE summary ERROR_VARIABLE progress COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CLI}" "${INPUT}" --inspect --limit 12 --no-progress
    OUTPUT_VARIABLE quiet_summary ERROR_VARIABLE quiet_log COMMAND_ERROR_IS_FATAL ANY)
if(NOT quiet_log STREQUAL "" OR NOT quiet_summary STREQUAL summary)
    message(FATAL_ERROR "Progress changed the inspection report or leaked to stderr when disabled")
endif()
if(NOT summary MATCHES "([0-9]+) packets,")
    message(FATAL_ERROR "Missing packet count\n${summary}")
endif()
set(total "${CMAKE_MATCH_1}")
if(NOT progress MATCHES "\\[decode\\] +0[.]0% 0/${total} " OR
   NOT progress MATCHES "\\[done\\] 100[.]0% ${total}/${total} " OR
   progress MATCHES "\\[output\\]|\r")
    message(FATAL_ERROR "Incorrect redirected progress\n${progress}")
endif()

# A read can cross a reporting boundary during pre-roll, and one packet
# may deliver more than one object frame. Report each interval only once.
string(REGEX MATCHALL "\\[decode\\][^\n]+" updates "${progress}")
set(previous -1)
foreach(line IN LISTS updates)
    if(NOT line MATCHES " ([0-9]+)/${total} +[0-9.]+x realtime +ETA ")
        message(FATAL_ERROR "Missing packet count, speed or ETA in ${line}")
    endif()
    math(EXPR interval "${CMAKE_MATCH_1} / 2")
    if(interval LESS_EQUAL previous OR CMAKE_MATCH_1 GREATER_EQUAL total)
        message(FATAL_ERROR "Out-of-order or duplicate interval\n${progress}")
    endif()
    set(previous "${interval}")
endforeach()
if(INPUT MATCHES "[.]ac4$" AND total EQUAL 12 AND previous LESS 5)
    message(FATAL_ERROR "Missing periodic progress\n${progress}")
endif()

function(expect_failure reason)
    execute_process(COMMAND "${CLI}" "${INPUT}" ${ARGN}
        RESULT_VARIABLE status ERROR_VARIABLE log)
    if(status EQUAL 0 OR NOT log MATCHES "${reason}" OR log MATCHES "\\[done\\]|100[.]0%")
        message(FATAL_ERROR "Expected failure without completion\n${log}")
    endif()
endfunction()
expect_failure("positive progress interval" --inspect --progress-every 0)
expect_failure("conflicts" --inspect --no-progress --progress-every 1)
expect_failure("layout" --speaker-layout invalid -o invalid-layout.wav)
