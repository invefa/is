struct Box { n:i32 }
fn get(patt: (as value: Box)()): i32 => value.n;
struct Pair { first: Box, second: Box }
use patt: (as: Pair)[(as: bool)] => form<> => form<> => fn(p: Pair, i: bool): Box
    => if i { p.first } else { p.second };
assert(Pair{Box{42}, Box{0}}[true]() == 42);

use patt: (as: Box)((as: i32), (as: i32))
    => form<T?:type> => fn(value: T, a: i32, b: i32 = 2): i32 => value.n + a + b;
let b = Box{20};
assert(b(20) == 42);
assert(b((20, 2)!) == 42);
