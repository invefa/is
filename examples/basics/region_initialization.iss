use select = fn(enabled: bool): i32 {
    let selected: i32;
    if enabled {
        selected = 42;
    } else {
        selected = 0;
    };
    selected
};

assert(select(true) == 42);
assert(select(false) == 0);

let first: i32;
loop {
    first = select(true);
    break;
};
assert(first == 42);
