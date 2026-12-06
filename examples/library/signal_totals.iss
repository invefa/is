enum Signal { reading(i32), reset, ignored }

fn accumulate(records: Signal[]): i32 {
    let mut total = 0;
    let output = &mut total;
    let mut index: usize = 0;
    while index < records.len {
        match records[index] {
            Signal::reading(as value) => { *output = *output + value; },
            Signal::reset() => { *output = 0; },
            Signal::ignored() => (),
        };
        index += 1usize;
    };
    total
}

let records = [
    Signal::reading(30),
    Signal::reset(),
    Signal::reading(20),
    Signal::ignored(),
    Signal::reading(22),
];
assert(accumulate(records[..]) == 42);
assert(accumulate(records[0..1]) == 30);
