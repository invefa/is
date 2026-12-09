function(compare_backends label source)
    set(mode "--emit-c")
    if(ARGC GREATER 2)
        set(mode "${ARGV2}")
    endif()
    set(output "${CMAKE_CURRENT_BINARY_DIR}/c-backend-${label}.c")
    set(binary "${CMAKE_CURRENT_BINARY_DIR}/c-backend-${label}${EXE_SUFFIX}")
    execute_process(COMMAND "${PROGRAM}" "${mode}" -o "${output}" "${source}"
        RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "C emission failed: ${error}")
    endif()
    if(NOT DEFINED opt_level)
        set(opt_level -O2)
    endif()
    execute_process(COMMAND "${CC}" -x c -std=c11 "${opt_level}" "${output}" -o "${binary}" -lm
        RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "Generated C failed to compile: ${error}")
    endif()
    execute_process(COMMAND "${PROGRAM}" --run "${source}"
        RESULT_VARIABLE vm_status OUTPUT_VARIABLE expected ERROR_VARIABLE vm_error)
    execute_process(COMMAND "${binary}" RESULT_VARIABLE c_status OUTPUT_VARIABLE actual ERROR_VARIABLE c_error)
    if(NOT vm_status EQUAL 0 OR NOT c_status EQUAL 0 OR NOT actual STREQUAL expected)
        message(FATAL_ERROR "Backend mismatch: VM [${expected}${vm_error}], C [${actual}${c_error}]")
    endif()
endfunction()
compare_backends(routes "${CMAKE_CURRENT_LIST_DIR}/../../examples/library/route_costs.iss")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-routes.c" direct)
if(NOT direct MATCHES "static int32_t isc_fn[0-9]+_score[(]int32_t " OR
   NOT direct MATCHES "struct IscStruct[0-9]+_Trip" OR NOT direct MATCHES "field[0-9]+_road" OR
   NOT direct MATCHES "while [(]true[)]" OR direct MATCHES "Stack stack|push[(]&stack|static Value")
    message(FATAL_ERROR "Expected typed C functions, struct fields and loops in route code")
endif()
if(NOT direct MATCHES "static inline int32_t isc_i32_mul[(]" OR
   NOT direct MATCHES "static inline uint64_t isc_index[(]" OR
   direct MATCHES "isc_i32_div[(]|isc_i64_mul[(]|IscOwner|isc_union_read[(]|isc_print_real[(]|ISC_STRING")
    message(FATAL_ERROR "Expected only the C runtime helpers used by route code")
endif()
compare_backends(stack "${CMAKE_CURRENT_LIST_DIR}/../../examples/library/route_costs.iss" --emit-c-stack)
compare_backends(signals "${CMAKE_CURRENT_LIST_DIR}/../../examples/library/signal_totals.iss")
set(scalar "${CMAKE_CURRENT_BINARY_DIR}/c-backend-scalar.iss")
file(WRITE "${scalar}" [=[
fn apply(f: fn(i32):i32, x:i32):i32 => f(x);
fn twice(x:i32):i32 => x * 2;
assert(apply(twice, 21) == 42);
assert(1.5f64 * 2.0f64 == 3.0f64);
assert((-128i8 >> 2u8) == -32i8);
assert((7u16 xor 3u16) == 4u16);
let a = [10, 20, 22];
let rest = a[1..];
assert(rest.len == 2usize);
(rest[0] + rest[1], true, "snow \n", 'x')
]=])
compare_backends(scalar "${scalar}")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-scalar.c" scalar_c)
if(NOT scalar_c MATCHES "struct IscArray[0-9]+ [{]" OR
   NOT scalar_c MATCHES "struct IscSlice[0-9]+ [{]" OR
   NOT scalar_c MATCHES "struct IscTuple[0-9]+ [{]")
    message(FATAL_ERROR "Expected type-specific names for arrays, slices and tuples")
endif()

set(compact "${CMAKE_CURRENT_BINARY_DIR}/c-backend-compact.iss")
file(WRITE "${compact}" [=[
enum Event { callback(fn(): i32), empty, number(i32) }
enum Color { red, blue }
fn make(n: i32) { done fn(): i32 => n; }
fn other(): i32 => 7;
let mut calls = 0;
fn ping() { calls += 1; }
let mut event = Event::callback(make(42));
assert(match event { callback(as read) => read() == 42, _ => false });
event = Event::empty();
assert(match event { empty() => true, _ => false });
let tuple = (ping(), 42);
assert(calls == 1);
tuple.0;
(tuple, make(0), other, Event::callback(make(1)), event, Color::blue())
]=])
compare_backends(compact "${compact}")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-compact.c" compact_c)
if(compact_c MATCHES "IscUnit|has_payload|size_t identity|unsigned char empty" OR
   NOT compact_c MATCHES "uint8_t tag;" OR NOT compact_c MATCHES "typedef uint8_t IscEnum[0-9]+_Color")
    message(FATAL_ERROR "Expected compact function, enum and unit layouts")
endif()

set(edges "${CMAKE_CURRENT_BINARY_DIR}/c-backend-edges.iss")
file(WRITE "${edges}" [=[
fn make() {
    let n = 42;
    done (n, fn(): i32 => n);
}
let pair = make();
assert(pair.1() == 42);
assert(pair.0 == 42);
let mut i = 0;
while ({ let p = &i; *p < 3 }) { i += 1; };
assert(i == 3);
(0.0001f64, 100000.0f64, -0.0f64, 123456792.0f32, 123456789012345680.0f64,
 0.000001f32, 340282346638528859811704183484516925440.0f32)
]=])
compare_backends(edges "${edges}")

set(scoped "${CMAKE_CURRENT_BINARY_DIR}/c-backend-scoped.iss")
file(WRITE "${scoped}" [=[
fn choose(flag: bool): i32 @answer {
    if flag {
        let branch_region = 40;
        done:answer branch_region + 2;
    } else {
        let branch_region = 41;
        branch_region + 1
    }
}
fn combine(a: i32, b: i32): i32 => a * 10 + b;
assert(choose(true) == 42);
assert(choose(false) == 42);
let mut n = 1;
assert(combine(n, { n = 2; n }) == 12);
assert(combine({ n = 3; n }, n) == 33);
assert(n + { n = 4; n } == 7);
assert(combine(4, { let mut inner = 1; let pointer = &mut inner; *pointer += 1; inner }) == 42);
let mut items = [20, 22];
assert(items[{ items[0] = 0; 0 }] == 20);
assert(({ items[1] = 42; items }).len == 2usize);
assert(items[1] == 42);
]=])
compare_backends(scoped "${scoped}")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-scoped.c" scoped_c)
if(NOT scoped_c MATCHES "int main[(]void[)] [{]\n    isc_assert" OR
   NOT scoped_c MATCHES "\n    if [(]arg0_flag[)] [{]\n        int32_t isc_local[0-9]+" OR
   NOT scoped_c MATCHES "[}] else [{]\n        int32_t isc_local[0-9]+" OR
   NOT scoped_c MATCHES "\n    [{]\n        int32_t isc_value[0-9]+ = isc_local[0-9]+_n;" OR
   NOT scoped_c MATCHES "isc_assert[(][^\n]+ == [(]int32_t[)]12[)];\n    [}]" OR
   NOT scoped_c MATCHES "\n        [{]\n            int32_t isc_local[0-9]+ = [^\n]+\n            int32_t [*] isc_local[0-9]+ =")
    message(FATAL_ERROR "Expected arm-local storage and assertion temporaries in their own C blocks")
endif()

set(reuse "${CMAKE_CURRENT_BINARY_DIR}/c-backend-reuse.iss")
file(WRITE "${reuse}" [=[
let choices = (fn(x:i32) => x, fn(x:i32) => x + 1);
assert(choices.0(41) == 41);
assert(choices.1(41) == 42);
]=])
compare_backends(reuse "${reuse}")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-reuse.c" reuse_c)
if(NOT reuse_c MATCHES "isc_assert[(]isc_local[0-9]+_choices.field0.call[(]isc_local[0-9]+_choices.field0.env, [(]int32_t[)]41[)] == [(]int32_t[)]41[)]" OR
   NOT reuse_c MATCHES "isc_assert[(]isc_local[0-9]+_choices.field1.call[(]isc_local[0-9]+_choices.field1.env, [(]int32_t[)]41[)] == [(]int32_t[)]42[)]" OR
   reuse_c MATCHES "int32_t isc_value[0-9]+ = isc_local[0-9]+_choices[.]field")
    message(FATAL_ERROR "Expected one-call closure temporaries to stay in the assertion block")
endif()

set(initializers "${CMAKE_CURRENT_BINARY_DIR}/c-backend-initializers.iss")
file(WRITE "${initializers}" [=[
struct Pair { first: i32, second: i32 };
enum Result { missing, pair(Pair) }
let mut n = 0;
fn next(): i32 { n += 1; n }
let simple = Pair{20, 22};
let saved = simple;
let tuple = (n, next(), 42);
assert(tuple.0 == 0 && tuple.1 == 1 && tuple.2 == 42);
let array = [next(), next(), n];
assert(array[0] == 2 && array[1] == 3 && array[2] == 3);
let result = Result::pair(Pair{next(), next()});
assert(match result { pair(as p) => p.first == 4 && p.second == 5, _ => false });
let dependent = Pair{_.first = 40; _.second = _.first + 2;};
assert(dependent.second == 42);
(saved.first, saved.second, n)
]=])
compare_backends(initializers "${initializers}")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-initializers.c" initializers_c)
if(NOT initializers_c MATCHES "IscStruct[0-9]+_Pair isc_local[0-9]+_simple = [{]\n        [.]field0_first =[^\n]+,\n        [.]field1_second =[^\n]+,\n    [}]" OR
   NOT initializers_c MATCHES "IscStruct[0-9]+_Pair isc_local[0-9]+_saved = isc_local[0-9]+_simple;" OR
   NOT initializers_c MATCHES "[.]tag = [0-9]+,\n +[.]payload[.]value[0-9]+")
    message(FATAL_ERROR "Expected direct local initialization and aggregate literals")
endif()

set(branches "${CMAKE_CURRENT_BINARY_DIR}/c-backend-branches.iss")
file(WRITE "${branches}" [=[
struct Point { x: i32, y: i32 };
fn classify(point: Point): i32 => match point {
    Point { x: 0, y: 1 } => 1,
    Point { x: 2, y: 3 } => 2,
    _ => 0,
};
fn endpoints(items: i32[]): bool => match items {
    [20, ..., 22] => true,
    _ => false,
};
assert(classify(Point{0, 1}) == 1);
assert(classify(Point{2, 3}) == 2);
assert(classify(Point{0, 3}) == 0);
let values = [20, 0, 22];
assert(endpoints(values[..]));
assert(!endpoints(values[..0]));
assert(!endpoints(values[..1]));
let mut calls = 0;
fn probe(): bool { calls += 1; true }
fn gate(pass: bool): bool => pass && probe();
fn precedence(a: bool, b: bool, c: bool): bool => !(a || b) && c;
assert(!gate(false));
assert(calls == 0);
assert(gate(true));
assert(calls == 1);
assert(!precedence(false, true, true));
assert(precedence(false, false, true));
assert(!precedence(false, false, false));
let flag = true;
use BranchedPoint = Point{ if flag { _.x = 20; } else { _.x = 0; }; _.y = 22; };
assert(match BranchedPoint {
    Point { x: 20, y: 22 } => true,
    _ => false,
});
]=])
compare_backends(branches "${branches}")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-branches.c" branches_c)
if(branches_c MATCHES "bool isc_(branch|scope_value|result)[0-9]+" OR
   NOT branches_c MATCHES "[}] else if [(][^\n]+field0_x[^\n]+&&[^\n]+field1_y" OR
   NOT branches_c MATCHES "bool isc_value[0-9]+ = [^\n]+[.]length[^\n]+&&[^\n]+[.]data[^\n]+;\n +IscSlice[0-9]+_release[(][^\n]+\n +IscSlice[0-9]+_release[(][^\n]+\n +return isc_value[0-9]+;" OR
   NOT branches_c MATCHES "isc_assert[(][^\n]+field0_x[^\n]+&&[^\n]+field1_y[^\n]+;\n    [}]")
    message(FATAL_ERROR "Expected direct short-circuit tests and an else-if chain in generated C")
endif()

file(GLOB language_sources "${CMAKE_CURRENT_LIST_DIR}/../language/*.iss")
foreach(source IN LISTS language_sources)
    get_filename_component(label "${source}" NAME_WE)
    compare_backends("${label}" "${source}")
endforeach()

include("${CMAKE_CURRENT_LIST_DIR}/../examples/sources.cmake")
foreach(source IN LISTS example_sources)
    get_filename_component(label "${source}" NAME_WE)
    if(NOT label MATCHES "^(route_costs|signal_totals)$")
        compare_backends("example-${label}" "${source}")
    endif()
endforeach()

file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-example-closure_storage.c" closure_storage_c)
if(NOT closure_storage_c MATCHES "isc_fn[0-9]+(_next)?[(]int32_t [*]isc_capture[0-9]+[)]" OR
   closure_storage_c MATCHES "IscOwner|IscCell|IscClosureEnv|isc_allocate|isc_retain|isc_release")
    message(FATAL_ERROR "Expected a borrowed direct call without closure allocation or reference counts")
endif()

file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-example-closures.c" closures_c)
if(closures_c MATCHES "isc_call[0-9]+|environment|isc_copy[0-9]+|isc_drop[0-9]+" OR
   NOT closures_c MATCHES "IscOwner [*]env;" OR
   NOT closures_c MATCHES "[(]IscClosure[0-9]+[)][{] isc_fn[0-9]+, &isc_env[0-9]+->owner" OR
   NOT closures_c MATCHES "IscClosure[0-9]+ isc_local[0-9]+_a = isc_fn[0-9]+_counter[(]" OR
   NOT closures_c MATCHES "IscClosure[0-9]+ isc_local[0-9]+_same = isc_local[0-9]+_a;\n +IscClosure[0-9]+_retain[(]isc_local[0-9]+_same[)];" OR
   NOT closures_c MATCHES "IscTuple[0-9]+_release[(]isc_local[0-9]+_pair[)];" OR
   NOT closures_c MATCHES "isc_local[0-9]+_a[.]call[(]isc_local[0-9]+_a[.]env[)]" OR
   NOT closures_c MATCHES "isc_local[0-9]+_pair[.]field0[.]call[(]")
    message(FATAL_ERROR "Expected direct closure calls and type-specific ownership helpers")
endif()
if(NOT closures_c MATCHES "static int32_t (isc_fn[0-9]+(_[a-zA-Z0-9_]+)?)[(]IscOwner [*]isc_owner, int32_t arg0_left[)] [{]")
    message(FATAL_ERROR "Missing capturing recursive function in generated C")
endif()
set(recursive_fn "${CMAKE_MATCH_1}")
string(FIND "${closures_c}" "${CMAKE_MATCH_0}" body_start)
string(SUBSTRING "${closures_c}" ${body_start} -1 recursive_body)
string(FIND "${recursive_body}" "\n}" body_end)
string(SUBSTRING "${recursive_body}" 0 ${body_end} recursive_body)
if(NOT recursive_body MATCHES "IscClosureEnv[0-9]+ [*]isc_env = [(]IscClosureEnv[0-9]+ [*][)]isc_owner;" OR
   NOT recursive_body MATCHES "${recursive_fn}[(]isc_owner," OR
   recursive_body MATCHES "isc_allocate[(]")
    message(FATAL_ERROR "Expected recursive calls to reuse the current C closure env")
endif()

set(closure_calls "${CMAKE_CURRENT_BINARY_DIR}/c-backend-closure-calls.iss")
file(WRITE "${closure_calls}" [=[
fn make(n: i32) { fn(x: i32): i32 => n + x }
let mut slot = make(20);
// The callee is selected before the argument reassigns its storage.
assert(slot({ slot = make(0); 22 }) == 42);
assert(slot(22) == 22);

fn register() {
    use idle = fn(x: i32): i32 => x;
    let mut current = idle;
    let captured = 20;
    current = fn(x: i32): i32 {
        current = idle;
        captured + x
    };
    fn(x: i32): i32 => current(x)
}
let dispatch = register();
assert(dispatch(22) == 42);
assert(dispatch(22) == 22);

let mut factories = 0;
fn counted() { factories += 1; make(20) }
assert(counted()(22) == 42);
assert(factories == 1);
let scoped_result = counted()(22);
assert(scoped_result == 42);
assert(factories == 2);
let stop_early = true;
assert(@stop { counted()({ if (stop_early) done:stop 42 else 22 }); 0 } == 42);
assert(factories == 3);

fn bump(): i32 { factories += 1; factories }
fn ordered_gate(pass: bool): bool => pass && (factories == bump());
assert(!ordered_gate(false));
assert(factories == 3);
assert(!ordered_gate(true));
assert(factories == 4);
]=])
set(opt_level -O0)
compare_backends(closure-calls "${closure_calls}")
unset(opt_level)
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-closure-calls.c" closure_calls_c)
if(NOT closure_calls_c MATCHES "int32_t isc_local[0-9]+_scoped_result;\n    [{]\n        IscClosure[0-9]+ isc_value[0-9]+ = [^\n]+\n        int32_t isc_value[0-9]+ = [^\n]+[.]call[^\n]+\n        IscClosure[0-9]+_release[(]isc_value[0-9]+[)];\n        isc_local[0-9]+_scoped_result = isc_value[0-9]+;\n    [}]\n    isc_assert[(]isc_local[0-9]+_scoped_result ==")
    message(FATAL_ERROR "Expected closure evaluation and release inside the result region's initializer block")
endif()

set(cycle "${CMAKE_CURRENT_BINARY_DIR}/c-backend-closure-cycle.iss")
file(WRITE "${cycle}" [=[
use idle = fn(_: bool): i32 => 0;
let mut slot = idle;
let callback = fn(again: bool): i32 => if (again) slot(false) else 42;
slot = callback;
assert(slot(true) == 42);
slot = idle;
assert(slot(true) == 0);
assert(callback(false) == 42);
]=])
compare_backends(closure-cycle "${cycle}")
foreach(mode IN ITEMS --run --emit-c --analyze)
    if(mode STREQUAL "--emit-c")
        set(options -o "${CMAKE_CURRENT_BINARY_DIR}/c-backend-cycle-warning.c")
    else()
        set(options)
    endif()
    execute_process(COMMAND "${PROGRAM}" "${mode}" ${options} "${cycle}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT status EQUAL 0 OR NOT "${output}${error}" MATCHES "creates a reference cycle")
        message(FATAL_ERROR "Missing closure cycle warning in ${mode}: ${output}${error}")
    endif()
endforeach()

function(check_runtime_diagnostic label source diagnostic)
    set(path "${CMAKE_CURRENT_BINARY_DIR}/c-backend-${label}.iss")
    set(output "${CMAKE_CURRENT_BINARY_DIR}/c-backend-${label}.c")
    set(binary "${CMAKE_CURRENT_BINARY_DIR}/c-backend-${label}${EXE_SUFFIX}")
    file(WRITE "${path}" "${source}\n")
    execute_process(COMMAND "${PROGRAM}" --emit-c -o "${output}" "${path}"
        RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "C emission failed: ${error}")
    endif()
    execute_process(COMMAND "${CC}" -x c -std=c11 -O2 "${output}" -o "${binary}" -lm
        RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "Generated C failed to compile: ${error}")
    endif()
    execute_process(COMMAND "${binary}" RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status EQUAL 1 OR NOT error MATCHES "${diagnostic}")
        message(FATAL_ERROR "Wrong runtime diagnostic: ${error}")
    endif()
endfunction()

function(check_compile_diagnostic label source diagnostic)
    set(path "${CMAKE_CURRENT_BINARY_DIR}/c-backend-${label}.iss")
    file(WRITE "${path}" "${source}\n")
    foreach(mode --run --emit-c --emit-c-stack)
        execute_process(COMMAND "${PROGRAM}" ${mode} "${path}"
            RESULT_VARIABLE status ERROR_VARIABLE error)
        if(NOT status EQUAL 1 OR NOT error MATCHES "${diagnostic}")
            message(FATAL_ERROR "Expected ${mode} to reject ${label}: ${status}: ${error}")
        endif()
    endforeach()
endfunction()

check_compile_diagnostic(expired [=[
fn make() { let local = 42; done &local; }
*make()
]=] "pointer escapes the scope")
check_compile_diagnostic(unregistered [=[
fn register() {
    use idle = fn(_: bool): i32 => 0;
    let mut slot = idle;
    let witness = 42;
    slot = fn(again: bool): i32 => if (again) slot(false) else witness;
    (fn() { slot = idle; }, &witness, fn(): i32 => slot(true))
}
let registration = register();
assert(registration.2() == 42);
assert(*registration.1 == 42);
registration.0();
assert(registration.2() == 0);
*registration.1
]=] "pointer escapes the scope")
check_compile_diagnostic(pointer-joined-write [=[
fn select(flag: bool, first: i32 mut**, second: i32 mut**): i32 mut** {
    if flag { first } else { second }
}
let outer = 42;
let escaped = {
    let inner = 0;
    let mut first = &inner;
    let mut second = &outer;
    *select(false, &mut first, &mut second) = &outer;
    first
};
*escaped
]=] "pointer escapes the scope")
check_compile_diagnostic(pointer-union-neighbor [=[
union Bits { word: i32 }
struct Mixed { bits: Bits, ptr: i32* }
let escaped = {
    let inner = 42;
    let mut value = Mixed{Bits{word:20}, &inner};
    value.bits.word = 22;
    value
};
*escaped.ptr
]=] "pointer escapes the scope")
set(uninitialized "${CMAKE_CURRENT_BINARY_DIR}/c-backend-uninitialized.iss")
file(WRITE "${uninitialized}" [=[
let mut n: i32;
let p = &mut n;
*p = 42;
]=])
foreach(mode --run --emit-c --emit-c-stack)
    execute_process(COMMAND "${PROGRAM}" ${mode} "${uninitialized}"
        RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status EQUAL 1 OR NOT error MATCHES "taking an address requires an initialized place")
        message(FATAL_ERROR "Expected ${mode} to reject address of uninitialized place: ${error}")
    endif()
endforeach()

set(addresses "${CMAKE_CURRENT_BINARY_DIR}/c-backend-initialized-addresses.iss")
file(WRITE "${addresses}" [=[
struct Pair { first:i32, second:i32 }
let pair = Pair{ _.first = 20; let p = &_.first; _.second = *p + 2; };
let mut data:i32[1];
let ptr = &data[{ data = [42]; 0 }];
assert(*ptr == 42);
pair.first + pair.second
]=])
compare_backends(initialized-addresses "${addresses}")
set(pointer_overwrite "${CMAKE_CURRENT_BINARY_DIR}/c-backend-pointer-overwrite.iss")
file(WRITE "${pointer_overwrite}" [=[
fn same(p: i32 mut**): i32 mut** => p;
fn forward(p: i32 mut**): i32 mut** => same(p);
let outer = 42;
let result = {
    let inner = 0;
    let mut pointer = &inner;
    *forward(&mut pointer) = &outer;
    pointer
};
*result
]=])
compare_backends(pointer-overwrite "${pointer_overwrite}")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-initialized-addresses.c" addresses_c)
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-example-closures.c" closures_c)
if("${addresses_c}${closures_c}" MATCHES "bool initialized|isc_initialized|IscFlag|IscPointer|isc_live|weak_refs"
   OR addresses_c MATCHES "isc_allocate|IscOwner|union_size"
   OR NOT addresses_c MATCHES "int32_t const [*] isc_local[0-9]+_ptr")
    message(FATAL_ERROR "Plain pointers must lower to C pointers without ownership or initialization state")
endif()

set(defaults "${CMAKE_CURRENT_BINARY_DIR}/c-backend-default-paths.iss")
file(WRITE "${defaults}" [=[
struct Sample { value:i32 = 20 }
fn build(explicit:bool): Sample { Sample{ if explicit { _.value = 22; }; } }
assert(Sample{42}.value == 42);
assert(build(true).value == 22);
assert(build(false).value == 20);
Sample{}.value
]=])
compare_backends(default-paths "${defaults}")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-default-paths.c" defaults_c)
string(REGEX MATCHALL "bool isc_field_written[0-9]+" default_flags "${defaults_c}")
list(LENGTH default_flags default_flag_count)
if(NOT default_flag_count EQUAL 1)
    message(FATAL_ERROR "Only the constructor with a conditional field write needs a default-value flag")
endif()
check_runtime_diagnostic(overflow "2147483647 + 1" "i32 overflow")
check_runtime_diagnostic(bounds "let a = [1]; let i = 2; a[i]" "array index out of bounds")

set(module "${CMAKE_CURRENT_BINARY_DIR}/c-backend-exports.is")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/c-backend-exports.c")
set(harness "${CMAKE_CURRENT_BINARY_DIR}/c-backend-harness.c")
set(executable "${CMAKE_CURRENT_BINARY_DIR}/c-backend-exports${EXE_SUFFIX}")
file(WRITE "${module}" [=[
struct Counter { static mut stored: i32 = 40 }
#[export(c)] fn advance(step: i32): i32 {
    Counter::stored += step;
    Counter::stored
}
#[export(c)] fn reset() { Counter::stored = 40; }
#[export(c)] fn inverted(value: bool): bool => !value;
#[export(c)] fn square(value: f64): f64 => value * value;
fn apply(f: fn(f64): f64, value: f64): f64 => f(value);
#[export(c)] fn square_twice(value: f64): f64 => apply(square, square(value));
]=])
file(WRITE "${harness}" [=[
#include <stdbool.h>
#include <stdint.h>
extern int32_t advance(int32_t);
extern void reset(void);
extern bool inverted(bool);
extern double square(double);
extern double square_twice(double);
int main(void) {
    if (advance(2) != 42 || advance(1) != 43) return 1;
    reset();
    return advance(0) != 40 || inverted(true) || !inverted(false) || square(2.5) != 6.25 ||
           square_twice(3.0) != 81.0;
}
]=])
execute_process(COMMAND "${PROGRAM}" --emit-c -o "${generated}" "${module}"
    RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "C library emission failed: ${error}")
endif()
execute_process(COMMAND "${CC}" -x c -std=c11 -O2 "${generated}" -x c "${harness}" -o "${executable}" -lm
    RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "Generated exports failed to link: ${error}")
endif()
execute_process(COMMAND "${executable}" RESULT_VARIABLE status ERROR_VARIABLE error)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "C caller and generated library disagree: ${status} ${error}")
endif()

compare_backends(callable_values "${CMAKE_CURRENT_LIST_DIR}/../../examples/functions/callable_values.iss")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/c-backend-callable_values.c" callable_values)
if(callable_values MATCHES "IscOwner|IscClosure|isc_(allocate|retain|release)[(]" OR
   NOT callable_values MATCHES "isc_fn[0-9]+_call[(]")
    message(FATAL_ERROR "Expected explicit callable storage and a direct call")
endif()
compare_backends(intrinsics "${CMAKE_CURRENT_LIST_DIR}/../language/intrinsics.iss")
compare_backends(callable_dispatch "${CMAKE_CURRENT_LIST_DIR}/../language/callable_dispatch.iss")
