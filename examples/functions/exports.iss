fn add(x: i32, y: i32): i32 => x + y;
#export(c, add, "add_i32")

#[export(c)] fn twice(x: i32): i32 => x * 2;

form Identity<T: ::Kinds::Type> => fn(x: T): T => x;
#[export(c, Identity<i32>, "identity_i32")]

assert(add(20, 22) == 42);
assert(twice(21) == 42);
