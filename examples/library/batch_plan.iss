use Math = mod "../../lib/math.is";
use Text = mod "../../lib/text.is";
use Types = mod "../../lib/types.is";

use Plan = i32^Types::Pair<str>;
let mut plan: Plan = _{97, ""};

let group_size = Math::gcd(12, 18);
let workers = 3->Math::pow(2)->Math::clamp(1, 8);

plan.first = plan.first->Math::ceil_div(group_size);
plan.second = plan.second->Text::or_else("待分配");

assert(plan.first == 17);
assert(plan.second == "待分配");
assert(workers == 8);
assert(Text::or_else("已分配", "待分配") == "已分配");

// A compile-time capacity can describe the corresponding array type.
use Capacity = i32^Types::ArrayOf<8>;
assert_const<const Capacity == i32[8]>;
assert_const<const Plan == Types::Pair<i32,str>>;
