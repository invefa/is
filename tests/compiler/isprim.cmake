include("${CMAKE_CURRENT_LIST_DIR}/../examples/sources.cmake")
if(NOT DEFINED SUGAR)
  set(SUGAR strict)
endif()
set(case_dir "${CMAKE_CURRENT_BINARY_DIR}/isprim_tests_${SUGAR}")
file(COPY "${repo}/lib" DESTINATION "${case_dir}")
file(COPY "${repo}/examples" DESTINATION "${case_dir}" FILES_MATCHING PATTERN "*.is")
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

file(WRITE "${case_dir}/scoped_form.is" [=[
pub form IsIt<T: ::Kinds::Type> => use Alias = T in concept { Alias <=> T };
pub form Identity<T: ::Kinds::Type> => use Alias = T in Alias;
pub form Relay<T: patt _> => use Alias = T in Alias;
pub form Select<T: patt _> => use Alias = T in Alias::Member;
pub form RuntimePair<N: const> => let x = N in x + x;
pub form RuntimeExit<N: const> => let x = N in done x + x;
pub form Make<T: type> => T{42};
pub form MakeNamed<T: type> => T{value: 42};
]=])
execute_process(COMMAND "${PROGRAM}" --emit-prim --sugar "${SUGAR}"
  -o "${case_dir}/scoped_form.isp" "${case_dir}/scoped_form.is"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "unapplied scoped forms could not be emitted: ${error}")
endif()
# Module imports resolve .is files. The emitted header still enables isprim checking.
configure_file("${case_dir}/scoped_form.isp" "${case_dir}/scoped_form_primitive.is" COPYONLY)
file(WRITE "${case_dir}/scoped_form_consumer.iss" [=[
use M = mod scoped_form_primitive;
assert_const<M::IsIt<i32>!>;
assert_const<const M::Identity<i32> == i32>;
assert_const<const M::Relay<i32> == i32>;
space Input { pub use Member = i32; }
assert_const<const M::Select<Input> == i32>;
assert(M::RuntimePair<21> == 42);
assert(M::RuntimeExit<21> == 42);
struct Sample { pub value: i32 };
struct Other { pub other: i32 };
assert(M::Make<Sample>.value == 42 && M::Make<Other>.other == 42);
assert(M::MakeNamed<Sample>.value == 42);
]=])
execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/scoped_form_consumer.iss"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "emitted scoped forms lost their comptime result: ${error}")
endif()

file(WRITE "${case_dir}/enum_factory.is" [=[
pub enum Reading { empty, number(i32) }
pub form Make<> => Reading::number(42);
]=])
execute_process(COMMAND "${PROGRAM}" --emit-prim --sugar "${SUGAR}"
  -o "${case_dir}/enum_factory_core.isp" "${case_dir}/enum_factory.is"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "enum factory emission failed: ${error}")
endif()
configure_file("${case_dir}/enum_factory_core.isp" "${case_dir}/enum_factory_core.is" COPYONLY)
file(WRITE "${case_dir}/enum_factory_consumer.iss" [=[
use mod enum_factory_core;
assert(match enum_factory_core::Make<> { number(as n) => n, empty => 0 } == 42);
]=])
execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/enum_factory_consumer.iss"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "emitted unapplied enum factory failed on import: ${error}")
endif()

file(WRITE "${case_dir}/legacy_capture.iss" [=[
enum E { payload(i32) }
assert(match E::payload(42) { payload(n) => n } == 42);
]=])
execute_process(COMMAND "${PROGRAM}" --emit-prim --sugar "${SUGAR}"
  -o "${case_dir}/legacy_capture.isp" "${case_dir}/legacy_capture.iss"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0 OR NOT error MATCHES "warning: bare variant payload capture is deprecated; write 'as n'")
  message(FATAL_ERROR "expected a migration warning for legacy capture: ${error}")
endif()
file(READ "${case_dir}/legacy_capture.isp" legacy_capture)
if(NOT legacy_capture MATCHES "payload[(](_ )?as n(: _)?[)]")
  message(FATAL_ERROR "isprim did not expand the legacy variant capture")
endif()
execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/legacy_capture.isp"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0 OR NOT error STREQUAL "")
  message(FATAL_ERROR "lowered variant capture should run without a migration warning: ${error}")
endif()

file(WRITE "${case_dir}/capture_options.iss" "use patt 42i32 as exact = 42i32;")
execute_process(COMMAND "${PROGRAM}" --emit-prim --sugar pattern_capture_omission
  "${case_dir}/capture_options.iss" RESULT_VARIABLE status OUTPUT_VARIABLE exact_capture)
if(NOT status EQUAL 0 OR exact_capture MATCHES "#sugar" OR
   NOT exact_capture MATCHES "42i32 as exact")
  message(FATAL_ERROR "an exact capture should not emit an unused sugar directive")
endif()
file(WRITE "${case_dir}/capture_options.iss" "use patt as value: i32 = 42i32;")
execute_process(COMMAND "${PROGRAM}" --emit-prim --sugar pattern_capture_omission
  "${case_dir}/capture_options.iss" RESULT_VARIABLE status OUTPUT_VARIABLE short_capture)
if(NOT status EQUAL 0 OR NOT short_capture MATCHES "#sugar.*pattern_capture_omission" OR
   NOT short_capture MATCHES "as value: i32")
  message(FATAL_ERROR "expected enabled capture shorthand with its emitted directive")
endif()

if(NOT SUGAR STREQUAL "strict")
  return()
endif()

file(WRITE "${case_dir}/positional_fields.iss" [=[
struct Sample { value: i32, ready: bool = true }
let mut order = 0;
fn mark(n: i32): i32 { order = order * 10 + n; n }
let mixed = Sample{mark(1), ready: mark(2) == 2};
let inferred: Sample = _{20};
enum Result { some(Sample) }
assert(match Result::some(22, false) { some(as s) => s.value + inferred.value } == 42);
assert(mixed.ready && inferred.ready && order == 12);

struct Pair { first: i32, second: i32 }
struct Outer { inner: Pair }
use Partial = Pair{20};
let through_binding = Partial;
through_binding.second = 22;
assert(through_binding.first + through_binding.second == 42);
let nested = Outer{Pair{20}};
nested.inner.second = 22;
assert(nested.inner.first + nested.inner.second == 42);
]=])
execute_process(COMMAND "${PROGRAM}" --emit-prim -o "${case_dir}/positional_fields.isp"
  "${case_dir}/positional_fields.iss" RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "positional field lowering failed: ${error}")
endif()
file(READ "${case_dir}/positional_fields.isp" positional_fields)
foreach(expected IN ITEMS "_.Sample::value = mark(1i32);" "_.Sample::ready = mark(2i32)"
                          "_.Sample::value = 20i32;" "_.Sample::value = 22i32;")
  string(FIND "${positional_fields}" "${expected}" position)
  if(position EQUAL -1)
    message(FATAL_ERROR "missing an explicit field assignment: ${expected}")
  endif()
endforeach()
if(positional_fields MATCHES "#sugar")
  message(FATAL_ERROR "resolved positional constructors must not require sugar in strict output")
endif()
execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/positional_fields.isp"
  RESULT_VARIABLE status OUTPUT_VARIABLE result ERROR_VARIABLE error)
if(NOT status EQUAL 0 OR NOT result STREQUAL "()\n")
  message(FATAL_ERROR "positional field lowering changed evaluation: ${result}${error}")
endif()

file(WRITE "${case_dir}/positional_requires_sugar.isp" [=[
#isprim(scope)
use Sample = struct { use value = let mut:i32; };
use value = Sample{42i32};
]=])
execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/positional_requires_sugar.isp"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(status EQUAL 0 OR NOT error MATCHES "positional_initializer requires #sugar")
  message(FATAL_ERROR "strict input accepted a positional initializer without its sugar: ${error}")
endif()

execute_process(COMMAND "${PROGRAM}" --emit-prim --sugar positional_initializer
  -o "${case_dir}/positional_retained.isp" "${case_dir}/positional_fields.iss"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "positional sugar could not be retained: ${error}")
endif()
file(READ "${case_dir}/positional_retained.isp" retained)
if(NOT retained MATCHES "#sugar.*positional_initializer" OR NOT retained MATCHES "Sample{20i32}")
  message(FATAL_ERROR "requested positional sugar was not retained")
endif()
execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/positional_retained.isp"
  RESULT_VARIABLE status OUTPUT_VARIABLE result ERROR_VARIABLE error)
if(NOT status EQUAL 0 OR NOT result STREQUAL "()\n")
  message(FATAL_ERROR "retaining positional initializers changed evaluation: ${result}${error}")
endif()

execute_process(COMMAND "${PROGRAM}" --emit-prim --sugar field_initializer
  -o "${case_dir}/named_retained.isp" "${case_dir}/positional_fields.iss"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "named initializer sugar could not be retained: ${error}")
endif()
file(READ "${case_dir}/named_retained.isp" retained)
if(NOT retained MATCHES "#sugar\\(\\[field_initializer\\]\\)" OR
   NOT retained MATCHES "ready: mark[(]2i32[)]")
  message(FATAL_ERROR "named initializer must not depend on selector shorthands: ${retained}")
endif()
execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/named_retained.isp"
  RESULT_VARIABLE status OUTPUT_VARIABLE result ERROR_VARIABLE error)
if(NOT status EQUAL 0 OR NOT result STREQUAL "()\n")
  message(FATAL_ERROR "named initializer must run with its own sugar enabled: ${result}${error}")
endif()

file(READ "${case_dir}/examples/basics/bindings.isp" bindings)
if(NOT bindings MATCHES "use value: patt let = let:i32 = 42i32;")
  message(FATAL_ERROR "named let did not emit the region constraint")
endif()

file(READ "${case_dir}/tests/language/bindings.isp" constrained)
if(NOT constrained MATCHES "use alias: patt let = number;" OR
   NOT constrained MATCHES "use alias:i64 = alias;")
  message(FATAL_ERROR "binding constraints must emit the term directly after ':'")
endif()

if(constrained MATCHES "[ ]in[ ]" OR NOT constrained MATCHES "@_ [{]" OR constrained MATCHES "done:@__exit")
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
foreach(expected IN ITEMS "use Scaled = const @_ {" "use Folded: patt const _ = const {"
                          "use first = 20i32;" "use second = first + 22i32;"
                          "use left = 20i32;" "use right = left + 22i32;" "done x = x + 22i32")
  string(FIND "${staging}" "${expected}" position)
  if(position EQUAL -1)
    message(FATAL_ERROR "missing compile-time primitive: ${expected}")
  endif()
endforeach()

file(READ "${case_dir}/tests/language/control.isp" labels)
if(NOT labels MATCHES "@__exit0" OR labels MATCHES "@__exit[1-9]" OR
   NOT labels MATCHES "if true @_ [{]" OR NOT labels MATCHES "@_ [{][ \n]+use x = 40i32;")
  message(FATAL_ERROR "generated blocks must inherit done without new labels")
endif()

file(READ "${case_dir}/tests/language/patterns.isp" patterns)
if(NOT patterns MATCHES "patt:i32\\[\\]: [[]" OR
   NOT patterns MATCHES "match@_ true" OR
   NOT patterns MATCHES "[.][.][.] as middle" OR
   NOT patterns MATCHES "patt: [(]_ as a: i32, _ as b: i32[)]" OR
   NOT patterns MATCHES "R.*got[(][(]_ as n: _, true[)][)]" OR
   NOT patterns MATCHES "[(]_ as _: i32[)] as twice_checked: [(]patt const _[)]")
  message(FATAL_ERROR "isprim must expand constrained captures and enum payload patterns")
endif()

file(READ "${case_dir}/tests/language/calls.isp" calls)
if(NOT calls MATCHES "combine[(]4i32[)][(]2i32[)]" OR
   NOT calls MATCHES "CombineValues<4i32><2i32>" OR
   NOT calls MATCHES "form[ )]*[{][ \n]+done form<B: patt const _>")
  message(FATAL_ERROR "grouped declarations and calls must emit nested fn and form primitives")
endif()

file(READ "${case_dir}/tests/language/categories.isp" categories)
foreach(expected IN ITEMS "use Cell: patt let =" "use Computed: patt const _ =" "=> patt struct"
                          "form<T: patt struct>:(patt concept)" "use Signature: ::Kinds::FnType"
                          "&(write_target)" "&mut (write_target)")
  string(FIND "${categories}" "${expected}" position)
  if(position EQUAL -1)
    message(FATAL_ERROR "missing expected category in isprim: ${expected}")
  endif()
endforeach()


file(READ "${case_dir}/tests/language/enum_regions.isp" enum_regions)
foreach(expected IN ITEMS "use empty: patt let = let:();" "Local{ _.count = 42i32 }"
                          "Local{ _.empty = () }" "Reading{ _.pair = (42i32, true) }")
  string(FIND "${enum_regions}" "${expected}" position)
  if(position EQUAL -1)
    message(FATAL_ERROR "missing expected enum primitive: ${expected}")
  endif()
endforeach()

file(WRITE "${case_dir}/redundant_spreads.iss" [=[
struct Point { x: i32, y: i32 };
let mut steps = 0;
fn first(): Point { steps = steps * 10 + 1; Point{20, 0} }
fn second(): Point { steps = steps * 10 + 2; Point{0, 0} }
let updated = Point{first()!, second()!, y: 22};
assert(updated.x + updated.y == 42 && steps == 12);
]=])
execute_process(COMMAND "${PROGRAM}" --emit-prim --sugar strict "${case_dir}/redundant_spreads.iss"
  RESULT_VARIABLE status OUTPUT_VARIABLE primitive ERROR_VARIABLE warnings)
if(NOT status EQUAL 0 OR NOT warnings MATCHES "warning: redundant struct expansion" OR
   primitive MATCHES "::_?y = __spread" OR NOT primitive MATCHES "second[(][)];")
  message(FATAL_ERROR "redundant spread must warn, preserve evaluation and omit the overwritten field")
endif()
file(WRITE "${case_dir}/redundant_spreads.isp" "${primitive}")
execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/redundant_spreads.isp"
  RESULT_VARIABLE status OUTPUT_VARIABLE result ERROR_VARIABLE error)
if(NOT status EQUAL 0 OR NOT result STREQUAL "()
")
  message(FATAL_ERROR "lowered struct spreads changed initialization or evaluation order: ${result}${error}")
endif()
