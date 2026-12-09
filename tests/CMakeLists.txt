function(add_script_test name script)
  set(work_dir "${CMAKE_CURRENT_BINARY_DIR}/${name}")
  file(MAKE_DIRECTORY "${work_dir}")
  add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} ${ARGN}
    -DPROGRAM=$<TARGET_FILE:isc> -P "${CMAKE_CURRENT_SOURCE_DIR}/${script}"
    WORKING_DIRECTORY "${work_dir}")
endfunction()

add_script_test(primitives compiler/primitives.cmake)
add_script_test(c_backend compiler/c_backend.cmake
  -DCC=${CMAKE_CXX_COMPILER} -DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX})
add_script_test(vm_execution vm/execution.cmake)
add_script_test(isprim compiler/isprim.cmake)
add_script_test(isprim_readable compiler/isprim.cmake -DSUGAR=readable)
add_script_test(examples examples/run.cmake)
add_script_test(compiler_controls compiler/controls.cmake)
add_script_test(comptime_controls compiler/comptime_loops.cmake)
add_script_test(modules compiler/modules.cmake)
foreach(case IN ITEMS bindings calls callable_dispatch captures categories composite comptime_loops control defer dispatch enum_regions intrinsics literal_spans_calls lexical_dsl modules operators patterns staging sums unicode)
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
