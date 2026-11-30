include("${CMAKE_CURRENT_LIST_DIR}/../examples/sources.cmake")
if(NOT DEFINED SUGAR)
  set(SUGAR strict)
endif()
set(case_dir "${CMAKE_CURRENT_BINARY_DIR}/isprim_tests_${SUGAR}")
file(COPY "${repo}/lib" DESTINATION "${case_dir}")
file(GLOB language_sources "${repo}/tests/language/*.iss")
set(scripts ${example_sources} ${language_sources})

foreach(source IN LISTS scripts)
  # Preserve the source-relative location so that imports resolve after emission.
  file(RELATIVE_PATH name "${repo}" "${source}")
  string(REGEX REPLACE "\\.is[sp]$" ".isp" primitive "${name}")
  set(out "${case_dir}/${primitive}")
  get_filename_component(folder "${out}" DIRECTORY)
  file(MAKE_DIRECTORY "${folder}")
  execute_process(COMMAND "${PROGRAM}" --emit-prim --sugar "${SUGAR}" -o "${out}" "${source}"
    RESULT_VARIABLE status ERROR_VARIABLE error)
  if(NOT status EQUAL 0)
    message(FATAL_ERROR "${name}: isprim emission failed (${status}): ${error}")
  endif()
  execute_process(COMMAND "${PROGRAM}" --run "${out}"
    RESULT_VARIABLE status OUTPUT_VARIABLE result ERROR_VARIABLE error)
  if(NOT status EQUAL 0 OR NOT result STREQUAL "()\n")
    message(FATAL_ERROR "${name}: emitted isprim was expected to pass all assertions: ${result}${error}")
  endif()
endforeach()

file(WRITE "${case_dir}/entry.is" "fn main() { 42 }")
execute_process(COMMAND "${PROGRAM}" --emit-prim --sugar "${SUGAR}" -o "${case_dir}/entry.isp" "${case_dir}/entry.is"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "module isprim emission failed: ${error}")
endif()
execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/entry.isp"
  RESULT_VARIABLE status OUTPUT_VARIABLE result ERROR_VARIABLE error)
if(NOT status EQUAL 0 OR NOT result STREQUAL "42\n")
  message(FATAL_ERROR "emitted module lost its entry semantics: ${result}${error}")
endif()

if(NOT SUGAR STREQUAL "strict")
  return()
endif()

file(READ "${case_dir}/examples/basics/bindings.isp" bindings)
if(NOT bindings MATCHES "use value: ::Kinds::Region = let:i32 = 42i32;")
  message(FATAL_ERROR "named let did not emit the region constraint")
endif()

file(READ "${case_dir}/tests/language/bindings.isp" constrained)
if(NOT constrained MATCHES "use alias: ::Kinds::Region = number;" OR
   NOT constrained MATCHES "use alias:i64 = alias;")
  message(FATAL_ERROR "binding constraints must emit the term directly after ':'")
endif()

if(constrained MATCHES "[ ]in[ ]" OR NOT constrained MATCHES "done:@__exit")
  message(FATAL_ERROR "scoped bindings must expand and preserve the outer done target")
endif()

file(READ "${case_dir}/tests/language/composite.isp" qualified)
foreach(expected IN ITEMS "_.Point::horizontal" ".Point::x" "imported.Types::Remote::value"
                          "named.FromPrimitive::x" "anonymous._::unique")
  string(FIND "${qualified}" "${expected}" position)
  if(position EQUAL -1)
    message(FATAL_ERROR "missing expected field selector in isprim: ${expected}")
  endif()
endforeach()

file(READ "${case_dir}/tests/language/staging.isp" staging)
foreach(expected IN ITEMS "use Scaled = const {" "use Folded: ::Kinds::Literal = const {"
                          "use first = 20i32;" "use second = first + 22i32;"
                          "use left = 20i32;" "use right = left + 22i32;" "done x = x + 22i32")
  string(FIND "${staging}" "${expected}" position)
  if(position EQUAL -1)
    message(FATAL_ERROR "missing compile-time primitive: ${expected}")
  endif()
endforeach()

file(READ "${case_dir}/tests/language/control.isp" labels)
if(NOT labels MATCHES "use numbered[^\n]*@__exit1" OR NOT labels MATCHES "use inner[^\n]*@__exit2")
  message(FATAL_ERROR "generated labels must avoid source labels and follow target order")
endif()

file(READ "${case_dir}/tests/language/patterns.isp" patterns)
if(NOT patterns MATCHES "pattern [(]_: i32 as a, _: i32 as b[)]" OR
   NOT patterns MATCHES "R.*got[(][(]_ as n, true[)][)]")
  message(FATAL_ERROR "isprim must expand constrained captures and enum payload patterns")
endif()

file(READ "${case_dir}/tests/language/calls.isp" calls)
if(NOT calls MATCHES "combine[(]4i32[)][(]2i32[)]" OR
   NOT calls MATCHES "CombineValues<4i32><2i32>" OR
   NOT calls MATCHES "Kinds::Form => form<B: ::Kinds::Literal>")
  message(FATAL_ERROR "grouped declarations and calls must emit nested fn and form primitives")
endif()
