use T = (flag: bool, count: i32);
use count = 0;
use i = 0;

let from_member: T.count = 42;
let from_scope: T.(count) = true;
let from_expression: T.(i + 1) = 1;

assert(from_scope);
assert(from_member == 42);
assert(from_expression == 1);
assert(const T::count == 1);
assert(const T.T::count == T.1);
