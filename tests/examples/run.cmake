include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")

if(NOT example_sources)
  message(FATAL_ERROR "No runnable islang examples found")
endif()
foreach(source IN LISTS example_sources)
  execute_process(COMMAND "${PROGRAM}" --run "${source}"
    RESULT_VARIABLE status OUTPUT_VARIABLE result ERROR_VARIABLE error)
  if(NOT status EQUAL 0 OR NOT result STREQUAL "()\n" OR NOT error STREQUAL "")
    message(FATAL_ERROR "${source}: expected assertions to pass: ${result}${error}")
  endif()
endforeach()

function(check_diagnostic name expected)
  execute_process(COMMAND "${PROGRAM}" --run "${repo}/examples/diagnostics/${name}.iss"
    RESULT_VARIABLE status OUTPUT_VARIABLE result ERROR_VARIABLE error)
  string(FIND "${error}" "${expected}" position)
  if(NOT status EQUAL 1 OR position LESS 0)
    message(FATAL_ERROR "${name}: expected diagnostic '${expected}': ${result}${error}")
  endif()
endfunction()

check_diagnostic(assertion_failed "assertion failed")
check_diagnostic(comptime_fn "fn calls are only allowed at runtime")
check_diagnostic(immutable_field_write "cannot modify immutable region")
check_diagnostic(nested_const_equality "expected a compile-time constant")
check_diagnostic(pointer_indirect_call "cannot prove pointer lifetimes at an indirect call")
check_diagnostic(pointer_closure_capture "closure cannot capture a region containing ordinary pointers")
