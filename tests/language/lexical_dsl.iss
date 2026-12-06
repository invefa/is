assert({ @_ { done 1; }; 2 } == 1);
const skipped = { const @_ { done 42; }; done 0; };
assert_const<skipped == 42>;
const computed_empty = { const @(@_) { done 42; }; done 0; };
assert_const<computed_empty == 42>;

form NameOf<> => @created;
use (NameOf<>)! = 42;
assert_const<created == 42>;
space Computed {
    pub use (NameOf<>)! = 42;
}
assert_const<Computed::created == 42>;

form AddUntilZero<Parts!: i32 ..., _!: patt 0>: const => Parts.0;
assert_const<(AddUntilZero 42 9 0) == 42>;
assert_const<AddUntilZero<42, 9, 0> == 42>;
form Prefix<A: i32, B!: i32>: const => const A + B;
assert_const<(Prefix<20, _> 22) == 42>;

fn choose(first!: i32, numbers!: i32 ..., last!: i32): i32 {
    first + numbers[0] + last
}
assert((choose 10 12 20) == 42);
assert(choose(10, 12, 20) == 42);
assert(choose(10, (12, 14)!, 20) == 42);

form Dollar<Hit!: (patt$ $$)>: const => 42;
assert_const<Dollar<${ $$ }> == 42>;
form Pair<A!: (patt$ $first), B!: (patt$ $second)>: const => 42;
assert_const<(Pair ${ first } ${ second }) == 42>;
form Parentheses<Hit!: (patt$ $( $))>: const => 42;
assert_const<Parentheses<${ () }> == 42>;
form Left<Hit!: (patt$ $()>: const => 42;
assert_const<Left<${ $( }> == 42>;
form Bracket<Hit!: (patt$ $[)>: const => 42;
assert_const<Bracket<${ $[ }> == 42>;
form Close<Hit!: (patt$ $])>: const => 42;
assert_const<Close<${ $] }> == 42>;
form RightBrace<Hit!: (patt$ $})>: const => 42;
assert_const<RightBrace<${ $} }> == 42>;

form Regular<N!: i32>: const => const N + 1;
form Token<P!: (patt$ _ as value)>: const => const P::value + 2;
form Apply<F: form>: const => (F 39);
assert_const<Apply<Regular> == 40>;
assert_const<Apply<Token> == 41>;
enum Created { use (NameOf<>)! = let:(); };
let variant: Created = Created::created();

use Name = ::Kinds::Name;
use Scope = ::Kinds::Scope;
use for = form<P!: (patt$ _ as n: Name #[highlight(keyword)] $of _ as collection {...} as body: Scope)> {
    @_ {
        let items = P::collection;
        let mut index: usize = 0;
        while index < items.len @_ {
            let (P::n)! = items[index];
            index += 1usize;
            @_ P::body;
        };
    }
};
let mut calls = 0;
fn collection(): i32[3] {
    calls += 1;
    [1, 2, 3]
}
let x = 100;
let mut total = 0;
for x of collection() {
    if x == 1 { continue; };
    total += x + 40;
    break;
};
assert(total == 42);
assert(calls == 1);
assert(x == 100);
let passed = {
    for n of [42] {
        assert_const<RightBrace<${ $} }> == 42>;
        done n;
    };
    0
};
assert(passed == 42);

fn must_not_execute(): i32 { assert(false); 0 }
use Discarded = const {
    #allow(unowned_region)
    let unused = must_not_execute();
    done i32;
};
use AlsoDiscarded = const { #[allow(unowned_region)] let unused = must_not_execute(); done i32; };
assert_const<concept { Discarded <=> AlsoDiscarded }!>;

use Word: token = $value;
use Input: tokens = ${value (20 + 22)};
use ReadValue = patt$ Word _ as value;
use Captured = patt ReadValue = Input;
assert_const<Captured::value == 42>;
form Read<P: ReadValue>: const => const P::value;
form Forward<X: tokens>: const => Read<X>;
assert_const<Forward<Input> == 42>;
use Alternate = patt$ $value _ as other;
use ReadAgain = patt Alternate = Input;
assert_const<ReadAgain::other == 42>;
use CloseToken = $};
use MatchClose = patt$ $};
use Accepted = patt MatchClose = CloseToken;
assert_const<concept { Accepted => space }!>;

use Same = patt$ _ as !pub seed $then seed as result;
use Matched = patt Same = ${42 then 42};
assert_const<Matched::result == 42>;
assert_const<!concept { Matched => patt space { use seed = _; ... } }!>;
