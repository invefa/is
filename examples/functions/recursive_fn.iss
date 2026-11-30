use Math = space {
    pub use sum = impl;
    use impl = fn(n: i32): i32 => if(n == 0) 0 else n + sum(n - 1);
};

assert(Math::sum(0) == 0);
assert(Math::sum(6) == 21);
