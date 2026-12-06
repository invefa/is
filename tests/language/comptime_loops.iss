const Total = {
    use i = 0;
    use total = 0;
    #[comptime_loop_limit(100)]
    const while i < 100 {
        use total := const (total + i);
        use i := const (i + 1);
    };
    done total;
};
assert_const<Total == 4950>;

const Exits = {
    use i = 0;
    const loop@outer {
        use i := const (i + 1);
        if (i < 3) continue:outer;
        const loop { break:outer i + 39; };
    }
};
assert_const<Exits == 42>;

const Unentered = {
    #[comptime_loop_limit(0)]
    const while false { assert(false); } else { 42 }
};
assert_const<Unentered == 42>;

const Shadow = {
    use i = 42;
    const loop {
        use i = 10;
        use i := const (i + 1);
        if (i == 11) break;
    };
    done i;
};
assert_const<Shadow == 42>;
