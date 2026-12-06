set(source "${CMAKE_CURRENT_LIST_DIR}/../language/comptime_loops.iss")
set(primitive "${CMAKE_CURRENT_BINARY_DIR}/comptime-loops.isp")
execute_process(COMMAND "${PROGRAM}" --emit-prim -o "${primitive}" "${source}"
    RESULT_VARIABLE result ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Primitive output failed: ${error}")
endif()
execute_process(COMMAND "${PROGRAM}" --run "${primitive}"
    RESULT_VARIABLE result ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Primitive execution failed: ${error}")
endif()

set(exceeded "${CMAKE_CURRENT_BINARY_DIR}/comptime-loop-limit.iss")
file(WRITE "${exceeded}" "#comptime_loop_limit(5)\nconst loop {};\n")
execute_process(COMMAND "${PROGRAM}" --run --comptime-loop-limit 2 "${exceeded}"
    RESULT_VARIABLE result ERROR_VARIABLE error)
if(NOT result EQUAL 1 OR NOT error MATCHES "local compile-time loop limit 5 exceeds global limit 2"
    OR NOT error MATCHES "compile-time loop exceeded its iteration limit of 2")
    message(FATAL_ERROR "Expected a local-limit warning and global-limit error: ${error}")
endif()

file(WRITE "${exceeded}" "const loop { break; };\n")
execute_process(COMMAND "${PROGRAM}" --run --comptime-loop-limit 1 "${exceeded}"
    RESULT_VARIABLE result ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "A loop may break on its last permitted iteration: ${error}")
endif()

file(WRITE "${exceeded}" "{\n#[comptime_loop_limit(0)]\nuse A = const while false {};\n    ()\n};\nuse B = const loop { break; };\n")
execute_process(COMMAND "${PROGRAM}" --run --comptime-loop-limit 1 "${exceeded}"
    RESULT_VARIABLE result ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "A local loop limit escaped its scope: ${error}")
endif()
