fn counter(start: i32) {
    let mut n = start;
    fn(): i32 { ++n }
}

let a = counter(20);
let same = a;
let other = counter(20);
assert(a() == 21);
assert(same() == 22);
assert(other() == 21);

fn add(a: i32; b: i32): i32 => a + b;
let add20 = add(20);
assert(add20(22) == 42);
assert(add(20)(22) == 42);
assert(add(20; 22) == 42);

fn make_pair(start: i32) {
    let mut n = start;
    use alias = n;
    use deferred = alias + 1;
    let saved = n;
    (fn() => ++n, fn() => deferred + saved)
}

let pair = make_pair(20);
assert((pair.0)() == 21);
assert((pair.1)() == 42);

fn make_recursive(start: i32) {
    let mut n = start;
    use step = fn(left: i32): i32 {
        if left == 0 { n } else {
            n += 1;
            _(left - 1)
        }
    };
    step
}

let recursive = make_recursive(40);
assert(recursive(2) == 42);
assert(recursive(1) == 43);

fn register() {
    use idle = fn(_: bool): i32 => 0;
    let mut slot = idle;
    let callback = fn(again: bool): i32 => if (again) slot(false) else 42;
    let install = fn() { slot = callback; };
    let unregister = fn() { slot = idle; };
    let dispatch = fn(): i32 => slot(true);
    (install, unregister, dispatch)
}

let registration = register();
registration.0();
assert(registration.2() == 42);
registration.1();
assert(registration.2() == 0);
