set(kinds_module "${CMAKE_CURRENT_SOURCE_DIR}/../lib/kinds.is")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${kinds_module}")
file(READ "${kinds_module}" ISLANG_KINDS_SOURCE)
configure_file(compiler/semantic/kinds_source.hpp.in kinds_source.hpp @ONLY)

add_library(islang_compiler STATIC
  base/number.cpp

  compiler/compiler.cpp
  compiler/check.cpp
  compiler/compctx.cpp

  compiler/source/sources.cpp

  compiler/lexer/lexer.cpp
  compiler/lexer/location.cpp

  compiler/parser/parser.cpp
  compiler/parser/binding.cpp
  compiler/parser/calls.cpp
  compiler/parser/composite.cpp
  compiler/parser/control.cpp
  compiler/parser/directive.cpp
  compiler/parser/expression.cpp
  compiler/parser/path.cpp
  compiler/parser/pattern.cpp

  compiler/semantic/captures.cpp
  compiler/semantic/kind.cpp
  compiler/semantic/pattern.cpp
  compiler/semantic/scope.cpp

  compiler/semantic/elab/elaborate.cpp
  compiler/semantic/elab/construction.cpp
  compiler/semantic/elab/dot.cpp
  compiler/semantic/elab/enum.cpp
  compiler/semantic/elab/expression.cpp
  compiler/semantic/elab/fn.cpp
  compiler/semantic/elab/form.cpp
  compiler/semantic/elab/linkage.cpp
  compiler/semantic/elab/pattern.cpp
  compiler/semantic/elab/space.cpp
  compiler/semantic/elab/storage.cpp
  compiler/semantic/elab/sum.cpp
  compiler/semantic/elab/type.cpp

  compiler/semantic/eval/eval.cpp

  compiler/isprim/isprim.cpp

  compiler/analysis/analysis.cpp
  compiler/analysis/product.cpp
  compiler/analysis/semantics.cpp
  compiler/analysis/source.cpp
  compiler/analysis/syntax.cpp

  compiler/project/project.cpp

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
