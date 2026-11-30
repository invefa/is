cmake_minimum_required(VERSION 3.16)
project(islang LANGUAGES CXX)
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  message(FATAL_ERROR "islang requires GCC. Configure with cmake --preset gcc.")
endif()
add_compile_options(-fno-exceptions)
set(CMAKE_CXX_EXTENSIONS OFF)
add_library(islang_compiler STATIC
  src/base/number.cpp
  src/compiler/analysis/analysis.cpp
  src/compiler/analysis/semantics.cpp
  src/compiler/analysis/source.cpp
  src/compiler/analysis/product.cpp
  src/compiler/analysis/syntax.cpp
  src/compiler/compiler.cpp
  src/compiler/compctx.cpp
  src/compiler/lexer/lexer.cpp
  src/compiler/lexer/location.cpp
  src/compiler/parser/isprim.cpp
  src/compiler/parser/parser.cpp
  src/compiler/source/sources.cpp
  src/compiler/semantic/elaborate.cpp
  src/compiler/semantic/eval.cpp
  src/compiler/semantic/enum.cpp
  src/compiler/semantic/construction.cpp
  src/compiler/semantic/dot.cpp
  src/compiler/semantic/expression.cpp
  src/compiler/semantic/form.cpp
  src/compiler/semantic/fn.cpp
  src/compiler/semantic/scope.cpp
  src/compiler/semantic/space.cpp
  src/compiler/semantic/storage.cpp
  src/compiler/semantic/type.cpp
  src/compiler/semantic/captures.cpp
  src/compiler/semantic/linkage.cpp
  src/compiler/project/project.cpp
  src/compiler/codegen/isvm.cpp
  src/report/diag.cpp
  src/string/utf8.cpp
  src/vm/storage.cpp
  src/vm/vm.cpp)
target_include_directories(islang_compiler PUBLIC src)
target_compile_features(islang_compiler PUBLIC cxx_std_20)
add_executable(isc src/driver/main.cpp)
target_link_libraries(isc PRIVATE islang_compiler)
if(MINGW)
  # The terminal's PATH can contain DLLs from a different MinGW installation.
  target_link_options(isc PRIVATE -static -municode)
endif()
include(CTest)
if(BUILD_TESTING)
  add_test(NAME primitives COMMAND ${CMAKE_COMMAND}
    -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compiler/primitives.cmake)
  add_test(NAME vm_execution COMMAND ${CMAKE_COMMAND}
    -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/vm/execution.cmake)
  add_test(NAME isprim COMMAND ${CMAKE_COMMAND}
    -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compiler/isprim.cmake)
  add_test(NAME compiler_controls COMMAND ${CMAKE_COMMAND}
    -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compiler/controls.cmake)
  add_test(NAME modules COMMAND ${CMAKE_COMMAND}
    -DPROGRAM=$<TARGET_FILE:isc> -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compiler/modules.cmake)
  foreach(case IN ITEMS bindings calls captures composite control modules operators staging unicode)
    add_test(NAME language_${case} COMMAND isc --run
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/language/${case}.iss)
  endforeach()
  add_executable(utf8_test tests/lexer/utf8.cpp)
  target_link_libraries(utf8_test PRIVATE islang_compiler)
  add_test(NAME utf8_source COMMAND utf8_test)
  add_executable(stage_test tests/compiler/stages.cpp)
  target_link_libraries(stage_test PRIVATE islang_compiler)
  add_test(NAME compiler_stages COMMAND stage_test)
  add_executable(vm_frame_test tests/vm/frame.cpp)
  target_link_libraries(vm_frame_test PRIVATE islang_compiler)
  add_test(NAME vm_frame COMMAND vm_frame_test)
endif()
