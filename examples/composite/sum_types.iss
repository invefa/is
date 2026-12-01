use Reading = i32 | str;
use WithStatus = Reading | bool;

fn read(ok: bool): Reading {
    if ok { 42 } else { "unavailable" }
}

fn code(result: WithStatus): i32 {
    match result {
        i32(as value) => value,
        str(_)       => -1,
        bool(_)      => -2,
    }
}

assert_const<const (i32 | i32) == i32>;
assert_const<const (str | i32) == Reading>;
assert(code(read(true)) == 42);
assert(code(read(false)) == -1);
assert(code(false) == -2);

use Pair = (i32, bool);
let input: Pair | str = (42, true);
let result = match input {
    Pair((as n, true)) => n,
    Pair(_) | str(_)   => 0,
};
assert(result == 42);
