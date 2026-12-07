fn make_reader() {
    let value = 42;
    let p = &value;
    fn(): i32 => *p
}

assert(make_reader()() == 42);
