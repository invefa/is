use mod "../../lib/math";
use Math = math;
use ExplicitMath = mod "../../lib/math.is";
assert_const<concept { Math <=> ExplicitMath }!>;
use mod "../../lib/math"::gcd;
use mod "../../lib/math.is"::{gcd as selected, clamp};
use Copy = Math::{gcd as gcd_copy, min};
use Copy;
assert(min(20, 22) == 20);
assert(Math::gcd(42, 56) == 14);
assert(gcd(12, 18) == 6);
assert(selected(12, 18) == gcd_copy(12, 18));
assert(clamp(50, 20, 42) == 42);

use mod "../../lib/types.is";
use Types = types;
use mod "../../lib/types"::{Pair as PairOf, ArrayOf};
use PairType = Types::Pair<i32, bool>;
assert_const<const PairType == PairOf<i32, bool>>;
let pair:PairType = _{42, true};
assert(pair.first == 42);
assert(pair.second);
assert_const<const ArrayOf<i32, 3> == i32[3]>;

use Cell = @const { done let mut:i32 = 42; };
use Cell;
assert(Cell == 42);
