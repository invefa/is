function(compare_backends label source)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/c-backend-${label}.c")
    set(binary "${CMAKE_CURRENT_BINARY_DIR}/c-backend-${label}${EXE_SUFFIX}")
    execute_process(COMMAND "${PROGRAM}" --emit-c -o "${output}" "${source}"
        RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "C emission failed: ${error}")
    endif()
    execute_process(COMMAND "${CC}" -x c -std=c11 -O2 "${output}" -o "${binary}" -lm
        RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "Generated C failed to compile: ${error}")
    endif()
    execute_process(COMMAND "${PROGRAM}" --run "${source}"
        RESULT_VARIABLE vm_status OUTPUT_VARIABLE expected ERROR_VARIABLE vm_error)
    execute_process(COMMAND "${binary}" RESULT_VARIABLE c_status OUTPUT_VARIABLE actual ERROR_VARIABLE c_error)
    if(NOT vm_status EQUAL 0 OR NOT c_status EQUAL 0 OR NOT actual STREQUAL expected)
        message(FATAL_ERROR "Backend mismatch: VM [${expected}${vm_error}], C [${actual}${c_error}]")
    endif()
endfunction()
compare_backends(routes "${CMAKE_CURRENT_LIST_DIR}/../../examples/library/route_costs.iss")
compare_backends(signals "${CMAKE_CURRENT_LIST_DIR}/../../examples/library/signal_totals.iss")
set(scalar "${CMAKE_CURRENT_BINARY_DIR}/c-backend-scalar.iss")
file(WRITE "${scalar}" [=[
fn apply(f: fn(i32):i32, x:i32):i32 => f(x);
fn twice(x:i32):i32 => x * 2;
assert(apply(twice, 21) == 42);
assert(1.5f64 * 2.0f64 == 3.0f64);
assert((-128i8 >> 2u8) == -32i8);
assert((7u16 xor 3u16) == 4u16);
let a = [10, 20, 22];
let rest = a[1..];
assert(rest.len == 2usize);
(rest[0] + rest[1], true, "snow \n", 'x')
]=])
compare_backends(scalar "${scalar}")
file(WRITE "${scalar}" "union U { x: i32, y: u32 }; let z = U{x: 42}; z.x\n")
execute_process(COMMAND "${PROGRAM}" --emit-c "${scalar}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT status EQUAL 1 OR NOT output STREQUAL "" OR NOT error MATCHES "C backend does not support union storage")
    message(FATAL_ERROR "Expected clear C backend diagnostic: ${output}${error}")
endif()
