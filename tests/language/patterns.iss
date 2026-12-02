use Scope = pattern { ... };
use S: Scope = { 42 };
assert(S == 42);
assert_const<concept { S <=> Scope, S => i32 }!>;
assert_const<!concept { i32 <=> Scope }!>;
assert_const<concept { S <=> ::Kinds::Scope }!>;
use pattern { ... } as captured_scope = S;
assert_const<concept { captured_scope <=> S }!>;

use Delayed = @const { done 42; };
assert_const<concept { @:Delayed <=> pattern const { ... } }!>;
assert_const<!concept { @:Delayed <=> Scope }!>;

use Literal = pattern const _;
use pending = [20 + 22, 3];
const folded = [20 + 22, 3];
assert_const<concept { folded <=> Literal, pending <=> ::Kinds::Construct }!>;
assert_const<!concept { pending <=> Literal }!>;
assert_const<concept { folded <=> ::Kinds::Expr, i32 <=> ::Kinds::Type }!>;

form RegionOf<T: ::Kinds::Type>: ::Kinds::Pattern => pattern let: T;
use I32Region = RegionOf<i32>;
let mut original: i32 = 20;
use pattern I32Region as alias = original;
alias += 22;
assert(original == 42);
assert_const<concept { original <=> I32Region, original => i32 }!>;
assert_const<!concept { original <=> i32 }!>;

use pattern I32Region as fresh = const { let mut x: i32 = 20; done x; };
fresh += 22;
assert(fresh == 42);

concept FitsI32<X: pattern _> { X => i32 };
use tracked: FitsI32 = original;
assert_const<concept { tracked => FitsI32 }!>;
assert_const<!concept { i32 => FitsI32 }!>;
assert_const<concept { 42 <=> i32, 42 => pattern (_: i32) }!>;

use a_name = 42;
assert_const<concept { @a_name <=> pattern @a_name }!>;
use pattern (as A, as B, ...) = (i32, bool, str);
assert_const<concept { A <=> i32, B <=> bool }!>;
assert_const<!concept { (i32, bool, str) <=> pattern (as one, as two) }!>;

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
assert_const<concept { i32 <=> Fixed }!>;
assert_const<!concept { bool <=> Fixed }!>;

use space_of = space { pub use num = 42; };
assert_const<!concept { space_of::absent => i32 }!>;

use Built = const {
    use pattern (_ as Local: ::Kinds::Type, ...) = (i32, bool);
    done Local;
};
assert_const<concept { Built <=> i32 }!>;
assert((let pattern (as p, as q) = (20, 22) in p + q) == 42);

use pair_array = [20, 22];
use pattern [as first, _: i32 as second] = pair_array;
assert_const<first + second == 42>;
assert_const<!concept { pair_array <=> pattern [as only] }!>;
assert_const<!concept { i32[2] <=> pattern [...] }!>;
let empty: i32[0] = [];
assert((match empty { [] => 42 }) == 42);
assert(match const [20 + 22, 0] { [42, ...] => true, _ => false });
assert_const<concept { (const [[20 + 22]]) <=> pattern [[42]] }!>;

struct Point {
    x: i32,
    y: i32 = 22,
    use horizontal = x;
};
use XField = pattern struct { horizontal: (let: i32) as field, ... };
use pattern XField = Point;
assert_const<concept { field <=> Point::x }!>;
assert_const<!concept { Point <=> pattern struct { x: let: i32 } }!>;
assert_const<!concept { Point <=> pattern struct { absent: _, ... } }!>;
assert_const<!concept { Point <=> pattern struct { x: _, horizontal: _ } }!>;

use raw = Point{20};
use pattern Point { horizontal: as raw_x, y: as default_y } = raw;
assert_const<default_y + raw_x == 42>;
use folded_point = const Point { x: 20 };
assert_const<concept { folded_point <=> pattern Point { x: 20, y: 22 } }!>;
assert_const<!concept { Point <=> pattern Point { x: _, ... } }!>;

fn read_points() {
    calls += 1;
    [Point{20}, Point{0, 1}]
}
let pattern [Point { x: as px, y: as py }, ...] = read_points();
assert(px + py == 42);
assert(calls == 3);
assert(match read_points() {
    [Point { horizontal: 21, ... }, ...] => 0,
    [Point { y: as n, x: 20, ..? }, Point { ..., y: 1 }] => n + 20,
    _ => 0,
} == 42);
assert(calls == 4);
assert_const<const (match (Point{20}) { Point { x: as n, y: 22 } => n + 22, _ => 0 } == 42)>;

concept Always {};
use Closed: ::Kinds::Concept = Always;
assert_const<Closed!>;
assert_const<concept { Closed <=> Always }!>;
use DelayedCheck = concept { unavailable_name => i32 };
use Empty = space {};
concept CheckOrder { Empty::missing => invalid_requirement, unavailable_later => i32 }
assert_const<!CheckOrder!>;
assert_const<!concept { 1.missing => invalid_requirement }!>;
use ScopedCheck = use T = i32 in concept { 20 => T };
assert_const<ScopedCheck!>;
use T = bool;
assert_const<ScopedCheck!>;

use Predicate = concept<X: pattern _> { X => i32 };
assert_const<Predicate<42>!>;
assert_const<!Predicate<false>!>;
use RegionOfType = pattern<T> let: T;
assert_const<concept { original <=> RegionOfType<i32> }!>;
use ResultPattern = use T = i32 in pattern let: T;
assert_const<concept { original <=> ResultPattern }!>;

space Factory {
    pub fn make(n: i32): i32 => n + 1;
}
concept CanMake<S: pattern _> { S::make => fn(i32): i32 }
form SelectMaker<S: CanMake> => S::make;
use selected_make = SelectMaker<Factory>;
assert(selected_make(41) == 42);


use pattern (_: i32 as twice_checked: const) = 42;
assert_const<twice_checked == 42>;
assert_const<!concept { 42 <=> pattern (_: bool as blocked: const) }!>;
assert_const<!concept { (20 + 22) <=> pattern (_: i32 as blocked: const) }!>;

enum CaptureChoice { checked(i32), missing }
use expected_payload = 42;
fn matches_expected(value: CaptureChoice): bool => match value {
    checked((expected_payload)) => true,
    _ => false,
};
fn explicit_capture(value: CaptureChoice): i32 => match value {
    checked(as expected_payload: i32) => expected_payload,
    _ => 0,
};
assert(matches_expected(CaptureChoice{ _.checked = 42 }));
assert(!matches_expected(CaptureChoice{ _.checked = 41 }));
assert(explicit_capture(CaptureChoice{ _.checked = 41 }) == 41);


use PointBindings = pattern struct {
    use x: let = (let: i32) as declared_x;
    ...;
    use horizontal = _ as alias_x;
    ...
};
use pattern PointBindings = Point;
assert_const<concept { declared_x <=> Point::x, alias_x <=> declared_x }!>;
assert_const<!concept { Point <=> pattern struct { use x = _; } }!>;
assert_const<!concept { Point <=> pattern struct { use x: type = _; ... } }!>;
assert_const<!concept { Point <=> pattern struct { use absent = _; ... } }!>;
assert_const<!concept { Point <=> pattern struct { use y = let: i32; use horizontal = _; use x = _; } }!>;
assert_const<concept { Point <=> pattern struct { use y = let: i32; use horizontal = _; use x = _; ..? } }!>;
assert_const<!concept { Point <=> pattern struct { y: let: i32, ... } }!>;
assert_const<concept { Point <=> pattern struct { ..., y: let: i32 } }!>;
assert_const<concept { Point <=> pattern struct { _, y: let: i32 } }!>;
assert_const<concept { Point <=> pattern struct { y: let: i32, ..? } }!>;
assert_const<!concept { Point <=> pattern struct { use x = _; use horizontal = _; ... } }!>;
assert_const<concept { Point <=> pattern struct { ...; use horizontal = _; } }!>;

use OtherPoint = struct {
    use x: let = let: i32;
    use y: let = let: i32 = 22;
    use horizontal = x;
};
assert_const<concept { OtherPoint <=> PointBindings }!>;
use CheckedPoint: PointBindings = OtherPoint;
form CheckPoint<S: PointBindings> => S;
assert_const<concept { CheckPoint<OtherPoint> <=> CheckedPoint }!>;
struct DifferentPoint { x: i32; use vertical = x; }
assert_const<!concept { DifferentPoint => PointBindings }!>;

enum BoundReading {
    empty,
    number(i32),
    use amount = number;
}
use pattern enum {
    use empty: let = let: ();
    use number = (let: i32) as number_decl;
    use amount = _ as alias_decl;
} = BoundReading;
assert_const<concept { number_decl <=> BoundReading::number, alias_decl <=> number_decl }!>;
assert_const<!concept { BoundReading <=> pattern union { use number = _; ... } }!>;
assert_const<!concept { BoundReading <=> pattern enum { use number = let: bool; ... } }!>;
assert_const<concept { BoundReading <=> pattern enum { ... } }!>;
assert_const<concept { BoundReading <=> pattern enum {
    empty, number(i32), use amount = number;
} }!>;

union BoundBits {
    word: u32;
    byte: u8;
}
use pattern union { ...; use byte: let = (let: u8) as byte_decl; } = BoundBits;
assert_const<concept { byte_decl <=> BoundBits::byte }!>;

use Meter = (reading: i32, enrolled: bool);
use pattern ((as reading_index): i32, enrolled: bool) = Meter;
assert_const<reading_index == 0>;
assert_const<concept { Meter <=> pattern (i32, bool) }!>;
assert_const<concept { Meter <=> pattern (reading: i32, enrolled: bool) }!>;
assert_const<!concept { Meter <=> pattern (1: bool, ...) }!>;
assert_const<concept { Meter <=> pattern (..., 1: bool) }!>;
assert_const<!concept { Meter <=> pattern (reading: i32,) }!>;
assert_const<concept { Meter <=> pattern (enrolled: bool, reading: i32, ..?) }!>;
assert_const<!concept { Meter <=> pattern (reading: i32, 0: i32, ..?) }!>;


use pattern (as Element)[as columns] = i32[3];
assert_const<concept { Element <=> i32, columns <=> 3usize }!>;
assert_const<concept { i32[3] <=> pattern i32[3], i32[0] <=> pattern _[_] }!>;
assert_const<!concept { i32[3] <=> pattern i32[2] }!>;
use pattern i32[as outer][as inner] = i32[2][3];
use pattern i32^[as reversed_inner; as reversed_outer] = i32[2][3];
assert_const<outer == 2usize && inner == 3usize>;
assert_const<reversed_outer == outer && reversed_inner == inner>;
assert_const<concept { i32[] <=> pattern _[], i32[2] <=> ::Kinds::Array }!>;
assert_const<!concept { i32[2] <=> pattern _[] }!>;
assert_const<!concept { [1, 2] <=> pattern _[_] }!>;
assert_const<concept { Meter <=> pattern ((...): type), () <=> ::Kinds::Tuple }!>;
assert_const<!concept { (42, true) <=> ::Kinds::Tuple }!>;

use pattern [as chosen, 1, ..?] = [1, 2, 3];
assert_const<chosen == 2>;
assert_const<concept { [0, 1, 2, 3] <=> pattern [..., 1, ..., 3] }!>;
assert_const<!concept { [0, 1, 2, 3] <=> pattern [..., 1, 3] }!>;
assert_const<!concept { [0, 1, 2] <=> pattern [1, 1, ..?] }!>;
let mut pattern_calls = 0;
fn sequence() {
    pattern_calls += 1;
    [1, 2, 3]
}
assert((match sequence() { [as found, 1, ..?] => found, _ => 0 }) == 2);
assert((match sequence() { [..., 2, as following] => following, _ => 0 }) == 3);
assert(pattern_calls == 2);
let many = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 1];
assert(match many { [0, 1, 1, 3, 5, 10, ..?] => true, _ => false });
assert(!(match many { [0, 1, 1, 1, 5, 10, ..?] => true, _ => false }));
assert((match many { [as spare, 0, 1, 1, 3, 5, 10, ..?] => spare, _ => -1 }) == 2);

let mut total_expr = 20;
use Addition = total_expr + 22;
use pattern expr ((as left_expr) + (as right_expr)) = Addition;
assert_const<concept { left_expr <=> pattern expr _, right_expr <=> 22 }!>;
assert_const<!concept { total_expr <=> pattern expr _ }!>;
assert_const<concept { sequence <=> ::Kinds::Expr }!>;
assert_const<concept { (const (20 + 22)) <=> pattern expr _ }!>;
assert_const<!concept { (const (20 + 22)) <=> pattern expr ((_) + (_)) }!>;
use Assignment = (total_expr = 42);
use pattern expr ((as assignment_place) = (as assignment_value)) = Assignment;
assert_const<concept { assignment_place <=> total_expr, assignment_value <=> 42 }!>;
assert(total_expr == 20);
assert(Assignment == 42 && total_expr == 42);

let place_point = Point{20, 22};
use FieldAccess = place_point.horizontal;
use pattern expr ((as field_base).(as selected_field)) = FieldAccess;
assert_const<concept { field_base <=> place_point, selected_field <=> Point::x }!>;
assert_const<concept { place_point.Point::x <=> pattern expr ((_) . (Point::x)) }!>;
assert_const<!concept { FieldAccess <=> pattern let }!>;
assert_const<concept { Point::x <=> pattern let }!>;

let array_expr = [42];
let mut index_calls = 0;
use IndexAccess = array_expr[index_calls++];
use pattern expr ((as index_base)[as index_expr]) = IndexAccess;
assert_const<concept { index_base <=> array_expr, index_expr <=> pattern expr _ }!>;
assert(index_calls == 0);
assert(IndexAccess == 42 && index_calls == 1);
use Logic = true && false;
assert_const<concept { Logic <=> pattern expr (true && false) }!>;
assert_const<!concept { Logic <=> pattern expr (true & false) }!>;
use Shift = 8 >> 1;
assert_const<concept { Shift <=> pattern expr (8 >> 1) }!>;

// Later subpatterns can refer to exact captures or use them as designations.
space MixedPatternSubject {
    pub use TargetType = i32;
    pub use Element = 42;
};
use pattern space { use TargetType = (as CapturedType); use Element = (_: CapturedType as Checked); } =
    MixedPatternSubject;
assert_const<Checked == 42>;
use pattern [as Same, Same, ..?] = [1, 2, 2];
assert_const<Same == 2>;
use pattern [as Earliest, Earliest, ...] = [1, 1, 2];
assert_const<Earliest == 1>;

space MatchingSpace {
    use hidden = false;
    pub use first = 20;
    pub use second = 22;
};
use pattern space { use first = (as FirstNumber); use second = (as SecondNumber); } =
    MatchingSpace;
assert_const<FirstNumber + SecondNumber == 42>;
assert_const<!concept { MatchingSpace <=> pattern space { use second = _; ... } }!>;
assert_const<concept { MatchingSpace <=> pattern space { use second = _; ..? } }!>;
assert_const<!concept { MatchingSpace <=> pattern space { use hidden = _; ..? } }!>;

use CallableType = fn(i32): bool;
use CallableProto = fn(x: i32): bool;
use pattern fn((as InputType)): (as OutputType) = CallableType;
use pattern fn(x: InputType): OutputType = CallableProto;
assert_const<concept { InputType <=> i32, OutputType <=> bool }!>;
assert_const<!concept { CallableProto <=> pattern fn(i32): bool }!>;
assert_const<!concept { CallableProto <=> pattern fn(y: i32): bool }!>;
fn positive(n: i32): bool => n > 0;
use pattern fn(n: i32): bool { ... } = positive;

form ToType<T: type>: type => T;
use pattern form<T: type>: type = ToType;
use pattern form<T: (as ParameterConstraint)>: (as ResultConstraint) = ToType;
assert_const<concept { i32 <=> ParameterConstraint, bool <=> ResultConstraint }!>;
assert_const<!concept { ToType <=> pattern form<> }!>;

use Wrapped = type i32;
use pattern type (as WrappedBase) = Wrapped;
assert_const<concept { WrappedBase <=> i32 }!>;
assert_const<concept { (i32 | bool) <=> pattern sum (bool, i32) }!>;
assert_const<concept { (i32 | bool) <=> pattern sum (bool, ..?) }!>;
assert_const<!concept { (i32 | bool) <=> pattern sum (bool) }!>;
assert_const<!concept { (i32 | i32) <=> pattern sum (..?) }!>;

use invocation = positive(20);
use pattern expr ((as Callee)(as Argument, ...)) = invocation;
assert_const<Argument == 20>;
assert(Callee(Argument));
assert_const<!concept { invocation <=> pattern expr ((_)(_, _)) }!>;

concept Requirements { 42 => i32, i32 <=> i32 };
use pattern concept { (as RequirementSubject) => (as RequirementType), ... } =
    Requirements;
assert_const<RequirementSubject == 42>;
assert_const<concept { RequirementType <=> i32 }!>;
assert_const<!concept { Requirements <=> pattern concept { _ <=> _, ... } }!>;
concept Unresolved { missing_member_for_structural_match => i32 };
assert_const<concept { Unresolved <=> pattern concept { _ => _ } }!>;

use Loose = @loose;
use loose = @:Loose;
assert_const<!concept { (@loose) <=> pattern use (as Name) = @:Name }!>;
assert_const<concept { (@loose)! <=> (@:Loose) }!>;

space ImportedPatternMember { pub use middle = 2; };
space OrderedPatternExport {
    pub use first = 1;
    pub use ImportedPatternMember::{*};
    pub use last = 3;
};
use pattern space { use first = 1; use middle = 2; use last = 3; } = OrderedPatternExport;

space ForwardNamePattern {
    pub use matched = Check!;
    concept Check { (@:Saved) <=> pattern use _ = 42 };
    use Saved = @later;
    use later = 42;
};
assert_const<ForwardNamePattern::matched>;
