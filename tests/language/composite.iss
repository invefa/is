struct Point {
    x:i32,
    y:i32 = 22,
    use horizontal = x;
};
use FromPrimitive = struct {
    use x: ::Kinds::Region = let:i32;
    use y: ::Kinds::Region = let:i32 = 22;
    use horizontal = x;
};
assert_const<const Point == FromPrimitive>;
assert_const<const Point::x == Point::horizontal>;

let positional = Point{20, 22};
let named = Point{horizontal: 20};
let explicit = Point{_.x = 20; .y = _.x + 2;};
assert(positional.x + positional.y == 42);
assert(named.x + named.y == 42);
assert(explicit.Point::x + explicit._::y == 42);

use vertical = Point::y;
assert(positional.vertical == 22);
let mut spread_calls = 0;
fn spread_source(): Point { spread_calls += 1; Point{20, 0} }
let spread_with_alias = Point {
    spread_source()!;
    use selected = Point::y;
    _.selected = _.horizontal + 2;
};
assert(spread_with_alias.y == 22 && spread_calls == 1);
let spread_with_outer_alias = Point{positional!; _.vertical = 32;};
assert(spread_with_outer_alias.x == 20 && spread_with_outer_alias.y == 32);

space Types {
    pub struct Remote { value:i32 };
}
let imported = Types::Remote{42};
assert(imported.value == 42);

{
    use Point = i32;
    assert(named.x == 20);
};

let anonymous = (struct { unique:i32 }){42};
assert(anonymous.unique == 42);

use Entry = (point:Point, ready:bool);
let mut entry:Entry = (named, true);
assert(entry.point.x == entry.0.x);
assert(entry.(const 0).y == 22);
assert(entry.1 == entry.ready);
entry.0.x = 40;
assert(entry.point.x == 40);
assert(named.x == 20);

use Grid = i32[2;3];
assert_const<const Grid == i32[2][3]>;
assert_const<const Grid == (i32[3])[2]>;
assert_const<const Grid == i32^[3;2]>;
let mut rows:Grid = [[0, 1, 2], [10, 20, 42]];
assert(rows[1;2] == rows[1][2]);
let mut order = 0;
let cell = rows^[{ order = order * 10 + 2; 2 }; { order = order * 10 + 1; 1 }];
assert(cell == 42);
assert(order == 12);
let saved = rows[1][..];
let ptr = &mut rows;
(*ptr)[1;2] = 100;
assert(rows[1;2] == 100);
assert(saved[2] == 42);
assert(saved[1..2].len == 1usize);

let mut points = [Point{20}, Point{22}];
let mut point_index = 0;
let point_list = &mut points;
(*point_list)[point_index++].horizontal += points[1].x;
assert(points[0].x == 42 && point_index == 1);
const folded_update = ({
    let mut local_points = [Point{20}, Point{22}];
    let mut index = 0;
    local_points[index++].horizontal += local_points[1].x;
    local_points[0].x + index
});
assert_const<folded_update == 43>;

use Reading = enum { missing, ready(i32, bool) };
fn read(r:Reading) {
    match r {
        missing => 0,
        ready(as payload) => if(payload.1) payload.0 else 0,
    }
}
assert(read(Reading::ready(42, true)) == 42);
assert(read(Reading::ready((42, true))) == 42);
assert(read(Reading::missing()) == 0);

enum Parcel { point(Point) };
let packed_point = Parcel::point(20);
let primitive_point = Parcel{_.point = Point{20};};
assert(match packed_point { point(Point { x: 20, y: 22 }) => true, _ => false });
assert(match primitive_point { point(Point { x: 20, y: 22 }) => true, _ => false });

use Bits = union { word:u16, low:u8; };
let first = Bits{word: 256, .low = 42u8;};
let second = Bits{_.word = 256; low: 42u8};
assert(first.word == 298u16);
assert(second.word == first.word);

struct DefaultLeaf { value: i32 = 42 };
struct Parent { leaf: DefaultLeaf, bits: Bits };
assert((Parent{}).leaf.value == 42);
assert((Parent{();}).leaf.value == 42);
assert_const<const ((Parent{}).leaf.value == 42)>;
use PendingParent = Parent{};
assert_const<concept { PendingParent <=> patt Parent { leaf: DefaultLeaf { value: 42 }, ... } }!>;
let mut parent = Parent{();};
parent.bits.word = 42u16;
assert(parent.bits.word == 42u16);

enum Optional<T> { none, some(T) };
union NamedBits { word:u32, first:u8 };
space Toolkit { pub enum Status { ready }; }
type Distinct = i32;
assert_const<const Distinct != i32>;
assert_const<const Optional<i32> == enum { none, some(i32) }>;
let bits:NamedBits = _{word: 42};
assert(bits.first == 42u8);
use scope = 42;
assert(scope == 42);

use AnonBox = struct<T; U> { first: T, second: U };
use AnonPair = AnonBox<i32><bool>;
let anon_pair = AnonPair{42, true};
assert(anon_pair.first == 42 && anon_pair.second);
use DirectBox = (struct<T> { value: T })<i32>;
let direct_box = DirectBox{42};
assert(direct_box.value == 42);
use MakeEnum = enum<T> { missing, value(T) };
use MadeEnum = MakeEnum<i32>;
assert(match MadeEnum::value(42) { MadeEnum::value(as n) => n == 42, _ => false });
use MakeUnion = union<T> { value: T, byte: u8 };
use MadeUnion = MakeUnion<i32>;
let made_union = MadeUnion{value: 42};
assert(made_union.value == 42);
use MakeSpace = space<T> { pub use Item = T; };
use MadeSpace = MakeSpace<i32>;
assert_const<const MadeSpace::Item == i32>;
use Nominal = type<T> T;
use AnonymousNominal = Nominal<i32>;
assert_const<const AnonymousNominal != i32>;
// Designated items reserve their slots before positional entries and run in source order.
enum Slot { first, second(i32), third, fourth, fifth };
let mut index_order = 0;
fn array_input(value: i32) {
    index_order = index_order * 10 + value;
    value
}
let mut table: i32[Slot] = [array_input(1), _ => array_input(2),
                            second | fourth => array_input(3), first => array_input(4)];
assert(index_order == 1234);
assert(table[Slot::first] == 4 && table[Slot::third] == 1 && table[Slot::fifth] == 2);
assert(table[Slot::second(100)] == 3 && table[Slot::fourth] == 3);
let mut index_calls = 0;
fn selected_slot(): Slot {
    index_calls += 1;
    Slot::second(42)
}
table[selected_slot()] = 42;
assert(index_calls == 1 && table[Slot::second(0)] == 42);
let all_explicit: i32[2] = [_ => array_input(5), |0, 1| => array_input(6)];
assert(index_order == 12346 && all_explicit[0] == 6 && all_explicit[1] == 6);
let multidomain: i32[2][Slot] = [[_ => 8], [_ => 9]];
assert(multidomain[1][Slot::first] == 9);

use Indexed = i32[Slot];
use patt _[as Domain] = Indexed;
assert_const<concept { Domain <=> Slot, Indexed <=> type }!>;
assert_const<const Indexed != i32[5]>;
use FoldedTable = const ({
    let values: i32[Slot] = [_: 4, |first, second| => 8];
    values
});
assert_const<FoldedTable[Slot::second(4)] == 8 && FoldedTable[Slot::fourth] == 4>;
