// A concept keeps the requirement. Its local name is resolved during construction.
use Check = concept { use Required = i32; 42 => Required };
use patt concept { _ => (as RequiredType) } = Check;
assert_const<const RequiredType == i32>;

// The inner as slots expose their description and denotation.
use Sample = 42;
use Description = patt Sample as: i32;
use patt patt Sample as: (as Denotation) = Description;
use patt patt (as Described) as: i32 = Description;
assert_const<const Denotation == i32>;
assert_const<Described == 42>;

// An ordinary scope can be checked in order. Its local region stays inside.
use Block = { let local = 42; local };
assert_const<concept { Block => patt { let: i32 = _; ... } }!>;

// An unforced constscope has no cached result to check.
use Delayed = @const { 42 };
assert_const<!concept { (@:Delayed) => patt const { ...; 42 } }!>;
assert_const<Delayed! == 42>;
assert_const<concept { (@:Delayed) => patt const { ...; 42 } }!>;

// Signature patterns check the parameters and result. The body is omitted.
fn nonzero(value: i32): bool { value != 0 }
use patt fn(value: (as Input)): (as Output) { ... } = nonzero;
assert_const<concept { Input <=> i32, Output <=> bool }!>;

form Keep<T: type>: type { done T; }
use patt form<T: (as TypeConstraint)>: _ = Keep;
assert_const<concept { TypeConstraint => patt patt }!>;

// An entity match only constructs the selected arm.
use Selected = const match (type i32) {
    type (as Base) => Base,
    _ => i64,
};
assert_const<const Selected == i32>;
