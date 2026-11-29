set(case_dir "${CMAKE_CURRENT_BINARY_DIR}/module_tests")
file(MAKE_DIRECTORY "${case_dir}/lib")
file(WRITE "${case_dir}/lib/core.is" [=[
pub use Counter = type i32;
pub use state = let mut:i32 = 1;
pub use increment = fn(n:i32):i32 => add(n);
use add = fn(n:i32):i32 => n + 1;
pub fn fail() { assert(false); }
]=])
file(WRITE "${case_dir}/lib/api.is" [=[
pub mod core;
use core;
pub fn next():i32 {
    state = increment(state);
    state
}
pub use Box = form<T:type>:type => struct { value:T };
]=])
file(WRITE "${case_dir}/main.is" [=[
mod api = "lib/api.is";
mod alias = "lib/./core.is";
use api;
let box = Box<i32>{41};
fn check(n:i32) { assert(n == 42); }
fn id(n:i32):i32 => n;
assert_const<const api::core::Counter == alias::Counter>;
assert(next() == 2);
assert(alias::state == 2);
check(id(alias::increment(box.value)));
next()
]=])
file(WRITE "${case_dir}/unicode.is" [=[
mod 数学;
数学::answer
]=])
file(WRITE "${case_dir}/数学.is" "pub use answer = 42;")
file(WRITE "${case_dir}/scoped.is" [=[
let mut answer = 0;
mod core = "lib/core.is" in answer = core::increment(41);
answer
]=])
file(WRITE "${case_dir}/privacy.is" "mod core = \"lib/core.is\"; core::add(1)")
file(WRITE "${case_dir}/runtime_error.is" "mod core = \"lib/core.is\"; core::fail()")
file(WRITE "${case_dir}/a.is" "mod b;")
file(WRITE "${case_dir}/b.is" "mod a;")
file(WRITE "${case_dir}/missing.is" "mod absent;")
file(WRITE "${case_dir}/unsaved.is" "mod api = \"lib/api.is\"; api::next()")
file(WRITE "${case_dir}/broken.is" "mod bad_lib;")
file(WRITE "${case_dir}/bad_lib.is" "pub use bad = ;")

function(check file expected_status expected)
  execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/${file}" RESULT_VARIABLE status
    OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT status EQUAL expected_status OR NOT "${out}${err}" MATCHES "${expected}")
    message(FATAL_ERROR "${file}: unexpected status ${status}, output ${out}${err}")
  endif()
endfunction()

check(main.is 0 "^3\n$")
check(unicode.is 0 "^42\n$")
check(scoped.is 0 "^42\n$")
check(privacy.is 1 "privacy\\.is:1:.*unknown member 'add'")
check(runtime_error.is 1 "core\\.is:5:.*assertion failed")
check(a.is 1 "b\\.is:1:1: cyclic module dependency")
check(missing.is 1 "missing\\.is:1:1: cannot open module 'absent\\.is'")
check(broken.is 1 "bad_lib\\.is:1:.*expected")

execute_process(COMMAND "${PROGRAM}" --run --source-path "${case_dir}/new.is" -
  INPUT_FILE "${case_dir}/unsaved.is" RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 0 OR NOT out STREQUAL "2\n")
  message(FATAL_ERROR "stdin module path: unexpected status ${status}, output ${out}${err}")
endif()

execute_process(COMMAND "${PROGRAM}" --run "${CMAKE_CURRENT_LIST_DIR}/../../examples/library/batch_plan.is"
  RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 0 OR NOT out STREQUAL "()\n")
  message(FATAL_ERROR "batch plan: unexpected status ${status}, output ${out}${err}")
endif()
