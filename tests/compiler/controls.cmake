set(case_dir "${CMAKE_CURRENT_BINARY_DIR}/control_tests")
get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(MAKE_DIRECTORY "${case_dir}")

function(check expected_status expected)
  execute_process(COMMAND "${PROGRAM}" ${ARGN}
    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT status EQUAL expected_status OR NOT "${out}${err}" MATCHES "${expected}")
    message(FATAL_ERROR "${ARGN}: unexpected status ${status}, output ${out}${err}")
  endif()
  set(result "${out}" PARENT_SCOPE)
endfunction()

set(example "${repo}/examples/functions/exports.iss")
check(0 "export c \"identity_i32\" = fn" --emit-vm "${example}")
foreach(symbol IN ITEMS add_i32 twice identity_i32)
  if(NOT result MATCHES "export c \"${symbol}\" = fn")
    message(FATAL_ERROR "missing export ${symbol}: ${result}")
  endif()
endforeach()
check(0 "^[(][)]\n$" --run "${example}")
check(0 "^$" --emit-prim -o "${case_dir}/exports.isp" "${example}")
file(READ "${case_dir}/exports.isp" primitive)
if(NOT primitive MATCHES "#export[(]c, twice, \"twice\"[)]" OR primitive MATCHES "#\\[")
  message(FATAL_ERROR "export shorthand did not emit the explicit control: ${primitive}")
endif()
check(0 "export c \"identity_i32\" = fn" --emit-vm "${case_dir}/exports.isp")

file(WRITE "${case_dir}/export_library.is" [=[
#[export(c)] fn increment(x: i32): i32 => x + 1;
#export(c, increment, "increment_alias")
]=])
check(0 "export c \"increment\" = fn 0\nexport c \"increment_alias\" = fn 0" --emit-vm
  "${case_dir}/export_library.is")
check(1 "requires a parameterless fn main" --run "${case_dir}/export_library.is")

file(WRITE "${case_dir}/duplicate.iss" [=[
use mod export_library;
fn inc(x: i32): i32 => x + 1;
#export(c, inc, "increment")
]=])
check(1 "duplicate external symbol 'increment'" --emit-prim "${case_dir}/duplicate.iss")

file(WRITE "${case_dir}/capture.iss" [=[
let adjustment = 1;
fn helper(x: i32): i32 => x + adjustment;
fn increment(x: i32): i32 => helper(x);
#export(c, increment, "increment")
]=])
check(1 "requires a runtime capture" --emit-prim "${case_dir}/capture.iss")

file(WRITE "${case_dir}/bad_abi.iss" "fn f(): i32 => 1;\n#export(other, f, \"f\")\n")
check(1 "unknown export ABI 'other'" --run "${case_dir}/bad_abi.iss")
file(WRITE "${case_dir}/bad_signature.iss" "fn f(x: str): str => x;\n#export(c, f, \"f\")\n")
check(1 "C export requires fixed-width numeric or bool" --run "${case_dir}/bad_signature.iss")
file(WRITE "${case_dir}/bad_target.iss" "use f = 1;\n#export(c, f, \"f\")\n")
check(1 "export target must be a fn" --run "${case_dir}/bad_target.iss")
file(WRITE "${case_dir}/bad_symbol.iss" "fn f(): i32 => 1;\n#export(c, f, \"\")\n")
check(1 "export symbol must be nonempty" --run "${case_dir}/bad_symbol.iss")
file(WRITE "${case_dir}/nested.iss" "{ #[export(c)] fn f(): i32 => 1; }\n")
check(1 "export control requires file scope" --run "${case_dir}/nested.iss")

file(WRITE "${case_dir}/root_exit.iss" [=[
#[export(c)] fn increment(x: i32): i32 => x + 1;
use n = 41 in done increment(n);
]=])
check(0 "#isprim[(]scope[)].*@_ [{]" --emit-prim "${case_dir}/root_exit.iss")
file(WRITE "${case_dir}/root_exit.isp" "${result}")
check(0 "^42\n$" --run "${case_dir}/root_exit.isp")

file(WRITE "${case_dir}/sugar.iss" [=[
struct Box { value: i32 };
let box = Box{42};
use answer = 0;
use answer := box.value;
answer
]=])
check(0 "^$" --emit-prim -o "${case_dir}/strict.isp" "${case_dir}/sugar.iss")
file(READ "${case_dir}/strict.isp" primitive)
if(NOT primitive MATCHES "box\\.Box::value" OR primitive MATCHES "#sugar|:=")
  message(FATAL_ERROR "strict output retained sugar: ${primitive}")
endif()
check(0 "^42\n$" --run "${case_dir}/strict.isp")

check(0 "^$" --emit-prim --sugar readable -o "${case_dir}/readable.isp" "${case_dir}/sugar.iss")
file(READ "${case_dir}/readable.isp" readable)
foreach(part IN ITEMS
  "#sugar([field_owner_omission, let_type_omission, use_constraint_omission])"
  "let:_ = Box{" "_.Box::value = 42i32;" "answer := box._::value")
  string(FIND "${readable}" "${part}" offset)
  if(offset LESS 0)
    message(FATAL_ERROR "missing '${part}' in readable output: ${readable}")
  endif()
endforeach()
check(0 "^42\n$" --run "${case_dir}/readable.isp")

check(0 "#sugar\\(\\[field_access\\]\\)" --emit-prim --sugar field_access "${case_dir}/sugar.iss")
if(NOT result MATCHES "box\\.value" OR result MATCHES ":=")
  message(FATAL_ERROR "field_access must be independent of other omissions: ${result}")
endif()
check(2 "Unknown or duplicate syntax sugar" --emit-prim --sugar missing "${example}")

file(WRITE "${case_dir}/closed.isp" [=[
#[isprim = scope]
#[sugar = [named_region]]
let x:i32 = 42i32;
x
]=])
check(0 "^42\n$" --run "${case_dir}/closed.isp")

file(WRITE "${case_dir}/undeclared.isp" "let x:i32 = 42i32;\nx\n")
check(1 "named_region requires #sugar" --run "${case_dir}/undeclared.isp")
file(WRITE "${case_dir}/bad_let.isp" "#isprim(scope)\nuse x = let:_ = 42i32;\nx\n")
check(1 "let_type_omission requires #sugar" --run "${case_dir}/bad_let.isp")
file(WRITE "${case_dir}/bad_use.isp" "#isprim(scope)\nuse x := 42i32;\nx\n")
check(1 "use_constraint_omission requires #sugar" --run "${case_dir}/bad_use.isp")
string(REPLACE "box.Box::value" "box._::value" bad_field "${primitive}")
file(WRITE "${case_dir}/bad_field.isp" "${bad_field}")
check(1 "field_owner_omission requires #sugar" --run "${case_dir}/bad_field.isp")

file(WRITE "${case_dir}/bad_header.isp" "#isprim(scope)\n#sugar([unknown])\n42i32\n")
check(1 "unknown syntax sugar 'unknown'" --run "${case_dir}/bad_header.isp")
file(WRITE "${case_dir}/late_header.isp" "use x = 42i32;\n#isprim(scope)\nx\n")
check(1 "file control must appear in the file header" --run "${case_dir}/late_header.isp")
file(WRITE "${case_dir}/unbraced_if.isp" "#isprim(scope)\nif (true) 42i32 else { 0i32 }\n")
check(1 "unbraced_if_arm requires #sugar" --run "${case_dir}/unbraced_if.isp")
file(WRITE "${case_dir}/unbraced_if.isp"
  "#isprim(scope)\n#sugar([unbraced_if_arm])\nif (true) 42i32 else { 0i32 }\n")
check(0 "^42\n$" --run "${case_dir}/unbraced_if.isp")
file(WRITE "${case_dir}/shorthand.isp" [=[
#isprim(scope)
#sugar([export_shorthand, named_entity])
#[export(c)] fn increment(x: i32): i32 { x + 1i32 }
increment(41i32)
]=])
check(0 "^42\n$" --run "${case_dir}/shorthand.isp")

file(WRITE "${case_dir}/field_only.isp" [=[
#isprim(scope)
#sugar([field_access])
use value := 42i32;
value
]=])
check(1 "use_constraint_omission requires #sugar" --run "${case_dir}/field_only.isp")

file(WRITE "${case_dir}/result.isp" [=[
#isprim(scope)
use Point = struct { use x: ::Kinds::Region = let:i32; };
use make = fn() { Point{ _.Point::x = 42i32; } };
make().Point::x
]=])
check(1 "fn_result_omission requires #sugar" --run "${case_dir}/result.isp")
file(READ "${case_dir}/result.isp" inferred_result)
string(REPLACE "#isprim(scope)" "#isprim(scope)\n#sugar([fn_result_omission])"
       inferred_result "${inferred_result}")
file(WRITE "${case_dir}/result.isp" "${inferred_result}")
check(0 "^42\n$" --run "${case_dir}/result.isp")
check(0 "fn[(][)]:Point [{]" --emit-prim "${case_dir}/result.isp")

file(WRITE "${case_dir}/headerless.isp" [=[
#sugar([named_region])
let x:i32 = 42i32;
x
]=])
check(0 "^42\n$" --run "${case_dir}/headerless.isp")
check(0 "#\\[export[(]c[)]\\] fn twice" --emit-prim --sugar export_shorthand,named_entity
  "${example}")
file(WRITE "${case_dir}/preserved_export.isp" "${result}")
check(0 "export c \"twice\" = fn" --emit-vm "${case_dir}/preserved_export.isp")

file(WRITE "${case_dir}/allow.iss" [=[
fn initial(): i32 { assert(false); 0 }
use A = const { let unused = initial(); done i32; };
use B = const { use unused = let:i32 = initial(); done i32; };
use C = const { #[allow(unowned_region)] let unused = initial(); done i32; };
use D = const {
    #allow(unowned_region)
    let unused = initial();
    done i32;
};
42
]=])
check(0 ":2:17: warning: region is not delivered by this constscope" --run "${case_dir}/allow.iss")
execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/allow.iss"
  ERROR_VARIABLE warns OUTPUT_QUIET)
string(REGEX MATCHALL "warning:" warnings "${warns}")
list(LENGTH warnings warning_count)
if(NOT warning_count EQUAL 1)
  message(FATAL_ERROR "unexpected unowned region warnings: ${warns}")
endif()

file(WRITE "${case_dir}/inline_control.iss"
  "use T = const { #allow(unowned_region) done i32; };\n")
check(1 "open compiler control must occupy its own line" --run "${case_dir}/inline_control.iss")

file(WRITE "${case_dir}/ignored_exit.iss" "{ @_ { done:@_ 42; }; 0 }\n")
check(1 "ignored label cannot be an exit target" --run "${case_dir}/ignored_exit.iss")

file(WRITE "${case_dir}/bare_lexical.iss" [=[
use stray = ${item};
]=])
check(0 "()" --run "${case_dir}/bare_lexical.iss")
check(0 "tokens" --analyze "${case_dir}/bare_lexical.iss")

file(WRITE "${case_dir}/unbalanced_lexical.iss" [=[
use stray = ${ [(] };
]=])
check(1 "expected .* to balance lexical input" --run "${case_dir}/unbalanced_lexical.iss")

file(WRITE "${case_dir}/grouped_number.iss" "1_000i32\n")
check(0 "1000i32" --emit-prim "${case_dir}/grouped_number.iss")
check(0 "#sugar\\(\\[numeric_separator\\]\\).*1_000i32" --emit-prim --sugar numeric_separator
  "${case_dir}/grouped_number.iss")
file(WRITE "${case_dir}/grouped_number.isp" "${result}")
check(0 "^1000\n$" --run "${case_dir}/grouped_number.isp")
file(WRITE "${case_dir}/grouped_number.isp" "#isprim(scope)\n1_000i32\n")
check(1 "numeric_separator requires #sugar" --run "${case_dir}/grouped_number.isp")

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/missing-stub.iss" [=[
type Opaque = ...;
fn future(): i32 => ...;
]=])
execute_process(COMMAND "${PROGRAM}" --run "${CMAKE_CURRENT_BINARY_DIR}/missing-stub.iss"
  RESULT_VARIABLE status OUTPUT_VARIABLE value ERROR_VARIABLE notes)
if(NOT status EQUAL 0 OR NOT value STREQUAL "()\n" OR
   NOT notes MATCHES "note: type stub has no implementation" OR
   NOT notes MATCHES "note: fn stub has no implementation")
  message(FATAL_ERROR "Unused stubs must issue notes without rejecting the script: ${value}${notes}")
endif()
file(APPEND "${CMAKE_CURRENT_BINARY_DIR}/missing-stub.iss" "future()\n")
execute_process(COMMAND "${PROGRAM}" --run "${CMAKE_CURRENT_BINARY_DIR}/missing-stub.iss"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(status EQUAL 0 OR NOT error MATCHES "cannot call a fn stub without an implementation")
  message(FATAL_ERROR "A call must reject an unimplemented fn stub: ${error}")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/missing-stub.iss" "type Opaque = ...; let x: Opaque;\n")
execute_process(COMMAND "${PROGRAM}" --run "${CMAKE_CURRENT_BINARY_DIR}/missing-stub.iss"
  RESULT_VARIABLE status ERROR_VARIABLE error)
if(status EQUAL 0 OR NOT error MATCHES "type stub has no implementation")
  message(FATAL_ERROR "A region must reject an unimplemented type stub: ${error}")
endif()
