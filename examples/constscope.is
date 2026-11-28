use Seed = 40;
use Build = @const {
    space {
        pub use answer = Seed + 2;
    }
};

use BuildRef = (@Build)!;

{
    use Seed = 1;
    use BuildRef!;
    assert_const<answer == 42>;
    assert(Seed == 1);
};

use Scalar = const { done i64; };
assert(const Scalar == i64);
