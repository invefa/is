use word: ::Kinds::Type = const { done i32; };
use Scaled = use Inner = i32 in const Inner;
let n: Scaled = 42;
assert(n == 42);

fn runtime() => 42;
use Kept: ::Kinds::Scope = const if (true) { runtime() } else missing;
assert(Kept == 42);
use Open = const if (true) const { done i32; } else missing;
use Closed = const if true { done i32; } else { missing; };
assert_const<const word == Open>;
assert_const<const Open == Closed>;

const Folded = {
    const a = 20;
    const b = 22;
    done a + b;
};
assert_const<Folded == 42>;

let mut effects = 0;
fn initial() {
    effects += 1;
    20
}
const Ignored = {
    let hidden = initial();
    done 42;
};
assert_const<Ignored == 42>;
assert(effects == 0);

use Work: ::Kinds::Expr = const {
    let mut x = initial();
    done x = x + 22;
};
assert(effects == 0);
Work;
Work;
assert(effects == 2);

const FirstWrite = {
    let x:i32;
    done (x = 42);
};
FirstWrite;
(let mut=1) = 2;
(let:i32) = 42;

use Storage = const { let mut x = 20; done x; };
Storage = 42;
assert(Storage == 42);

use { first = 20, second = first + 22, };
use left = 20, right = left + 22;
assert(second == right);
assert((use { a = 20, b = a + 22 } in b) == 42);
assert((use a = 20, b = a + 22 in b) == 42);
