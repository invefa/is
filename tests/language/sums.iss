use Answer = i32 | str;
use Expanded = bool | Answer;
assert_const<const (i32 | i32) == i32>;
assert_const<const Answer == (str | i32)>;
assert_const<const Expanded == ((str | bool) | i32 | i32)>;
assert_const<concept { Answer <=> ::Kinds::Type }!>;
use Marked = type i32 | str;
assert_const<const Marked != Answer>;
assert_const<!concept { Marked <=> ::Primitive::Sum }!>;
assert((40 | 2) == 42);
assert_const<(const |32u32, 8u32, 2u32|) == 42u32>;
assert(|(32 | 8), 2| == 42);
let mut evaluation_order = 0;
fn bit(value: i32, step: i32): i32 {
    evaluation_order = evaluation_order * 10 + step;
    value
}
assert(|bit(32, 1), bit(8, 2), bit(2, 3)| == 42 && evaluation_order == 123);
assert(|true, bit(0, 4) != 0| && evaluation_order == 123);
assert((true | (bit(0, 4) != 0)) && evaluation_order == 123);

use Listed = |i32, str|;
use Grouped = (|i32, str|);
use Nested = |i32, |bool, str| |;
use Combined = |i32, str| | bool;
use GroupedItem = |(i32 | str), bool|;
assert_const<const Listed == Answer>;
assert_const<const Grouped == Answer>;
assert_const<const |i32| == i32>;
assert_const<const |i32, i32| == i32>;
assert_const<const Nested == Expanded>;
assert_const<const Combined == Expanded>;
assert_const<const GroupedItem == Expanded>;
assert_const<concept { |i32, bool| => ::Kinds::Type }!>;
assert_const<concept { |i32, str| <=> Answer }!>;
use SelectType = form<T: type> => T;
assert_const<const SelectType<|bool, str|> == (bool | str)>;
assert_const<const |SelectType<bool | str>, i32| == Expanded>;
use Scoped = |use Local = form<X: i32 | str> => X in bool, i32|;
assert_const<const Scoped == |i32, bool|>;
use FromNominal = |type i32, str|;
use patt |type i32, str| as: type = FromNominal;

fn choose(flag: bool): i32 | str {
    if flag { 42 } else { "forty-two" }
}

fn inspect(value: Expanded): i32 {
    match value {
        i32(as n) => n,
        str("forty-two") => 42,
        str(_) | bool(_) => 0,
    }
}
assert(inspect(choose(true)) == 42);
assert(inspect(choose(false)) == 42);
assert(inspect(false) == 0);

let mut value: i32 | str = "other";
value = 42;
let wider: Expanded = value;
assert(inspect(wider) == 42);

let mut calls = 0;
fn counted(): Answer {
    calls += 1;
    "forty-two"
}
assert(inspect(counted()) == 42);
assert(calls == 1);

use Pair = (i32, bool);
use PairOrText = Pair | str;
fn unpack(value: PairOrText): Answer {
    match value {
        Pair((as n, true)) => n,
        Pair(_) | str(_) => "other",
    }
}
assert(inspect(unpack((42, true))) == 42);
assert(inspect(unpack((42, false))) == 0);

use BigPair = (i64, bool);
let tuple: BigPair | str = (42, true);
assert(match tuple { BigPair((as n, _)) => n == 42i64, str(_) => false });
use Zero = i64[0];
let array: Zero | str = [];
assert(match array { Zero([]) => true, str(_) => false });
struct Entry { n: i64 };
let record: Entry | str = _{42};
assert(match record { Entry(Entry { n: 42i64 }) => true, Entry(_) | str(_) => false });
let numeric: i32 | i64 = 42i64;
assert(match numeric { i64(as n) => n == 42i64, i32(_) => false });

use Empty = ();
use Maybe = i32 | Empty;
fn optional(flag: bool): Maybe {
    if flag { return 42; };
    return;
}
fn or_zero(value: Maybe): i32 {
    match value {
        i32(as n) => n,
        Empty() => 0,
    }
}
assert(or_zero(optional(true)) == 42);
assert(or_zero(optional(false)) == 0);
let skipped: Maybe = if false { 42 };
assert(or_zero(skipped) == 0);
let empty: Maybe = { calls += 1; };
assert(or_zero(empty) == 0);
assert(calls == 2);

use Chosen = const ({
    let value: Answer = 42;
    value
});
use patt i32(as number) = Chosen;
assert_const<number == 42>;
assert_const<!concept { Chosen <=> patt str(_) }!>;
assert_const<const ({
    let value: Expanded = Chosen;
    match value { i32(as n) => n, str(_) | bool(_) => 0 }
}) == 42>;
