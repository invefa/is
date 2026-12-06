add_test(NAME primitives COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/compiler/primitives.cmake)
add_test(NAME c_backend COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=$<TARGET_FILE:isc> -DCC=${CMAKE_CXX_COMPILER} -DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}
  -P ${CMAKE_CURRENT_SOURCE_DIR}/compiler/c_backend.cmake)
add_test(NAME vm_execution COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/vm/execution.cmake)
add_test(NAME isprim COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/compiler/isprim.cmake)
add_test(NAME isprim_readable COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=$<TARGET_FILE:isc> -DSUGAR=readable -P ${CMAKE_CURRENT_SOURCE_DIR}/compiler/isprim.cmake)
add_test(NAME examples COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/examples/run.cmake)
add_test(NAME compiler_controls COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/compiler/controls.cmake)
add_test(NAME comptime_controls COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/compiler/comptime_loops.cmake)
add_test(NAME modules COMMAND ${CMAKE_COMMAND}
  -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/compiler/modules.cmake)
foreach(case IN ITEMS bindings calls captures categories composite comptime_loops control enum_regions literal_spans_calls lexical_dsl modules operators patterns staging sums unicode)
  add_test(NAME language_${case} COMMAND isc --run
    ${CMAKE_CURRENT_SOURCE_DIR}/language/${case}.iss)
endforeach()
add_executable(utf8_test lexer/utf8.cpp)
target_link_libraries(utf8_test PRIVATE islang_compiler)
add_test(NAME utf8_source COMMAND utf8_test)
add_executable(stage_test compiler/stages.cpp)
target_link_libraries(stage_test PRIVATE islang_compiler)
add_test(NAME compiler_stages COMMAND stage_test)
add_executable(vm_frame_test vm/frame.cpp)
target_link_libraries(vm_frame_test PRIVATE islang_compiler)
add_test(NAME vm_frame COMMAND vm_frame_test)


find_program(ISLANG_NODE NAMES node)
if(ISLANG_NODE)
  execute_process(COMMAND "${ISLANG_NODE}" -p process.versions.node OUTPUT_VARIABLE ISLANG_NODE_VERSION
    OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(ISLANG_NODE_VERSION VERSION_GREATER_EQUAL 18)
    add_test(NAME language_server COMMAND ${CMAKE_COMMAND} -E env
      ISLANG_COMPILER=$<TARGET_FILE:isc> ${ISLANG_NODE} --test
      ${CMAKE_CURRENT_SOURCE_DIR}/../editors/lsp/server.test.js)
  endif()
endif()
