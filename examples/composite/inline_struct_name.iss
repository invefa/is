let x: struct S { a: i32 } = S{42};
assert(x.a == 42);

let other: S = S{21};
assert(other.S::a == 21);
