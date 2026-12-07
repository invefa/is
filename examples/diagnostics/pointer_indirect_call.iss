use Pointers = mod "../functions/pointer_ops.is";

// The callback's type alone does not establish where it returns a pointer from.
fn apply(callback: fn(i32*): i32*, p: i32*): i32* => callback(p);
let value = 42;
assert(*apply(Pointers::same, &value) == 42);
