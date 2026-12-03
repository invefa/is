struct S { a: i32 };
let x = S{1};

const ({ if true { x.a == x.S::a } else { false } })
// Replace the expression above with: assert(const x.a == x.S::a);
