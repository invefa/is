space Library {
    use Seed = 40;
    pub fn answer(x: i32 = Seed + 2): i32 => x;
}
assert(Library::answer() == 42);
assert(Library::answer(_) == 42);

fn slots(a: i32 = 10, b: i32, c: i32 = 20): i32 => a + b + c;
assert(slots(_, 12, _) == 42);
assert(slots(_, 12) == 42);
assert(12->slots(_, _, _) == 42);
assert(10->slots((_), 12) == 42);

form typeof<x: T, T?: type> => T;
assert(const typeof<42i64> == i64);
form Choice<T?: type = i32> => T;
assert(const Choice<> == i32);
form FromDefault<T?: type = i32, x: T = 42i64> => T;
assert(const FromDefault<> == i64);
form Insert<T?: type, x:T> => x;
assert_const<42^Insert<_, _> == 42>;
assert_const<42^Insert<_, (_)> == 42>;

fn increment<T?: type>(x: T) => x + 1;
assert(increment(123) == 124);
assert(increment<_>(123) == 124);

use twice => fn(x: i32) => x + x;
use twice => fn(x: bool) => x;
assert(twice(21) == 42);
assert(twice(true));

use Select => form<X: i32> => 42;
use Select => form<X: bool> => 0;
assert_const<Select<1> == 42>;
assert_const<Select<false> == 0>;

use Specific => form<X: i32> => 0;
use Specific => form<X: (patt 1)> => 42;
assert_const<Specific<1> == 42>;
assert_const<Specific<2> == 0>;

use SelectLater => form<X: i32> => form<Y: bool> => 0;
use SelectLater => form<X: i32> => form<Y: i32> => 42;
assert_const<SelectLater<1><2> == 42>;
assert_const<SelectLater<1; false> == 0>;

use forward => form<> => form<T?: type> => fn(x: T) => x;
use forward => fn(x: bool, y: bool) => x && y;
assert(forward(42i64) == 42i64);
assert(forward(true, true));

use late => form<X: i32> => form<Y: i32> => fn(n: i32) => n + X + Y;
use late => form<X: i32> => form<Y: bool> => fn(n: bool) => n && Y;
assert(late<20><2>(20) == 42 && late<20><true>(true));

space Capture {
    fn secret(x: i32) => x + 1;
    pub fn visible(x: i32) => x + 1;
    pub use ExposedCall = visible(41);
    use HiddenCall = secret(41);
    use patt: ((as Local)(...)) = HiddenCall;
    pub use LocalCall = Local(41);
}
use patt: ((as Visible)(...)) = Capture::ExposedCall;
assert(Visible(41) == 42);
assert(Capture::LocalCall == 42);

fn numbered(x: i32): i32 => x + 1;
use original = numbered;
fn numbered(x: bool): bool => !x;
assert(original(41) == 42);
assert(numbered(41) == 42 && numbered(false));

form Pick<X: i32> => 42;
form Pick<X: bool> => 0;
assert_const<Pick<1> == 42>;
assert_const<Pick<false> == 0>;
use Combined => Pick!;
assert_const<Combined<1> == 42>;

struct Point { x:i32, y:i32 }
use patt: (as: Point) + (as: Point)
    => fn point_add(a: Point, b: Point) => Point{a.x + b.x, a.y + b.y};
fn point_sub(patt: _ as a: Point - _ as b: Point): Point => Point{a.x - b.x, a.y - b.y};
use PointAddition = fn(patt: _ as a: Point + _ as b: Point): Point;
assert_const<concept { PointAddition => patt fn(a: Point, b: Point): Point }!>;
let p = Point{20, 30} + Point{22, 12};
let q = p - Point{20, 22};
assert(p.x == 42 && p.y == 42 && q.x == 22 && q.y == 20);

use patt: (as: Point) * (as: Point)
    => form<> => form<> => fn(a: Point, b: Point) => Point{a.x * b.x, a.y * b.y};
let scaled = Point{6, 7} * Point{7, 6};
assert(scaled.x == 42 && scaled.y == 42);

{
    use patt: (as: i32) + (as: i32) => fn(a: i32, b: i32) => a - b;
    assert(44 + 2 == 42);
    assert((const (20 + 22) == 42) && (const { 20 + 22 } == 42));
};
assert(40 + 2 == 42);
