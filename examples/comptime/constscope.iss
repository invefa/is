use Seed = 40;
use Build = @const {
    space {
        pub use answer = Seed + 2;
    }
};

use BuildRef = @Build!;

{
    use Seed = 1;
    use BuildRef!;
    assert_const<answer == 42>;
    assert(Seed == 1);
};

use Scalar = const { done i64; };
assert(const Scalar == i64);

const Folded = {
    const base = 20;
    const offset = 22;
    done base + offset;
};
assert_const<Folded == 42>;

use Kept: ::Kinds::Scope = const if (true) {{ 42 }} else { 0 };
use SelectedType = const if (true) const { done i32; } else i64;
let answer: SelectedType = Kept;
assert(answer == 42);

let mut count = 0;
fn initial() {
    count += 1;
    20
}
use Store: ::Kinds::Expr = const {
    let mut x = initial();
    done x = x + 22;
};
assert(count == 0);
assert(Store == 42);
assert(Store == 42);
assert(count == 2);
