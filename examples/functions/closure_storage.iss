// The call borrows an existing region for the duration of the call.
fn borrowed_counter(start: i32): i32 {
    let mut current = start;
    fn next(): i32 => ++current;
    assert(next() == 41);
    next()
}
assert(borrowed_counter(40) == 42);

// An explicit by-value environment can leave its defining function.
struct AddEnv { amount: i32 };
fn make_add(amount: i32): AddEnv => AddEnv{amount};
fn add(env: AddEnv, input: i32): i32 => env.amount + input;
let add20 = make_add(20);
assert(add(add20, 22) == 42);

// Two operations can share caller-owned storage through ordinary pointers.
struct CounterEnv { current: i32 };
fn step(env: mut CounterEnv*): i32 => ++(*env).current;
fn reset(env: mut CounterEnv*, current: i32) { (*env).current = current; }
let mut shared = CounterEnv{40};
let step_env = &mut shared;
let reset_env = &mut shared;
assert(step(step_env) == 41);
reset(reset_env, 41);
assert(step(step_env) == 42);
