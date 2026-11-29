// Precomposed e-acute and e followed by a combining accent are distinct names.
use café = 40;
use café = 2;
assert(café + café == 42);
assert_const<!(café == café)>;

let mut 𐐀 = 20;
use 東京١ = 𐐀;
東京١ += 22;
assert(𐐀 == 42);

struct 座標 {
    横:i32,
    縦:i32,
    use 位置 = 横;
};
let 点 = 座標{位置: 20, 縦: 22};
assert(const 座標::横 == 座標::位置);
assert(点.横 + 点.縦 == 42);
assert(点.座標::位置 == 点._::横);
