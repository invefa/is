struct S {
    value: i32;
    enabled: bool = true;
    use alias = value;
};

let mut x = S{20};
let y: S = _{21};

x.alias = x.S::value + 1;

assert(const x.value == x._::alias);
assert(const x.value != y.value);
assert(x.value == 21);
assert(x.value == y.value);
x.enabled = false;
assert(!x.enabled);
assert(y.enabled);

struct Outer {
    inner: S,
};

let mut outer = Outer{S{0}};
outer.inner.value = 42;
assert(outer.inner.value == 42);
