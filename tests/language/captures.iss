fn nested(x: i32) {
    fn() { fn(y: i32) => x + y }
}

let intermediate = nested(20);
let inner = intermediate();
assert(inner(22) == 42);

struct Box { value: i32 };
fn pair() {
    let mut box = Box{40};
    let increase = fn() => ++box.value;
    let read = fn() => box.value;
    (increase, read, &box.value)
}

let keep = pair();
assert((keep.0)() == 41);
assert(*(keep.2) == 41);
assert((keep.1)() == 41);

let mut saved = [fn(): i32 => 0, fn(): i32 => 0];
let mut i = 0;
while i < 2 {
    let value = i;
    saved[i] = fn() => value;
    ++i;
};
assert(saved[0]() == 0);
assert(saved[1]() == 1);

fn frozen() {
    let mut n = 0;
    use original = n;
    let read = fn() => original;
    let n = 42;
    original = 41;
    assert(n == 42);
    read
}
assert(frozen()() == 41);

fn Proto(a: i32; i32): i32;
let ignore_last = Proto => a;
assert(ignore_last(42; 0) == 42);
