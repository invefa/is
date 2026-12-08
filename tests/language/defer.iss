fn mark(target: mut i32*, n: i32) {
    *target = *target * 10 + n;
}

fn early(target: mut i32*): i32 {
    defer mark(target, 1);
    {
        defer mark(target, 2);
        let digit = 3;
        defer mark(target, digit);
        return *target + 42;
    };
    defer mark(target, 9);
    0
}

let mut trace = 0;
assert(early(&mut trace) == 42);
assert(trace == 321);

trace = 0;
let result = {
    let mut local = 1;
    defer {
        mark(&mut trace, local);
        done;
    }
    local = 4;
    done trace + 42;
};
assert(result == 42 && trace == 4);

trace = 0;
let mut index = 0;
let loop_result = loop {
    defer mark(&mut trace, index);
    index += 1;
    if (index == 1) continue;
    break trace + 41;
};
assert(loop_result == 42 && trace == 12);

fn read_before_cleanup(target: mut i32*): i32 {
    defer mark(target, 7);
    *target
}

trace = 4;
assert(read_before_cleanup(&mut trace) == 4 && trace == 47);
