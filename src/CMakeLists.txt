set(kinds_module "${CMAKE_CURRENT_SOURCE_DIR}/../lib/kinds.is")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${kinds_module}")
file(READ "${kinds_module}" ISLANG_KINDS_SOURCE)
set(prelude_module "${CMAKE_CURRENT_SOURCE_DIR}/../lib/prelude.is")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${prelude_module}")
file(READ "${prelude_module}" ISLANG_PRELUDE_SOURCE)
configure_file(compiler/semantic/kinds_source.hpp.in kinds_source.hpp @ONLY)

add_library(islang_compiler STATIC
  base/number.cpp

  compiler/compiler.cpp
  compiler/check.cpp
  compiler/compctx.cpp

  compiler/source/sources.cpp
  compiler/source/parse_cache.cpp

  compiler/lexer/lexer.cpp
  compiler/lexer/location.cpp

  compiler/parser/array.cpp
  compiler/parser/binding.cpp
  compiler/parser/braced_init.cpp
  compiler/parser/calls.cpp
  compiler/parser/concept.cpp
  compiler/parser/control.cpp
  compiler/parser/directive.cpp
  compiler/parser/enum.cpp
  compiler/parser/expression.cpp
  compiler/parser/fn.cpp
  compiler/parser/form.cpp
  compiler/parser/parser.cpp
  compiler/parser/path.cpp
  compiler/parser/patt.cpp
  compiler/parser/space.cpp
  compiler/parser/struct.cpp
  compiler/parser/tuple.cpp

  compiler/semantic/captures.cpp
  compiler/semantic/kind.cpp
  compiler/semantic/lexical_scope.cpp
  compiler/semantic/patt.cpp

  compiler/semantic/elab/array.cpp
  compiler/semantic/elab/assignment.cpp
  compiler/semantic/elab/binding.cpp
  compiler/semantic/elab/comptime.cpp
  compiler/semantic/elab/concept.cpp
  compiler/semantic/elab/constexpr.cpp
  compiler/semantic/elab/constraint.cpp
  compiler/semantic/elab/constscope.cpp
  compiler/semantic/elab/control.cpp
  compiler/semantic/elab/dot.cpp
  compiler/semantic/elab/elaborate.cpp
  compiler/semantic/elab/enum.cpp
  compiler/semantic/elab/expr.cpp
  compiler/semantic/elab/fn.cpp
  compiler/semantic/elab/form.cpp
  compiler/semantic/elab/lexical_pattern.cpp
  compiler/semantic/elab/instance_init.cpp
  compiler/semantic/elab/linkage.cpp
  compiler/semantic/elab/literal.cpp
  compiler/semantic/elab/match.cpp
  compiler/semantic/elab/mod.cpp
  compiler/semantic/elab/name.cpp
  compiler/semantic/elab/path.cpp
  compiler/semantic/elab/patt.cpp
  compiler/semantic/elab/patt_match.cpp
  compiler/semantic/elab/pointer.cpp
  compiler/semantic/elab/region.cpp
  compiler/semantic/elab/scope.cpp
  compiler/semantic/elab/slice.cpp
  compiler/semantic/elab/space.cpp
  compiler/semantic/elab/struct.cpp
  compiler/semantic/elab/sum.cpp
  compiler/semantic/elab/tuple.cpp
  compiler/semantic/elab/type.cpp
  compiler/semantic/elab/union.cpp
  compiler/semantic/elab/value.cpp

  compiler/semantic/eval/eval.cpp

  compiler/isprim/isprim.cpp

  compiler/analysis/analysis.cpp
  compiler/analysis/product.cpp
  compiler/analysis/semantics.cpp
  compiler/analysis/source.cpp
  compiler/analysis/syntax.cpp

  compiler/project/project.cpp
  compiler/project/lifetimes.cpp
  compiler/isvm/representation.cpp

  compiler/codegen/c_stack.cpp
  compiler/codegen/native_c/control.cpp
  compiler/codegen/native_c/expressions.cpp
  compiler/codegen/native_c/native_c.cpp
  compiler/codegen/native_c/program.cpp
  compiler/codegen/native_c/runtime.cpp
  compiler/codegen/native_c/storage.cpp
  compiler/codegen/native_c/types.cpp
  compiler/codegen/isvm.cpp

  report/diag.cpp

  string/utf8.cpp

  vm/storage.cpp
  vm/vm.cpp)
target_include_directories(islang_compiler PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(islang_compiler PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_compile_features(islang_compiler PUBLIC cxx_std_20)
if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  target_compile_options(islang_compiler PRIVATE -Wa,-mbig-obj)
endif()
