struct Pair<T> {
    first: T,
    second: T,
};

use MakePair = form<T: type>: type => struct {
    first: T,
    second: T,
};

assert_const<const Pair<i32> == MakePair<i32>>;
let pair: Pair<i32> = _{20, 22};
assert(pair.first + pair.second == 42);

use Increment = 1;
form Vector<T: type, N: const>: type {
    use length = const N + Increment;
    done T[length];
}

{
    use Increment = 2;
    assert_const<const Vector<i32, 2> == i32[3]>;
};

use NewType = form<T: type>: type => type T;
use First = NewType<i32>;
use Second = NewType<i32>;
assert_const<const First != Second>;

use MakeIdentity = form<T: type>: fn => fn(value: T): T => value;
use identity = MakeIdentity<i64>;
assert(identity(4294967296) == 4294967296i64);

form SelectFirst<A: type; B: type> => fn(a: A; b: B) => a;
let select = SelectFirst<i32><bool>;
assert(select(42)(true) == 42);
assert(SelectFirst<i32; bool>(42; true) == 42);
