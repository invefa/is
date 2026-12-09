#[intrinsic(i32)] type Word = ...;
#[intrinsic(add)] fn add_words(a: Word, b: Word): Word => ...;

fn future(): Word { ... }
type Opaque = ...;

fn apply(f: fn(i32, i32):i32): i32 => f(20, 22);
assert(add_words(20, 22) == 42 && apply(add_words) == 42);

{
    use patt: (as: i32) >= (as: i32) => #[intrinsic(less)] fn(i32, i32): bool { ... };
    assert(20 >= 22);
    assert(const (22 >= 20));
};
assert(22 >= 20);
