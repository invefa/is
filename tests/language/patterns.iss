use Scope = patt { ... };
use S: Scope = { 42 };
assert(S == 42);
assert_const<concept { S => Scope, S => i32 }!>;
assert_const<!concept { i32 => Scope }!>;
assert_const<concept { S => ::Kinds::Scope }!>;
use patt { ... } as captured_scope = S;
assert_const<concept { captured_scope <=> S }!>;

use Delayed = @const { done 42; };
assert_const<concept { @:Delayed => patt const { ... } }!>;
assert_const<!concept { @:Delayed => Scope }!>;

use Literal = patt const _;
use pending = [20 + 22, 3];
const folded = [20 + 22, 3];
assert_const<concept { folded => Literal, pending => ::Kinds::Construct }!>;
assert_const<!concept { pending => Literal }!>;
assert_const<concept { folded => ::Kinds::Expr, i32 => ::Kinds::Type }!>;

form RegionOf<T: ::Kinds::Type>: ::Kinds::Pattern => patt let mut: T = _;
use I32Region = RegionOf<i32>;
let mut original: i32 = 20;
use patt I32Region as alias = original;
alias += 22;
assert(original == 42);
assert_const<concept { original => I32Region, original => i32 }!>;
assert_const<!concept { original <=> i32 }!>;

use patt I32Region as fresh = const { let mut x: i32 = 20; done x; };
fresh += 22;
assert(fresh == 42);

concept FitsI32<X: patt _> { X => i32 };
use tracked: FitsI32 = original;
assert_const<concept { tracked => FitsI32 }!>;
assert_const<!concept { i32 => FitsI32 }!>;
assert_const<concept { (type 42) <=> i32, 42 => patt (as: i32) }!>;

use a_name = 42;
assert_const<concept { @a_name => patt @a_name }!>;
use patt (as A, as B, ...) = (i32, bool, str);
assert_const<concept { A <=> i32, B <=> bool }!>;
assert_const<!concept { (i32, bool, str) => patt (as one, as two) }!>;

use Pair = patt: (as a: i32, as b: i32);
let mut calls = 0;
fn pair() {
    calls += 1;
    (20, 22)
}
let patt Pair = pair();
assert(a + b == 42);
assert(calls == 1);
let mut patt (as x: FitsI32, ...) = pair();
x += 22;
assert(x == 42);
assert(calls == 2);

use Pick = patt (:(0, as n) | :(as n, 0));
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
assert(match () { () => 42 } == 42);
assert_const<const (match () { () => 42 } == 42)>;
let mut unit_calls = 0;
fn do_work(): () { unit_calls += 1; }
assert(match do_work() { as unit_value => concept { unit_value => () }! });
let patt () = do_work();
assert(unit_calls == 2);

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
use Fixed = patt before;
use before := bool;
assert_const<concept { i32 => Fixed }!>;
assert_const<!concept { bool => Fixed }!>;

use space_of = space { pub use num = 42; };
assert_const<!concept { space_of::absent => i32 }!>;

use Built = const {
    use patt (_ as Local: ::Kinds::Type, ...) = (i32, bool);
    done Local;
};
assert_const<concept { Built <=> i32 }!>;
assert((let patt (as p, as q) = (20, 22) in p + q) == 42);

use pair_array = [20, 22];
use patt [as first, as second: i32] = pair_array;
assert_const<first + second == 42>;
assert_const<!concept { pair_array => patt [as only] }!>;
assert_const<!concept { i32[2] => patt [...] }!>;
let empty: i32[0] = [];
assert((match empty { [] => 42 }) == 42);
assert(match const [20 + 22, 0] { [42, ...] => true, _ => false });
assert_const<concept { (const [[20 + 22]]) => patt [[42]] }!>;

struct Point {
    x: i32,
    y: i32 = 22,
    use horizontal = x;
};
use XField = patt struct { horizontal: (let mut: i32) as field, ... };
use patt XField = Point;
assert_const<concept { field <=> Point::x }!>;
assert_const<!concept { Point => patt struct { x: let: i32 } }!>;
assert_const<!concept { Point => patt struct { absent: _, ... } }!>;
assert_const<!concept { Point => patt struct { x: _, horizontal: _ } }!>;

use raw = Point{20};
use patt Point { horizontal: as raw_x, y: as default_y } = raw;
assert_const<default_y + raw_x == 42>;
use folded_point = const Point { x: 20 };
assert_const<concept { folded_point => patt Point { x: 20, y: 22 } }!>;
assert_const<!concept { Point => patt Point { x: _, ... } }!>;

fn read_points() {
    calls += 1;
    [Point{20}, Point{0, 1}]
}
let patt [Point { x: as px, y: as py }, ...] = read_points();
assert(px + py == 42);
assert(calls == 3);
assert(match read_points() {
    [Point { horizontal: 21, ... }, ...] => 0,
    [Point { y: as n, x: 20, ... }, Point { ..., y: 1 }] => n + 20,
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

use Predicate = concept<X: patt _> { X => i32 };
assert_const<Predicate<42>!>;
assert_const<!Predicate<false>!>;
use RegionOfType = patt<T> let mut: T = _;
assert_const<concept { original => RegionOfType<i32> }!>;
use ResultPattern = use T = i32 in patt let mut: T = _;
assert_const<concept { original => ResultPattern }!>;

space Factory {
    pub fn make(n: i32): i32 => n + 1;
}
concept CanMake<S: patt _> { S::make => fn(i32): i32 }
form SelectMaker<S: CanMake> => S::make;
use selected_make = SelectMaker<Factory>;
assert(selected_make(41) == 42);


use patt ((as: i32) as twice_checked: const) = 42;
assert_const<twice_checked == 42>;
assert_const<!concept { 42 => patt ((as: bool) as blocked: const) }!>;
assert_const<!concept { (20 + 22) => patt ((as: bool) as blocked: const) }!>;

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


use PointBindings = patt struct {
    use x: let = (let mut: i32) as declared_x;
    ...;
    use horizontal = _ as alias_x;
    ...
};
use patt PointBindings = Point;
assert_const<concept { declared_x <=> Point::x, alias_x <=> declared_x }!>;
assert_const<!concept { Point => patt struct { use x = _; } }!>;
assert_const<!concept { Point => patt struct { use x: type = _; ... } }!>;
assert_const<!concept { Point => patt struct { use absent = _; ... } }!>;
assert_const<!concept { Point => patt struct { use y = let mut: i32 = _; use horizontal = _; use x = _; } }!>;
assert_const<concept { Point => patt struct { use y = let mut: i32 = _; use horizontal = _; use x = _; ..? } }!>;
assert_const<!concept { Point => patt struct { y: let mut: i32 = _, ... } }!>;
assert_const<concept { Point => patt struct { ..., y: let mut: i32 = _ } }!>;
assert_const<concept { Point => patt struct { _, y: let mut: i32 = _ } }!>;
assert_const<concept { Point => patt struct { y: let mut: i32 = _, ..? } }!>;
assert_const<!concept { Point => patt struct { use x = _; use horizontal = _; ... } }!>;
assert_const<concept { Point => patt struct { ...; use horizontal = _; } }!>;

use OtherPoint = struct {
    use x: let = let: i32;
    use y: let = let: i32 = 22;
    use horizontal = x;
};
assert_const<concept { OtherPoint => PointBindings }!>;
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
use patt enum {
    use empty: let = let mut: ();
    use number = (let mut: i32) as number_decl;
    use amount = _ as alias_decl;
} = BoundReading;
assert_const<concept { number_decl <=> BoundReading::number, alias_decl <=> number_decl }!>;
assert_const<!concept { BoundReading => patt union { use number = _; ... } }!>;
assert_const<!concept { BoundReading => patt enum { use number = let: bool; ... } }!>;
assert_const<concept { BoundReading => patt enum { ... } }!>;
assert_const<concept { BoundReading => patt enum {
    empty, number(i32), use amount = number;
} }!>;

union BoundBits {
    word: u32;
    byte: u8;
}
use patt union { ...; use byte: let = (let mut: u8) as byte_decl; } = BoundBits;
assert_const<concept { byte_decl <=> BoundBits::byte }!>;

use Meter = (reading: i32, enrolled: bool);
use patt ((as reading_index): i32, enrolled: bool) = Meter;
assert_const<reading_index == 0>;
assert_const<concept { Meter => patt (i32, bool) }!>;
assert_const<concept { Meter => patt (reading: i32, enrolled: bool) }!>;
assert_const<!concept { Meter => patt (1: bool, ...) }!>;
assert_const<concept { Meter => patt (..., 1: bool) }!>;
assert_const<!concept { Meter => patt (reading: i32,) }!>;
assert_const<concept { Meter => patt (enrolled: bool, reading: i32, ..?) }!>;
assert_const<!concept { Meter => patt (reading: i32, 0: i32, ..?) }!>;


use patt (as Element)[as columns] = i32[3];
assert_const<concept { Element <=> i32, columns <=> 3usize }!>;
assert_const<concept { i32[3] => patt i32[3], i32[0] => patt _[_] }!>;
assert_const<!concept { i32[3] => patt i32[2] }!>;
use patt i32[as outer][as inner] = i32[2][3];
use patt i32^[as reversed_inner; as reversed_outer] = i32[2][3];
assert_const<outer == 2usize && inner == 3usize>;
assert_const<reversed_outer == outer && reversed_inner == inner>;
assert_const<concept { i32[] => patt _[], i32[2] => ::Kinds::Array }!>;
assert_const<!concept { i32[2] => patt _[] }!>;
assert_const<!concept { [1, 2] => patt _[_] }!>;

use AnyPointer = patt _*;
use patt (as Pointee)* = i32*;
use patt (as Leaf)** = bool**;
use patt (as Element)*[as Extent] = i32*[3];
use patt (as ArrayTarget)* = i32[3]*;
assert_const<concept {
    Pointee <=> i32,
    Leaf <=> bool,
    Element <=> i32,
    Extent <=> 3usize,
    ArrayTarget <=> i32[3],
    i32[]* => patt _[]*,
    i32* => AnyPointer,
    i32* => ::Kinds::Type
}!>;
assert_const<!concept { i32[] => AnyPointer }!>;
assert_const<!concept { bool* => patt i32* }!>;
let pointee_value = 42;
let pointer_value = &pointee_value;
assert_const<!concept { pointer_value => AnyPointer }!>;
assert_const<concept { Meter => patt ((...) as: type), () => ::Kinds::Tuple }!>;
assert_const<!concept { (42, true) => ::Kinds::Tuple }!>;

use patt [as chosen, 1, ..?] = [1, 2, 3];
assert_const<chosen == 2>;
assert_const<concept { [0, 1, 2, 3] => patt [..., 1, ..., 3] }!>;
assert_const<!concept { [0, 1, 2, 3] => patt [..., 1, 3] }!>;
assert_const<!concept { [0, 1, 2] => patt [1, 1, ..?] }!>;
let mut pattern_calls = 0;
fn sequence() {
    pattern_calls += 1;
    [1, 2, 3]
}
assert((match sequence() { [1, as found, ...] => found, _ => 0 }) == 2);
assert((match sequence() { [..., 2, as following] => following, _ => 0 }) == 3);
assert(pattern_calls == 2);
use Many = const [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 1];
assert_const<const match Many { [0, 1, 1, 3, 5, 10, ..?] => true, _ => false }>;
assert_const<!const match Many { [0, 1, 1, 1, 5, 10, ..?] => true, _ => false }>;
assert_const<(const match Many { [as spare, 0, 1, 1, 3, 5, 10, ..?] => spare, _ => -1 }) == 2>;

let mut total_expr = 20;
use Addition = total_expr + 22;
use patt expr ((as left_expr) + (as right_expr)) = Addition;
assert_const<concept { left_expr => patt expr _, right_expr <=> 22 }!>;
assert_const<!concept { total_expr => patt expr _ }!>;
assert_const<concept { sequence => ::Kinds::Expr }!>;
assert_const<concept { (const (20 + 22)) => patt expr _ }!>;
assert_const<!concept { (const (20 + 22)) => patt expr ((_) + (_)) }!>;
use Assignment = (total_expr = 42);
use patt expr ((as assignment_place) = (as assignment_value)) = Assignment;
assert_const<concept { assignment_place <=> total_expr, assignment_value <=> 42 }!>;
assert(total_expr == 20);
assert(Assignment == 42 && total_expr == 42);

let place_point = Point{20, 22};
use FieldAccess = place_point.horizontal;
use patt expr ((as field_base).(as selected_field)) = FieldAccess;
assert_const<concept { field_base <=> place_point, selected_field <=> Point::x }!>;
assert_const<concept { place_point.Point::x => patt expr ((_) . (Point::x)) }!>;
assert_const<!concept { FieldAccess => patt let }!>;
assert_const<concept { Point::x => patt let }!>;

let array_expr = [42];
let mut index_calls = 0;
use IndexAccess = array_expr[index_calls++];
use patt expr ((as index_base)[as index_expr]) = IndexAccess;
assert_const<concept { index_base <=> array_expr, index_expr => patt expr _ }!>;
assert(index_calls == 0);
assert(IndexAccess == 42 && index_calls == 1);
use Logic = true && false;
assert_const<concept { Logic => patt expr (true && false) }!>;
assert_const<!concept { Logic => patt expr (true & false) }!>;
use Shift = 8 >> 1;
assert_const<concept { Shift => patt expr (8 >> 1) }!>;

// Later subpatterns can refer to exact captures or use them as designations.
space MixedPatternSubject {
    pub use TargetType = i32;
    pub use Element = 42;
};
use patt space { use TargetType = (as CapturedType); use Element = (as Checked: CapturedType); } =
    MixedPatternSubject;
assert_const<Checked == 42>;
use patt [as Same, Same, ..?] = [1, 2, 2];
assert_const<Same == 2>;
use patt [as Earliest, Earliest, ...] = [1, 1, 2];
assert_const<Earliest == 1>;

space MatchingSpace {
    use hidden = false;
    pub use first = 20;
    pub use second = 22;
};
use patt space { use first = (as FirstNumber); use second = (as SecondNumber); } =
    MatchingSpace;
assert_const<FirstNumber + SecondNumber == 42>;
assert_const<!concept { MatchingSpace => patt space { use second = _; ... } }!>;
assert_const<concept { MatchingSpace => patt space { use second = _; ..? } }!>;
assert_const<!concept { MatchingSpace => patt space { use hidden = _; ..? } }!>;

use CallableType = fn(i32): bool;
use CallableProto = fn(x: i32): bool;
assert_const<concept {
    CallableType => patt fn(...),
    CallableProto => patt fn(...),
    CallableType => patt fn(...): bool,
    CallableProto => patt fn(...): bool,
    CallableType => patt fn(_ ...): _,
    CallableProto => patt fn(_: _ ...): _,
}!>;
assert_const<!concept { CallableProto => patt fn(_ ...): _ }!>;
assert_const<!concept { CallableType => patt fn(_: _ ...): _ }!>;
assert_const<!concept { CallableProto => patt fn(...): i32 }!>;
use patt fn((as InputType)): (as OutputType) = CallableType;
use patt fn(x: InputType): OutputType = CallableProto;
assert_const<concept { InputType <=> i32, OutputType <=> bool }!>;
assert_const<!concept { CallableProto => patt fn(i32): bool }!>;
assert_const<!concept { CallableProto => patt fn(y: i32): bool }!>;
fn positive(n: i32): bool => n > 0;
use patt fn(n: i32): bool { ... } = positive;

form ToType<T: type>: type => T;
use patt form<T: type>: type = ToType;
use patt form<T: (as ParameterConstraint)>: (as ResultConstraint) = ToType;
assert_const<concept { i32 => ParameterConstraint, bool => ResultConstraint }!>;
assert_const<!concept { ToType => patt form<> }!>;

use Wrapped = type i32;
use patt type (as WrappedBase) = Wrapped;
assert_const<concept { WrappedBase <=> i32 }!>;
assert_const<concept { |i32, bool| => patt |bool, i32| as: type }!>;
assert_const<concept { |i32, bool| => patt |bool, ..?| }!>;
assert_const<concept { |i32, bool| => patt (|bool, i32|) as _: type }!>;
assert_const<concept { |i32, bool| => patt (bool | i32) as: type }!>;
assert_const<concept { |i32, bool| => patt |(i32 | str), bool| as: type }!>;
assert_const<concept { |i32, bool| => patt (str | (|i32, bool| as: type)) }!>;
assert_const<concept { i32 => patt |str, i32| }!>;
assert_const<concept { (i32, bool) => patt (|str, i32|, bool) }!>;
assert_const<!concept { |i32, bool| => patt |bool| as: type }!>;
assert_const<!concept { |i32, bool| => patt (i32 | bool) }!>;
assert_const<!concept { |i32, i32| => patt |...| }!>;
use patt |bool, as OtherAlternative| as: type = |i32, bool|;
assert_const<concept { OtherAlternative <=> i32 }!>;
assert_const<concept { |i32, bool| => patt sum (bool, i32) }!>;
assert_const<concept { |str, i32| => patt |...| }!>;
assert_const<!concept { |str, i32| => patt |i32, i32, ..?| }!>;
use patt |as FirstType, ..?| = |str, i32|;
use patt |as OtherType, i32, ..?| = |i32, str|;
assert_const<concept { FirstType <=> i32, OtherType <=> str }!>;
use LaterField = struct { z: i32 };
use EarlierField = struct { a: i32 };
use patt |as FirstStruct, ..?| = LaterField | EarlierField;
use LongArray = i32[3];
use ShortArray = i32[1];
use patt |as FirstArray, ..?| = LongArray | ShortArray;
assert_const<concept { FirstStruct <=> EarlierField, FirstArray <=> ShortArray }!>;
use FirstNominal = type i32;
use SecondNominal = type i32;
use patt |as FirstIdentity, ..?| = SecondNominal | FirstNominal;
assert_const<concept { FirstIdentity <=> FirstNominal }!>;

use TupleType = (i32, bool);
use TupleValue = (42, true);
use patt (as FirstElementType, ...) = TupleType;
use patt: (as FirstElementValue, ...) = TupleValue;
assert_const<FirstElementValue == 42>;
assert_const<concept {
    TupleType => patt (...),
    FirstElementType <=> i32,
    TupleValue => patt: (42, true),
}!>;
assert_const<!concept { TupleType => patt: (...) }!>;
assert_const<!concept { TupleValue => patt (...) }!>;

struct InitializerPoint {
    x: i32,
    y: i32 = 22,
    use horizontal = x;
};

use Constructor = patt: (_ { ... });
use FirstInput = patt: (InitializerPoint { _.InitializerPoint::x = as First; ... });
use ExactInput = patt: (InitializerPoint { _.horizontal = 20; });
use ExplicitY = patt: (InitializerPoint { ...; _.InitializerPoint::y = 22; });
use PositionalInit = InitializerPoint{20};
use NamedInit = InitializerPoint{horizontal: 20};
use PrimitiveInit = InitializerPoint{_.InitializerPoint::x = 20;};
use BothInit = InitializerPoint{20, 22};
use ReorderedInit = InitializerPoint{y: 22, x: 20};
use FoldedInit = const InitializerPoint{20};
use Contents = patt InitializerPoint { horizontal: 20, y: 22 };
assert_const<concept {
    PositionalInit => Contents,
    NamedInit => Contents,
    PrimitiveInit => Contents,
    ReorderedInit => Contents,
    FoldedInit => Contents,
}!>;
use patt FirstInput = NamedInit;
assert_const<First == 20>;
assert_const<concept {
    PositionalInit => ExactInput,
    NamedInit => ExactInput,
    PrimitiveInit => ExactInput,
    BothInit => ExplicitY,
    PositionalInit => ::Kinds::Construct,
    NamedInit => Constructor,
    PrimitiveInit => Constructor,
    PrimitiveInit => patt InitializerPoint { ...; },
}!>;
assert_const<!concept { PositionalInit => ExplicitY }!>;
assert_const<!concept { ReorderedInit => FirstInput }!>;
use SameInputs = patt InitializerPoint { _.x = as Value; _.y = Value; };
assert_const<concept {
    InitializerPoint{20, 20} => SameInputs,
    InitializerPoint{x: 20, y: 20} => SameInputs,
}!>;
assert_const<!concept { BothInit => SameInputs }!>;
use RepeatedWrite = InitializerPoint{_.x = 20; _.x = 21; _.y = 22;};
assert_const<!concept { RepeatedWrite => FirstInput }!>;
assert_const<!concept { RepeatedWrite => Contents }!>;
assert_const<!concept { FoldedInit => Constructor }!>;
assert_const<!concept { FoldedInit => ExactInput }!>;
assert_const<!concept { InitializerPoint => Constructor }!>;
assert_const<!concept { { 42 } => Constructor }!>;

enum InitializerToken { empty, ready(i32) };
union InitializerBits { word: u32 };
assert_const<concept {
    ([20, 22]) => Constructor,
    (20, 22) => Constructor,
    InitializerToken::ready(42) => Constructor,
    InitializerBits{} => Constructor,
    InitializerBits{word: 42u32} => Constructor,
}!>;

let mut initializer_calls = 0;
fn point_input(): i32 {
    initializer_calls += 1;
    20
}
use PointInput = point_input();
use DelayedPoint = InitializerPoint{x: PointInput};
use PositionalPoint = InitializerPoint{PointInput};
use patt InitializerPoint { _.x = as CallInput; ... } = DelayedPoint;
use patt InitializerPoint { horizontal: as NamedField, y: 22 } = DelayedPoint;
use patt InitializerPoint { x: as PositionalField, y: 22 } = PositionalPoint;
assert_const<concept { NamedField <=> PointInput, PositionalField <=> NamedField, CallInput <=> NamedField }!>;
assert(initializer_calls == 0);
assert(CallInput == 20 && initializer_calls == 1);
let initialized_point = DelayedPoint;
assert(initialized_point.x + initialized_point.y == 42 && initializer_calls == 2);

let flag = true;
use BranchedPoint = InitializerPoint{
    if flag { _.x = 20; } else { _.x = 0; };
    _.y = 22;
};
assert_const<concept { BranchedPoint => ExplicitY }!>;
assert_const<!concept { BranchedPoint => FirstInput }!>;
assert_const<concept { BranchedPoint => patt InitializerPoint { ..., y: 22 } }!>;
assert_const<!concept { BranchedPoint => Contents }!>;
assert(match BranchedPoint { InitializerPoint { x: 20, y: 22 } => true, _ => false });

use ReadsReceiver = InitializerPoint{_.x = 20; _.y = _.x + 2;};
assert_const<!concept { ReadsReceiver => patt InitializerPoint { ..., y: _ } }!>;
assert(match ReadsReceiver { InitializerPoint { x: 20, y: 22 } => true, _ => false });

use ObserveReceiver = patt InitializerPoint { ...; _.y = _; };
use ExportReceiver = patt InitializerPoint { ...; _.y = as Escaped; };
use ExportInput = patt: (_ { ...; as Escaped });
assert_const<concept { ReadsReceiver => ObserveReceiver }!>;
assert_const<!concept { ReadsReceiver => ExportReceiver }!>;
assert_const<!concept { ReadsReceiver => ExportInput }!>;

use WithLocal = InitializerPoint{ let mut local = 22; _.x = 20; _.y = local; };
assert_const<concept { WithLocal => ObserveReceiver }!>;
assert_const<!concept { WithLocal => ExportReceiver }!>;
assert_const<!concept { WithLocal => ExportInput }!>;


use EffectThenWrite = InitializerPoint{point_input(); _.x = 20;};
assert_const<!concept { EffectThenWrite => ExactInput }!>;
assert_const<concept { EffectThenWrite => patt InitializerPoint { ...; _.x = 20; } }!>;
assert(initializer_calls == 2);

use MixedInit = InitializerPoint{point_input(), initializer_calls += 3; _.y = initializer_calls;};
assert_const<concept { MixedInit => patt InitializerPoint { _.x = _; ...; _.y = _; } }!>;
assert_const<!concept { MixedInit => patt InitializerPoint { _.x = _; _.y = _; } }!>;
assert(initializer_calls == 2);
let mixed_point = MixedInit;
assert(mixed_point.x == 20 && mixed_point.y == 6 && initializer_calls == 6);

use invocation = positive(20);
use patt expr ((as Callee)(as Argument, ...)) = invocation;
assert_const<Argument == 20>;
assert(Callee(Argument));
assert_const<!concept { invocation => patt expr ((_)(_, _)) }!>;

concept Requirements { 42 => i32, i32 <=> i32 };
use patt concept { (as RequirementSubject) => (as RequirementType), ... } =
    Requirements;
assert_const<RequirementSubject == 42>;
assert_const<concept { RequirementType <=> i32 }!>;
assert_const<!concept { Requirements => patt concept { _ <=> _, ... } }!>;
concept Unresolved { missing_member_for_structural_match => i32 };
assert_const<concept { Unresolved => patt concept { _ => _ } }!>;

use Loose = @loose;
use loose = @:Loose;
assert_const<!concept { (@loose) => patt use (as Name) = @:Name }!>;
assert_const<concept { (@loose)! <=> (@:Loose) }!>;

space ImportedPatternMember { pub use middle = 2; };
space OrderedPatternExport {
    pub use first = 1;
    pub use ImportedPatternMember::{*};
    pub use last = 3;
};
use patt space { use first = 1; use middle = 2; use last = 3; } = OrderedPatternExport;

space ForwardNamePattern {
    pub use matched = Check!;
    concept Check { (@:Saved) => patt use _ = 42 };
    use Saved = @later;
    use later = 42;
};
assert_const<ForwardNamePattern::matched>;
use ReferencedValue = 42;
use Inner = patt ReferencedValue as: i32;
use patt (patt _) as Whole = Inner;
assert_const<const Whole == (patt ReferencedValue as: i32)>;
assert_const<const Whole != (patt ReferencedValue as other: i32)>;
use patt patt ReferencedValue as: (as InnerType) = Inner;
use patt patt (as InnerValue) as: i32 = Inner;
assert_const<const InnerType == i32>;
assert_const<InnerValue == 42>;

use Results = patt: (as FromFirst, as FromSecond) = (20, 22);
use Results;
assert_const<FromFirst + FromSecond == 42>;
let mut Applications = 0;
fn pattern_input() { Applications += 1; (20, 22) }
use let=(patt (as CopiedFirst, as CopiedSecond) = pattern_input());
assert(CopiedFirst + CopiedSecond == 42 && Applications == 1);

use TupleConstructor = (20, 22);
use patt _ { (as ConstructorFirst); (as ConstructorSecond) } = TupleConstructor;
assert_const<ConstructorFirst + ConstructorSecond == 42>;
form KeyedArray<> { let items: i32[3] = [2 => 20, 0 | 1 => 22]; done items; };
use patt let: _ = (_ { (as ArrayFirst); (as ArraySecond) }) = KeyedArray<>;
assert_const<ArrayFirst + ArraySecond == 42>;

use PickType = patt (i32 as IntType | bool as BoolType);
use IntResult = patt PickType = i32;
use BoolType = (patt PickType = bool)::BoolType;
use (patt PickType = bool)::{BoolType as RenamedBool};
assert_const<concept { IntResult::IntType <=> i32, BoolType <=> bool, RenamedBool <=> BoolType }!>;
assert_const<!concept { IntResult::BoolType => type }!>;

use PickValue = patt (20 as left | 22 as right);
use FromSubpattern = patt <PickValue, as tag> = <22, i32>;
assert_const<FromSubpattern::right == 22>;
assert_const<!concept { FromSubpattern::left => i32 }!>;
use FirstHit = patt (as first | as second) = 42;
assert_const<FirstHit::first == 42>;
assert_const<!concept { FirstHit::second => i32 }!>;

use CheckPacked = patt <(i32 as Ints | bool as Bools) ..., Ints, Bools>;
use Packed = patt CheckPacked = <i32, <i32>, <>>;
assert_const<concept { Packed::Ints <=> <i32>, Packed::Bools <=> <> }!>;
use CollectTypes = patt <(i32 as NestedInts | bool as NestedBools) ...>;
use NestedPacked = patt <CollectTypes, NestedInts, NestedBools> = < <bool>, <>, <bool>>;
assert_const<concept { NestedPacked::NestedInts <=> <>, NestedPacked::NestedBools <=> <bool> }!>;

use Original = type i32;
use NewIdentity = type Original;
use patt type (as Underlying) = NewIdentity;
assert_const<concept { Underlying <=> i32 }!>;
assert_const<!concept { Original <=> NewIdentity }!>;
use Composite = type (Original, bool);
use patt type (as WrappedTuple) = Composite;
assert_const<concept { WrappedTuple.0 <=> Original }!>;

use OpenSum = patt (_ | ...) as: type;
use OpenNominalSum = patt type (_ | ...);
assert_const<concept { (i32 | bool) => OpenSum, (type (i32 | bool)) => OpenNominalSum }!>;
assert_const<!concept { (type (i32 | bool)) => OpenSum }!>;

use Initial = patt let mut?: i32 (= as seed)?;
use EmptyRegion = let:i32;
use FullRegion = let mut:i32 = 42;
use FromEmpty = patt Initial = EmptyRegion;
use FromFull = patt Initial = FullRegion;
assert_const<FromFull::seed == 42>;
assert_const<!concept { FromEmpty::seed => i32 }!>;
assert_const<concept { EmptyRegion => patt _ = ..., FullRegion => patt mut? _ = ... }!>;
assert_const<!concept { FullRegion => patt _ = ... }!>;

space ExportView { use hidden = 7; pub use data = 42; };
use patt space { use (as PublicName) = (as PublicTarget); } = ExportView;
assert_const<PublicTarget == 42>;
assert_const<concept { (@:PublicName) => patt use _ = 42 }!>;

use BlockDescription = { let inside = 42; inside };
assert_const<concept { BlockDescription => patt { let: i32 = _; ... } }!>;
use Cached = @const { 42 };
assert_const<!concept { (@:Cached) => patt const { ...; 42 } }!>;
assert_const<Cached! == 42>;
assert_const<concept { (@:Cached) => patt const { ...; 42 } }!>;

use UsesLocal = concept { use T = i32; 42 => T };
use patt concept { _ => (as ResolvedType) } = UsesLocal;
assert_const<concept { ResolvedType <=> i32 }!>;
assert_const<UsesLocal!>;

use LocalSubject = concept { use Expected = i32; _ => Expected };
use patt concept { _ => (as ExpectedType) } = LocalSubject;
assert_const<concept { ExpectedType <=> i32, 42 => LocalSubject }!>;

form PickType<T: type>: type {
    done const match T {
        i32 => bool,
        type (as Base) => Base,
        _ => missing,
    };
}
assert_const<const PickType<i32> == bool>;
assert_const<const PickType<type str> == str>;

use MatchExit = const {
    match i32 { i32 => done 42, _ => missing };
    0
};
assert_const<MatchExit == 0>;
assert_const<(const { match@_ i32 { i32 => { done 42; } }; 0 }) == 42>;
assert_const<(const match@selected_type i32 { i32 => done:selected_type 42 }) == 42>;
use Head = patt:i32: (1 | 2) as hit;
assert_const<concept { (1 + 1) => Head }!>;
assert_const<!concept { (1 + 2) => Head }!>;
assert(match 2 { patt:_: Head => hit == 2, _ => false });
assert(match (20, 22) { patt:(i32, i32): (as x, as y) => { done x + y; } } == 42);
assert({ match@_ true { _ => { done 42; } }; 0 } == 42);
assert(match [1, 20, 22, 2] {
    patt:i32[_]: [1, ... as middle, 2] => middle[0] + middle[1],
    _ => 0,
} == 42);
fn read_middle(items: i32[]): i32 => match items {
    patt:i32[]: [1, ... as middle, 2] => middle[0] + middle[1],
    _ => 0,
};
let sequence_items = [1, 20, 22, 2];
assert(read_middle(sequence_items[..]) == 42);
assert(read_middle(sequence_items[0..1]) == 0);
use patt <i32, ... as Middle, bool> = <i32, str, u8, bool>;
assert_const<concept { Middle => patt <str, u8> }!>;
use patt: (... as HeadItems, as Ends) = (20, 22);
assert_const<Ends == 22>;
assert_const<concept { HeadItems => patt <20> }!>;

use HiddenCapture = patt <as !pub seed, seed as kept> = <42, 42>;
assert_const<HiddenCapture::kept == 42>;
assert_const<!concept { HiddenCapture => patt space { use seed = _; ... } }!>;

use HiddenRepeat = patt <(as !pub items) ..., as last> = <42>;
assert_const<HiddenRepeat::last == 42>;
assert_const<!concept { HiddenRepeat => patt space { use items = _; ... } }!>;
use HiddenMany = patt <(as !pub items) ...> = <i32, bool>;
assert_const<concept { HiddenMany => patt space {} }!>;
use MixedCapture = patt <(i32 as !pub Types | bool as Types) ...> = <i32, bool, i32>;
assert_const<concept { MixedCapture::Types => patt <bool> }!>;

use PrivateShape = patt i32 as !pub item;
assert_const<concept { PrivateShape => patt patt i32 as !pub item }!>;
assert_const<!concept { PrivateShape => patt patt i32 as item }!>;

fn choose_with_hidden_captures(x: i32): i32 {
    match [x, 22] {
        [20 as !pub left, as result] | [as result, 22 as !pub right] => result,
        _ => 0,
    }
}
assert(choose_with_hidden_captures(20) == 22);
assert(choose_with_hidden_captures(42) == 42);

fn by_sign(x: i8): bool => match x {
    -128i8..=-1i8 => false,
    0i8..=127i8 => true,
};
assert(!by_sign(-128i8) && by_sign(127i8));
fn length_class(items: i32[]): i32 => match items {
    [] => 0,
    [_] => 1,
    [_, ..., _] => 2,
};
assert(length_class(sequence_items[0..0]) == 0);
assert(length_class(sequence_items[0..1]) == 1);
assert(length_class(sequence_items[..]) == 2);
