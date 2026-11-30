use Math = mod "../../lib/math.is";
use mod "../../lib/math"::gcd;
use mod "../../lib/math.is"::{gcd as selected, clamp};
use Copy = Math::{gcd as gcd_copy, min};
use Copy::{gcd_copy};
assert(Math::gcd(42, 56) == 14);
assert(gcd(12, 18) == 6);
assert(selected(12, 18) == gcd_copy(12, 18));
assert(clamp(50, 20, 42) == 42);

use Types = mod "../../lib/types.is";
use mod "../../lib/types"::{Pair as PairOf, ArrayOf};
use PairType = Types::Pair<i32, bool>;
assert_const<const PairType == PairOf<i32, bool>>;
let pair:PairType = _{42, true};
assert(pair.first == 42);
assert(pair.second);
assert_const<const ArrayOf<i32, 3> == i32[3]>;
