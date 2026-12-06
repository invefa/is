// Each iteration has its own bindings. := updates an existing compile-time binding.
const Triangular = {
    use n = 0;
    use total = 0;
    #[comptime_loop_limit(100)]
    const while n < 100 {
        use n := const (n + 1);
        use total := const (total + n);
    };
    done total;
};
assert_const<Triangular == 5050>;

const FirstSquare = const loop { break const (7 * 7); };
assert_const<FirstSquare == 49>;
