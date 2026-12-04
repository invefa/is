use Reading = |i32, str|;
use WithStatus = Reading | bool;
use HasText = patt |str, ..?| as: type;

fn read(ok: bool): Reading {
    if ok { 42 } else { "unavailable" }
}

fn code(result: WithStatus): i32 {
    // Select an alternative by type, then match its payload inside parentheses.
    match result {
        i32(as value) => value,
        str(_)       => -1,
        bool(_)      => -2,
    }
}

assert_const<const (i32 | i32) == i32>;
assert_const<const (str | i32) == Reading>;
assert_const<concept { Reading <=> patt |str, i32| as: type }!>;
assert_const<concept { WithStatus <=> HasText }!>;
assert(code(read(true)) == 42);
let widened: WithStatus = read(false);
assert(code(widened) == -1);
assert(code(false) == -2);

use Pair = (i32, bool);
let input: Pair | str = (42, true);
let result = match input {
    Pair((as n, true)) => n,
    Pair(_) | str(_)   => 0,
};
assert(result == 42);

// The numeric suffix selects the i64 alternative.
let wide: i32 | i64 = 42i64;
assert(match wide {
    i64(as n) => n == 42i64,
    i32(_)    => false,
});
