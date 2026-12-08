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
pub use mod core;
use core::*;
pub fn next():i32 {
    state = increment(state);
    state
}
pub use Box = form<T: ::Kinds::Type>: ::Kinds::Type => struct { pub value:T };
]=])
file(WRITE "${case_dir}/main.iss" [=[
use api = mod "lib/api.is";
use alias = mod "lib/./core.is";
use api::*;
let box = Box<i32>{41};
fn check(n:i32) { assert(n == 42); }
fn id(n:i32):i32 => n;
assert_const<const api::core::Counter == alias::Counter>;
assert(next() == 2);
assert(alias::state == 2);
check(id(alias::increment(box.value)));
next()
]=])
file(WRITE "${case_dir}/unicode.iss" [=[
use mod 数学;
数学::answer
]=])
file(WRITE "${case_dir}/数学.is" "pub use answer = 42;")
file(WRITE "${case_dir}/scoped.iss" [=[
let mut answer = 0;
use core = mod "lib/core.is" in answer = core::increment(41);
answer
]=])
file(WRITE "${case_dir}/privacy.iss" "use core = mod \"lib/core.is\"; core::add(1)")
file(WRITE "${case_dir}/lib/capture.is" [=[
fn hidden(x: i32) => x + 1;
pub use Result = hidden(41);
]=])
file(WRITE "${case_dir}/capture_privacy.iss" [=[
use api = mod "lib/capture.is";
use patt: ((as Hidden)(...)) = api::Result;
]=])
file(WRITE "${case_dir}/rest_privacy.iss" [=[
space API {
    fn hidden(x: i32) => x + 1;
    pub fn keep(step: fn(i32):i32) => step(41);
    pub use Result = keep(hidden);
}
use patt: ((_)(... as Hidden)) = API::Result;
]=])
file(WRITE "${case_dir}/dispatch_ambiguity.iss" [=[
use select => form<X: i32> => 42;
use select => form<X: i32, Y: i32 = 0> => missing;
select<1>
]=])
file(WRITE "${case_dir}/dispatch_body.iss" [=[
use select => form<X: i32> => missing;
use select => form<X: bool> => 42;
select<1>
]=])
file(WRITE "${case_dir}/runtime_default.iss" [=[
let mut input = 40;
fn f(x: i32 = input) => x;
f()
]=])
file(WRITE "${case_dir}/runtime_error.iss" "use core = mod \"lib/core.is\"; core::fail()")
file(WRITE "${case_dir}/a.is" "use mod b;")
file(WRITE "${case_dir}/b.is" "use mod a;")
file(WRITE "${case_dir}/missing.iss" "use mod absent;")
file(WRITE "${case_dir}/unsaved.iss" "use api = mod \"lib/api.is\"; api::next()")
file(WRITE "${case_dir}/broken.iss" "use mod bad_lib;")
file(WRITE "${case_dir}/bad_lib.is" "pub use bad = ;")

function(check file expected_status expected)
  execute_process(COMMAND "${PROGRAM}" --run "${case_dir}/${file}" RESULT_VARIABLE status
    OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT status EQUAL expected_status OR NOT "${out}${err}" MATCHES "${expected}")
    message(FATAL_ERROR "${file}: unexpected status ${status}, output ${out}${err}")
  endif()
endfunction()

check(main.iss 0 "^3\n$")
check(unicode.iss 0 "^42\n$")
check(scoped.iss 0 "^42\n$")
check(privacy.iss 1 "privacy\\.iss:1:.*member 'add' is private")
check(capture_privacy.iss 1 "use destructuring pattern did not match")
check(rest_privacy.iss 1 "use destructuring pattern did not match")
check(dispatch_ambiguity.iss 1 "ambiguous overload")
check(dispatch_body.iss 1 "unknown name 'missing'")
check(runtime_default.iss 1 "expected a compile-time constant")
check(runtime_error.iss 1 "core\\.is:5:.*assertion failed")
check(a.is 1 "b\\.is:1:5: cyclic module dependency")
check(missing.iss 1 "missing\\.iss:1:5: cannot open module 'absent\\.is'")
check(broken.iss 1 "bad_lib\\.is:1:.*expected")

file(WRITE "${case_dir}/lib/late.is" "pub use answer = 42;")
file(WRITE "${case_dir}/lib/apply.is" [=[
pub form Apply<P!: (patt$ $body {...} as code)> {
    @_ P::code
}
]=])
file(WRITE "${case_dir}/late_import.iss" [=[
use mod lib::apply::Apply;
{
    Apply body { use mod lib::late; done late::answer; };
    0
}
]=])
check(late_import.iss 0 "^42\n$")
execute_process(COMMAND "${PROGRAM}" --emit-prim -o "${case_dir}/late_import.isp"
  "${case_dir}/late_import.iss" RESULT_VARIABLE late_status ERROR_VARIABLE late_error)
if(NOT late_status EQUAL 0)
  message(FATAL_ERROR "late import emission: ${late_error}")
endif()
check(late_import.isp 0 "^42\n$")

file(WRITE "${case_dir}/late_cycle.is" [=[
use mod lib::apply::Apply;
fn main(): i32 {
    Apply body { use mod cycle_child; done cycle_child::answer; };
    0
}
]=])
file(WRITE "${case_dir}/cycle_child.is" "use mod late_cycle; pub use answer = 42;")
check(late_cycle.is 1 "cyclic module dependency")

execute_process(COMMAND "${PROGRAM}" --run --source-path "${case_dir}/new.iss" -
  INPUT_FILE "${case_dir}/unsaved.iss" RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 0 OR NOT out STREQUAL "2\n")
  message(FATAL_ERROR "stdin module path: unexpected status ${status}, output ${out}${err}")
endif()

execute_process(COMMAND "${PROGRAM}" --run "${CMAKE_CURRENT_LIST_DIR}/../../examples/library/batch_plan.iss"
  RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 0 OR NOT out STREQUAL "()\n")
  message(FATAL_ERROR "batch plan: unexpected status ${status}, output ${out}${err}")
endif()

file(WRITE "${case_dir}/module_entry.is" [=[
use mod "lib/api";
use mod lib::api::core::{increment as advance};
use mod "lib/api"::{Box};
pub use API = api;
fn main() { advance(Box<i32>{41}.value) }
]=])
check(module_entry.is 0 "^42\n$")

file(WRITE "${case_dir}/selection.iss" [=[
use S = space { pub use Item = space { pub use answer = 42; }; pub use extra = 0; };
use S::Item;
use Item::{answer as a, *};
assert(a == answer);
assert(Item::answer == 42);
answer
]=])
check(selection.iss 0 "^42\n$")

file(WRITE "${case_dir}/name_import.iss" [=[
use mod "lib/api.is";
space Local {
    space S { pub use answer = 42; use hidden = false; };
    pub use S;
};
use Local in assert(answer == 42);
use Local;
fn value() { use answer; answer }
assert(value() == 42);
assert_const<answer == 42>;
]=])
check(name_import.iss 0 "^\\(\\)\n$")

file(WRITE "${case_dir}/lib/bad-name.is" "pub use answer = 42;")
file(WRITE "${case_dir}/module_filename.iss" [=[
use mod "lib/bad-name";
]=])
check(module_filename.iss 1 "module filename cannot supply a binding name")
file(WRITE "${case_dir}/explicit_module_name.iss" [=[
use local = mod "lib/bad-name";
use local;
answer
]=])
check(explicit_module_name.iss 0 "^42\n$")
file(WRITE "${case_dir}/not_a_script.is" "42")
check(not_a_script.is 1 "space has no tail result")

file(WRITE "${case_dir}/selected_private.iss" [=[
use mod lib::core::{add};
]=])
check(selected_private.iss 1 "member 'add' is private")

file(WRITE "${case_dir}/conflicting_selection.iss" [=[
use mod lib::core::{increment as item, state as item};
]=])
check(conflicting_selection.iss 1 "conflicting selection 'item'")

file(WRITE "${case_dir}/artifact_state.is" [=[
pub space Shared {
    pub space Inner {
        pub let mut counter = 40;
    };
};
]=])
file(WRITE "${case_dir}/artifact_writer.is" [=[
use mod "artifact_state";
pub fn bump() { artifact_state::Shared::Inner::counter += 2; }
]=])
file(WRITE "${case_dir}/artifact_entry.is" [=[
use mod "artifact_state";
use mod "artifact_writer";
fn main() {
    artifact_writer::bump();
    artifact_state::Shared::Inner::counter
}
]=])
check(artifact_entry.is 0 "^42\n$")

file(WRITE "${case_dir}/lib/member_access.is" [=[
pub struct Record { hidden:i32 = 20, pub visible:i32 = 22 };
pub fn internal():i32 {
    let value = Record{20, 22};
    value.hidden + value.visible
}
pub enum Status { visible; use hidden = let:(); }
]=])
file(WRITE "${case_dir}/lib/member_client.is" [=[
use mod member_access;
pub fn read():i32 {
    let value = member_access::Record{visible: 22};
    value.visible
}
]=])
file(WRITE "${case_dir}/lib/member_private.is" [=[
use mod member_access;
pub fn read():i32 {
    let value = member_access::Record{visible: 22};
    value.hidden
}
]=])
file(WRITE "${case_dir}/member_patterns.iss" [=[
use mod lib::member_access;
use mod lib::member_client;
use R = member_access::Record;
assert_const<concept { R => patt struct { visible: (let mut: i32 = _) } }!>;
assert_const<!concept { R => patt struct { hidden: (let mut: i32 = _), ..? } }!>;
assert_const<!concept { R => patt struct { use hidden = _; ..? } }!>;
assert(member_client::read() == 22);
member_access::internal()
]=])
file(WRITE "${case_dir}/member_denied.iss" [=[
use mod lib::member_private;
member_private::read()
]=])
file(WRITE "${case_dir}/member_positional_denied.iss" [=[
use mod lib::member_access;
let value = member_access::Record{42};
]=])
check(member_patterns.iss 0 "^42\n$")
check(member_denied.iss 1 "member 'hidden' is private")
check(member_positional_denied.iss 1 "positional initializer cannot access private struct field")

file(WRITE "${case_dir}/visibility.is" [=[
form! Install<> {
    pub {
        pub static let stored = 20;
        let hidden = 22;
        pub use answer = stored + hidden;
    }
}
Install!<>;
form! AddVariant<> { pub pub use injected = let:(); }
pub enum Status {
    !pub { hidden; detail(i32); }
    visible;
    AddVariant!<>;
}
form! AddMember<> { pub pub let injected:i32; }
pub union Payload {
    !pub { hidden:i64; }
    visible:i32;
    let named:i32;
    AddMember!<>;
}
space Additions { pub use imported = 42; }
form! ImportMembers<> { pub pub use Additions; }
ImportMembers!<>;
form! AddFields<> { pub pub let injected:i32; pub let hidden:i32 = 22; }
pub struct Record {
    AddFields!<>;
    pub { value:i32 = 20 }
}
struct Source { pub forwarded:i32 = 42 }
pub struct Out {
    pub { embedded!: Source }
}
]=])
file(WRITE "${case_dir}/visibility_ok.iss" [=[
use mod visibility;
assert(visibility::answer == 42);
assert(visibility::stored == 20);
let record = visibility::Record{injected: 22};
assert(record.injected + record.value == 42);
assert(match visibility::Status::visible() { visible => true, _ => false });
assert(match visibility::Status::injected() { injected => true, _ => false });
assert(visibility::Payload{visible: 42}.injected == 42);
assert(visibility::Payload{named: 42}.visible == 42);
let forwarded = visibility::Out{};
assert(forwarded.forwarded == 42);
assert(visibility::imported == 42);
42
]=])
check(visibility_ok.iss 0 "^42\n$")
execute_process(COMMAND "${PROGRAM}" --emit-prim -o "${case_dir}/visibility_core.is"
  "${case_dir}/visibility.is" RESULT_VARIABLE emitted ERROR_VARIABLE error)
if(NOT emitted EQUAL 0)
  message(FATAL_ERROR "visibility isprim emission failed: ${error}")
endif()
file(READ "${case_dir}/visibility_ok.iss" visibility_consumer)
string(REPLACE "use mod visibility;" "use visibility = mod visibility_core;"
  visibility_consumer "${visibility_consumer}")
file(WRITE "${case_dir}/visibility_primitive.iss" "${visibility_consumer}")
check(visibility_primitive.iss 0 "^42\n$")
foreach(member IN ITEMS hidden Status::hidden Payload::hidden Record::hidden)
  file(WRITE "${case_dir}/visibility_hidden.iss"
    "use mod visibility;\nuse Leaked = visibility::${member};\n")
  check(visibility_hidden.iss 1 "member 'hidden' is private")
endforeach()

file(WRITE "${case_dir}/capture_hidden.iss" [=[
use Captures = patt <as !pub secret, as visible> = <1, 2>;
use Leaked = Captures::secret;
]=])
check(capture_hidden.iss 1 "no member named 'secret'|unknown member 'secret'|has no member 'secret'")

file(WRITE "${case_dir}/left.is" [=[
pub struct Point { pub x:i32 }
]=])
file(WRITE "${case_dir}/right.is" [=[
pub struct Offset { pub x:i32 }
]=])
file(WRITE "${case_dir}/left_ops.is" [=[
use mod left;
use mod right;
pub struct Local { pub x:i32 }
pub use patt: (as: Local) + (as: right::Offset)
    => fn(a: Local, b: right::Offset) => a.x + b.x;
pub fn imported_add() => Local{20} + right::Offset{22};
use patt: (as: i32) + (as: i32) => fn(a: i32, b: i32) => a - b;
pub fn private_add() => 44 + 2;
]=])
file(WRITE "${case_dir}/operator_import.iss" [=[
use mod right;
use mod left_ops;
use left_ops::*;
use left_ops::*;
assert(left_ops::private_add() == 42);
assert(left_ops::imported_add() == 42);
assert(40 + 2 == 42);
Local{20} + right::Offset{22}
]=])
check(operator_import.iss 0 "^42\n$")

file(WRITE "${case_dir}/alias_operator.is" [=[
use mod right;
use Alias = right::Offset;
pub use patt: (as: Alias) + (as: Alias) => fn(a: Alias, b: Alias) => a.x + b.x;
]=])
file(WRITE "${case_dir}/operator_alias.iss" "use mod alias_operator;\n")
check(operator_alias.iss 1 "public operator overload requires an operand type defined in this module")

# A local registration also conflicts with a different published candidate
# already in scope, even when the local registration is private.
file(WRITE "${case_dir}/left_conflict.is" [=[
use mod left;
pub struct Offset { pub x:i32 }
pub use patt: (as: left::Point) + (as: Offset)
    => fn(a: left::Point, b: Offset) => a.x + b.x;
]=])
file(WRITE "${case_dir}/operator_duplicate.iss" [=[
use mod left;
use mod left_conflict;
use left_conflict::*;
use patt: (as: left::Point) + (as: Offset)
    => fn(a: left::Point, b: Offset) => a.x - b.x;
]=])
check(operator_duplicate.iss 1 "conflicting operator overload call signature")

file(WRITE "${case_dir}/other_ops.is" [=[
use mod right;
struct Local { pub x:i32 }
pub use patt: (as: Local) + (as: right::Offset)
    => fn(a: Local, b: right::Offset) => a.x - b.x;
]=])
foreach(order IN ITEMS "left_ops;other_ops" "other_ops;left_ops")
  list(GET order 0 first)
  list(GET order 1 second)
  file(WRITE "${case_dir}/operator_conflict.iss"
    "use mod ${first};\nuse mod ${second};\nuse ${first}::*;\nuse ${second}::*;\n")
  check(operator_conflict.iss 1 "conflicting operator overload call signature")
endforeach()

file(WRITE "${case_dir}/operator_symbol_rhs.iss" [=[
struct Point { x:i32 }
fn add(a: i32, b: i32) => a + b;
use patt: (as: Point) + (as: Point)
    => fn add(a: Point, b: Point) => Point{a.x + b.x};
]=])
check(operator_symbol_rhs.iss 1 "the named binding is a symbol")

file(WRITE "${case_dir}/defer_escape.iss" [=[
fn invalid():i32 {
    defer { return 42; }
    0
}
]=])
check(defer_escape.iss 1 "control transfer has no enclosing target")
