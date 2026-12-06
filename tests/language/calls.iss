use Combine = fn(i32; i32):i32;
use CombineProto = fn(left:i32; right:i32):i32;
fn NamedProto(left:i32, right:i32):i32;
fn NamedType(i32, i32):i32;
use Renamed = NamedType(x, y);
use from_arrow = NamedProto => left * 10 + right;
use from_block = Renamed {
    let doubled = x * 10;
    doubled + y
};
assert(from_arrow(4, 2) == 42);
assert(from_block(4, 2) == 42);
fn identity<T>(value:T):T { value }
assert(identity<i32>(42) == 42);
assert_const<const (CombineProto,).0 == Combine>;

fn combine(left:i32; right:i32) { left * 10 + right }
use other = fn(left:i32, right:i32) => left * 10 + right;
assert(other(4, 2) == combine(4; 2));
assert(combine(4)(2) == 42);
assert((4->combine)(2) == other(4, 2));

fn select(state:mut i32*):Combine {
    *state = 1;
    fn(left:i32): (fn(i32):i32) {
        assert(*state == 2);
        *state = 3;
        fn(right:i32) => left * 10 + right
    }
}

let mut state = 0;
let dynamic = (select(&mut state))(
    { assert(state == 1); state = 2; 4 }
)(
    { assert(state == 3); state = 4; 2 }
);
assert(dynamic == 42);
assert(state == 4);

use from_grouped_proto = CombineProto { left * 10 + right };
let choices:Combine[2] = [combine, from_grouped_proto];
fn apply(f:CombineProto) { f(4; 2) }
assert(apply(choices[0]) == 42);
assert(apply(choices[1]) == 42);

form CombineValues<A: ::Kinds::Literal; B: ::Kinds::Literal> => const A * 10 + B;
use CombineFour = CombineValues<4>;
assert_const<CombineFour<2> == CombineValues<4; 2>>;
assert_const<CombineValues<4><2> == 42>;
assert_const<(4^CombineValues)<2> == 42>;

form MakeAdder<A: ::Kinds::Literal> => form<B: ::Kinds::Literal> => const A + B;
assert_const<(MakeAdder<40>)<2> == 42>;
assert_const<CombineValues<const 8 >> 1><const 1 << 1> == 42>;
assert_const<CombineValues<CombineValues<0; 4>; 2> == 42>;

form Select<T: ::Kinds::Type; N:T> => N;
assert_const<Select<i32; 42> == 42>;

fn add_three(a:i32, b:i32; c:i32; d:i32):i32 { a + b + c + d }
assert(add_three(10, 12)(8; 12) == 42);

use MakeIdentity = fn<T>(x: T): T => x;
use anonymous_identity = MakeIdentity<i32>;
assert(anonymous_identity(42) == 42);
use MakeProto = fn<T>(x: T): T;
use CopyI32 = MakeProto<i32>;
use copy_i32 = CopyI32 => x;
assert(copy_i32(42) == 42);

fn with_exit(): i32 => done 42;
assert(with_exit() == 42);
form WithComptimeExit<> => done i32;
assert_const<const WithComptimeExit<> == i32>;
form WithScopedExit<> => use T = i32 in done T;
assert_const<const WithScopedExit<> == i32>;
fn branch_exit(flag: bool): i32 => if (flag) done 42 else 0;
assert(branch_exit(true) == 42 && branch_exit(false) == 0);

let recurse = fn(n: i32): i32 {
    if (n == 0) 1 else n * _(n - 1)
};
assert(recurse(5) == 120);

fn RecursiveProto(n: i32): i32;
use from_proto = RecursiveProto {
    if (n == 0) 0 else _(n - 1) + 1
};
assert(from_proto(42) == 42);

struct RecursiveValue { pub value:i32 };
let nested_self = fn(n: i32): i32 {
    use Again = _;
    if (n == 0) return 0;
    let _ = 10;
    let value = RecursiveValue {
        use Me = _;
        Me.RecursiveValue::value = Again(n - 1) + 1;
    };
    value.value
};
assert(nested_self(42) == 42);

let mut discarded_calls = 0;
fn discarded_initial() {
    discarded_calls += 1;
    42
}
let _ = discarded_initial();
let discarded_initial() as _;
assert(discarded_calls == 2);
