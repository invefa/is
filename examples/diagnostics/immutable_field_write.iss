struct S { a: i32 };
let x = S{1};
x.a = 42;
assert(x.a == 42);
