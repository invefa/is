struct S {
    static mut total: i32 = 0,
    value: i32,
};
struct Same {
    static mut total: i32 = 0,
    value: i32,
};

let x = S{1};
let y = Same{2};
let mut observed = 0;

use bump = fn(): () {
    S::total = S::total + 1;
};

bump();
assert(x.total == 1);
assert(y.total == 1);

x.total = y.total + 41;
assert(S::total == 42);

let by_type = {
    observed = observed + 1;
    x
}.total;
assert(by_type == 42);
assert(observed == 0);
