use Scope = pattern { _ };
use S: Scope = { 42 };
assert(S == 42);
assert_const<concept { S <=> Scope, S => i32 }>;
assert_const<!concept { i32 <=> Scope }>;
assert_const<concept { S <=> ::Kinds::Scope }>;

use Delayed = @const { done 42; };
assert_const<concept { @:Delayed <=> pattern const { _ } }>;
assert_const<!concept { @:Delayed <=> Scope }>;

use Literal = pattern const _;
use pending = [20 + 22, 3];
const folded = [20 + 22, 3];
assert_const<concept { folded <=> Literal, pending <=> ::Kinds::Construct }>;
assert_const<!concept { pending <=> Literal }>;
assert_const<concept { folded <=> ::Kinds::Expr, i32 <=> ::Kinds::Type }>;

form RegionOf<T: ::Kinds::Type>: ::Kinds::Pattern => pattern let: T;
use I32Region = RegionOf<i32>;
let mut original: i32 = 20;
use pattern I32Region as alias = original;
alias += 22;
assert(original == 42);
assert_const<concept { original <=> I32Region, original => i32 }>;
assert_const<!concept { original <=> i32 }>;

use pattern I32Region as fresh = const { let mut x: i32 = 20; done x; };
fresh += 22;
assert(fresh == 42);

form FitsI32<X: pattern _>: bool => concept { X => i32 };
use tracked: FitsI32 = original;
assert_const<concept { tracked => FitsI32 }>;
assert_const<!concept { i32 => FitsI32 }>;
assert_const<concept { 42 <=> i32, 42 => pattern (_: i32) }>;

use a_name = 42;
assert_const<concept { @a_name <=> pattern @a_name }>;
use pattern (as A, as B, ...) = (i32, bool, str);
assert_const<concept { A <=> i32, B <=> bool }>;
assert_const<!concept { (i32, bool, str) <=> pattern (as one, as two) }>;

use Pair = pattern (as a: i32, _: i32 as b);
let mut calls = 0;
fn pair() {
    calls += 1;
    (20, 22)
}
let pattern Pair = pair();
assert(a + b == 42);
assert(calls == 1);
let mut pattern (as x: FitsI32, ...) = pair();
x += 22;
assert(x == 42);
assert(calls == 2);

use Pick = pattern ((0, as n) | (as n, 0));
fn pick(value: (i32, i32)) {
    match value {
        Pick => n,
        _ => 0,
    }
}
assert(pick((0, 42)) == 42);
assert(pick((42, 0)) == 42);
assert(pick((1, 2)) == 0);
assert((match (1, 42) { (1, as ordered) | (as ordered, _) => ordered }) == 42);
assert(match true { true => 42, false => 0 } == 42);

enum Reading { missing, got(i32, bool) };
fn reading_value(reading: Reading) {
    match reading {
        Reading::got((as n, true)) => n,
        Reading::got(_) | Reading::missing() => 0,
    }
}
assert(reading_value(Reading::got(42, true)) == 42);
assert(reading_value(Reading::got(42, false)) == 0);
assert(reading_value(Reading::missing()) == 0);

use before = i32;
use Fixed = pattern before;
use before := bool;
assert_const<concept { i32 <=> Fixed }>;
assert_const<!concept { bool <=> Fixed }>;

use space_of = space { pub use num = 42; };
assert_const<!concept { space_of::absent => i32 }>;

use Built = const {
    use pattern (_ as Local: ::Kinds::Type, ...) = (i32, bool);
    done Local;
};
assert_const<concept { Built <=> i32 }>;
assert((let pattern (as p, as q) = (20, 22) in p + q) == 42);
