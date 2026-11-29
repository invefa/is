use Combine = fn(i32, i32):i32;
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
assert(combine(4, 2) == combine(4; 2));
assert(combine(4)(2) == 42);
assert(4->combine(2) == other(4, 2));

fn select(state:i32*):Combine {
    *state = 1;
    combine
}

let mut state = 0;
let dynamic = (select(&state))(
    { assert(state == 1); state = 2; 4 }
)(
    { assert(state == 2); state = 3; 2 }
);
assert(dynamic == 42);
assert(state == 3);

let choices:Combine[2] = [combine, other];
fn apply(f:CombineProto) { f(4; 2) }
assert(apply(choices[0]) == 42);
assert(apply(choices[1]) == 42);

form CombineValues<A:literal; B:literal> => const A * 10 + B;
assert_const<CombineValues<4, 2> == CombineValues<4; 2>>;
assert_const<CombineValues<4><2> == 42>;
assert_const<4^CombineValues<2> == 42>;

form MakeAdder<A:literal> => form<B:literal> => const A + B;
assert_const<(MakeAdder<40>)<2> == 42>;
assert_const<CombineValues<const 8 >> 1><const 1 << 1> == 42>;
assert_const<CombineValues<CombineValues<0, 4>, 2> == 42>;
