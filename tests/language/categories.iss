use Cell: let = let mut: i32 = 20;
use Alias: let = Cell;
Alias += 22;
assert(Cell == 42);

use Record: struct = struct { value: i32 };
use Choice: enum = enum { empty, ready(i32) };
use Bits: union = union { word: i32 };
use Numbers: space = space { pub use answer: const = 42; };
use Computed: const = const 6 * 7;
const Result = const { done const [20, 22]; };

use Scalar: type = i32;
use Composite: type = Record;
use Signature: ::Kinds::FnType = fn(i32): i32;
use Proto: ::Kinds::FnProto = fn(x: i32): i32;
use Increment: fn = Proto => x + 1;
use Compatible: fn(i32): i32 = Increment;
assert(Compatible(41) == Numbers::answer);
assert(Computed == Result[0] + Result[1]);

use Irrefutable: pattern = pattern _;
use Verdict: concept = concept {
    Record <=> struct,
    Choice <=> enum,
    Bits <=> union,
    Numbers <=> space,
    Cell <=> let,
    Cell <=> ::Primitive::Region,
    Computed <=> const,
    Scalar <=> type,
    Increment <=> fn,
    Irrefutable <=> pattern,
    Choice::ready <=> ::Primitive::EnumVariant,
};
assert_const<Verdict!>;
assert_const<concept { Increment => fn }!>;
assert_const<!concept { 1 + 1 <=> const }!>;
assert_const<!concept { Proto <=> fn }!>;
assert_const<!concept { Cell <=> type }!>;
assert_const<!concept { Record <=> i32 }!>;

use Delayed = @const { done 42; };
use Ordinary = { 42 };
assert_const<concept {
    @:Delayed <=> pattern const { ... },
    Ordinary <=> pattern { ... },
}!>;
assert_const<!concept { @:Delayed <=> const }!>;
assert_const<concept { Delayed <=> const }!>;
assert_const<!concept { Ordinary <=> const }!>;
assert_const<Delayed! == 42>;

use Make: form = struct<T: type> { field: T };
use Made: struct = Make<i32>;
assert_const<concept { Make <=> form, Made <=> type }!>;

form Check<T: struct>: concept { done concept { T <=> struct }; }
form Copy<N: const>: const => N;
form Read<R: let>: let => R;
form GiveSpace<>: space {
    done Numbers;
}
form Build<>: struct {
    done Record;
}
form Constrained<>: (struct { value: i32 }) {
    done Record{42};
}
assert_const<Check<Made>!>;
assert_const<Copy<42> == 42>;
assert(Read<Cell> == 42);
assert(GiveSpace<>::answer == 42);
assert(Constrained<>.value == 42);
form Inline<>: struct { value: i32 } => Record{42};
assert(Inline<>.value == 42);
assert_const<concept { Build<> <=> struct }!>;

use End = @finish;
form NamedBlock<>: const @finish { done:@finish 42; }
form ComputedBlock<>: const :(End) { done:(End) 42; }
assert_const<NamedBlock<> == ComputedBlock<>>;

use Alternative: pattern = pattern (_: struct | _: enum);
use pattern _: struct as Captured = Record;
assert_const<concept { Captured <=> Alternative, Choice <=> Alternative }!>;
let value: i32 = use N: const = 42 in N;
assert(value == 42);


let object: Record = Record{42};
use Field: ::Kinds::Expr = object.value;
assert_const<concept { Field <=> ::Primitive::FieldPlace }!>;
assert_const<!concept { Field <=> ::Primitive::Region }!>;
assert_const<!concept { Field <=> ::Kinds::Region }!>;
assert_const<concept { Record::value <=> ::Kinds::Region }!>;
assert(Field == 42);

{
    use Kinds = 1;
    use Primitive = 2;
    use Number: const = 42;
    use NumberType: type = i32;
    assert_const<concept { Number <=> const, NumberType <=> type }!>;
};
