function(convert path magic)
    set(out "${CMAKE_CURRENT_BINARY_DIR}/${path}")
    execute_process(COMMAND "${CLI}" "${INPUT}" --limit 12 ${ARGN} -o "${out}"
        RESULT_VARIABLE status OUTPUT_VARIABLE summary ERROR_VARIABLE progress)
    if(NOT status EQUAL 0 OR NOT summary MATCHES "([0-9]+) packets,")
        message(FATAL_ERROR "Conversion failed for ${path}\n${progress}\n${summary}")
    endif()
    set(packets "${CMAKE_MATCH_1}")
    set(stage decode)
    if("${ARGN}" MATCHES "--speaker-layout|--binaural")
        set(stage render)
    endif()
    set(finish "finalizing\n\\[done\\] 100[.]0% ${packets}/${packets}")
    if(NOT progress MATCHES "\\[${stage}\\] +0[.]0% 0/${packets} .*x realtime  ETA --" OR
       NOT progress MATCHES "\\[output\\] ${packets}/${packets} .*${finish} .*x realtime .*s elapsed" OR
       summary MATCHES "realtime")
        message(FATAL_ERROR "Incorrect progress for ${path}\n${progress}\n${summary}")
    endif()
    file(READ "${out}" raw LIMIT 4 HEX)
    string(HEX "${magic}" expected)
    if(NOT raw STREQUAL expected)
        message(FATAL_ERROR "Unexpected file signature in ${path}")
    endif()
endfunction()

convert("objects.wav" RIFF --objects)
convert("speakers.wav" RIFF --speaker-layout 7.1.4)
convert("programme.wav" RF64 --adm)
convert("programme.atmos" vers --damf)
file(READ "programme.atmos.audio" caf LIMIT 4 HEX)
file(READ "programme.atmos.metadata" events)
if(NOT caf STREQUAL "63616666" OR NOT events MATCHES "sampleRate: 48000"
   OR NOT events MATCHES "binauralRenderMode: undefined")
    message(FATAL_ERROR "Missing DAMF audio or static binaural mode")
endif()
if(MODEL)
    convert("headphones.wav" RIFF --binaural --personalized-headphone "${MODEL}")
endif()

execute_process(COMMAND "${CLI}" --speaker-layout 7.1.4 --dry-run "${INPUT}"
    OUTPUT_VARIABLE plan COMMAND_ERROR_IS_FATAL ANY)
if(NOT plan MATCHES "[.]7[.]1[.]4[.]wav")
    message(FATAL_ERROR "Incorrect speaker output path\n${plan}")
endif()
execute_process(COMMAND "${CLI}" "${INPUT}" --binaural --personalized-headphone --dry-run
    OUTPUT_VARIABLE plan COMMAND_ERROR_IS_FATAL ANY)
if(NOT plan MATCHES "[.]binaural[.]wav")
    message(FATAL_ERROR "Incorrect binaural output path\n${plan}")
endif()

set(short "${CMAKE_CURRENT_BINARY_DIR}/excerpt/int24.wav")
execute_process(COMMAND "${CLI}" --duration 0.05 --speaker-layout 7.1.4 --speaker-format int24
    --speaker-metadata-offset 0 --clip-action abort --gain-db -48 --quiet
    --speaker-output "${short}" "${INPUT}"
    OUTPUT_VARIABLE out ERROR_VARIABLE err COMMAND_ERROR_IS_FATAL ANY)
# WAVEFORMATEXTENSIBLE wBitsPerSample
file(READ "${short}" bits OFFSET 34 LIMIT 2 HEX)
if(NOT bits STREQUAL "1800" OR NOT "${out}${err}" STREQUAL "" OR EXISTS "${short}.spool.f32")
    message(FATAL_ERROR "Expected quiet 24-bit speaker output with no leftover spool\n${out}\n${err}")
endif()
if(MODEL)
    execute_process(COMMAND "${CLI}" --binaural --binaural-format float32 --rosella-filterbank 1
        --binaural-tail-threshold 1e-8 --binaural-tail-seconds 5 --personalized-headphone "${MODEL}"
        --quiet --limit 12 --binaural-output "explicit.wav" "${INPUT}" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files headphones.wav explicit.wav
        COMMAND_ERROR_IS_FATAL ANY)
endif()
