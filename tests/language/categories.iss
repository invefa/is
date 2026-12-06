use ::Kinds::BaseType;
use ::Kinds::Place;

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

use Irrefutable: patt = patt _;
use Verdict: concept = concept {
    Record => struct,
    Choice => enum,
    Bits => union,
    Numbers => space,
    Cell => let,
    Computed => const,
    Scalar => type,
    Increment => fn,
    Irrefutable => patt,
    Choice::ready => let,
};
assert_const<Verdict!>;
assert_const<concept { Increment => fn }!>;
assert_const<!concept { 1 + 1 => const }!>;
assert_const<!concept { Proto => fn }!>;
assert_const<!concept { Cell => type }!>;
assert_const<!concept { Record <=> i32 }!>;

use PatternOnly = patt patt _;
use patt PatternOnly as CapturedPattern = Irrefutable;
assert_const<concept { CapturedPattern => PatternOnly, Irrefutable => ::Kinds::Kind }!>;
assert_const<!concept { i32 => PatternOnly }!>;
assert_const<!concept { 42 => ::Kinds::Pattern }!>;

use AnySignature = patt fn(_ ...): _;
use AnyPrototype = patt fn(_: _ ...): _;
use AnyFunction = patt fn(...) { ... };
use AnyForm = patt form<...>;
use EmptySignature = fn(): i32;
use PartialProto = fn(i32, x: bool): i32;
use RepeatedSignature = fn(i32 ...): i32;
use RestSignature = fn(i32, ...): i32;
form WithoutResult<> { done i32; }
assert_const<concept {
    EmptySignature => AnySignature,
    RepeatedSignature => AnySignature,
    RestSignature => ::Kinds::FnType,
    PartialProto => AnyPrototype,
    Increment => AnyFunction,
    Increment => patt fn(_ ...): _ { ... },
    WithoutResult => AnyForm,
}!>;
assert_const<!concept { WithoutResult => patt form<...>: _ }!>;
assert_const<!concept { Signature => AnyPrototype }!>;
assert_const<!concept { Increment => AnySignature }!>;
assert_const<!concept { EmptySignature => patt fn(i32, ...): _ }!>;
assert_const<!concept { Proto => patt fn(_: _ ...): bool }!>;
assert_const<!concept { PartialProto => patt fn((as: ::Kinds::Name): _ ...) }!>;
assert(match 5 { (AnySignature | AnyFunction) | _ => 42 } == 42);
form PatternResult<>: patt _ { done patt true; }
assert_const<concept { true => PatternResult<> }!>;

use Delayed = @const { done 42; };
use Ordinary = { 42 };
assert_const<concept {
    @:Delayed => patt const { ... },
    Ordinary => patt { ... },
}!>;
assert_const<!concept { @:Delayed => const }!>;
assert_const<concept { Delayed => const }!>;
assert_const<!concept { Ordinary => const }!>;
assert_const<Delayed! == 42>;

use Make: form = struct<T: type> { field: T };
use Made: struct = Make<i32>;
assert_const<concept { Make => form, Made => type }!>;

form Check<T: struct>: concept { done concept { T => struct }; }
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
assert_const<concept { Build<> => struct }!>;

use End = @finish;
form NamedBlock<>: const @finish { done:@finish 42; }
form ComputedBlock<>: const @(End!) { done:End 42; }
assert_const<NamedBlock<> == ComputedBlock<>>;

use Alternative: patt = patt (as: struct | as: enum);
use patt as Captured: struct = Record;
assert_const<concept { Captured => Alternative, Choice => Alternative }!>;
let value: i32 = use N: const = 42 in N;
assert(value == 42);


let object: Record = Record{42};
use Field: ::Kinds::Expr = object.value;
assert_const<concept { Field => patt: ((_) . (Record::value)) }!>;
assert_const<!concept { Field => ::Kinds::Region }!>;
assert_const<concept { Record::value => ::Kinds::Region }!>;
assert(Field == 42);

{
    use Kinds = 1;
    use Number: const = 42;
    use NumberType: type = i32;
    assert_const<concept { Number => const, NumberType => type }!>;
};

use Never = ()!;
use NeverTuple = ((()!), i32);
assert_const<concept {
    i32 => patt type,
    i8 => BaseType, i16 => BaseType, i32 => BaseType, i64 => BaseType, isize => BaseType,
    u8 => BaseType, u16 => BaseType, u32 => BaseType, u64 => BaseType, usize => BaseType,
    f32 => BaseType, f64 => BaseType, bool => BaseType, char => BaseType, str => BaseType,
    Never => BaseType,
    Never => patt ()!,
    (type (loop {})) <=> Never,
    (()!,) <=> (),
    NeverTuple => patt (Never, i32),
    Record => patt struct,
    Choice => patt enum,
    (i32 | str) => ::Kinds::SumType,
    (<>) => patt <>,
}!>;
assert_const<!concept { () => BaseType }!>;
assert_const<!concept { () => patt ()! }!>;
assert_const<!concept { 42 => BaseType }!>;
assert_const<!concept { Record => BaseType }!>;
assert_const<!concept { (type i32) => BaseType }!>;
form Basic<T: BaseType>: BaseType => T;
assert_const<concept { Basic<char> <=> char }!>;
assert_const<concept { Basic<()!> <=> Never }!>;
fn diverge(): ()! { loop {} }
use Inferred = fn() { loop {} };
assert_const<concept { (type diverge()) <=> Never, (type Inferred()) <=> Never }!>;
fn answer(): i32 { 42 }
assert(answer(()!) == 42);
assert_const<!concept { (i32 | i32) => ::Kinds::SumType }!>;
form EmptyForm<> {}
form EmptyExit<>: <> { done; }
form ExplicitUnit<> { done (); }
use EmptyScope = const {};
assert_const<concept {
    EmptyForm<> => patt <>,
    EmptyExit<> => patt <>,
    ExplicitUnit<> <=> (),
    EmptyScope => patt <>,
}!>;

use PlaceDescription = patt (mut? _ = ...);
use WritablePlace = patt mut _ = ...;
use I32Place = patt mut? (_ as: i32) = ...;
fn temporary_array(): i32[1] { [42] }
let mut places = [20];
let mut bits = Bits{word: 42};
let mut place_checks = 0;
use Indexed = places[place_checks++];
use TemporaryIndex = temporary_array()[0];
use SliceIndex = places[..][0];
use Indirect = *(&object.value);
assert_const<concept {
    places => Place,
    object.value => Place,
    object.value => ::Kinds::Expr,
    bits.word => Place,
    bits.word => WritablePlace,
    Indexed => PlaceDescription,
    Indexed => I32Place,
    Indexed => WritablePlace,
    Indirect => Place,
    Cell => Place,
    Cell => ::Kinds::Region,
}!>;
assert_const<!concept { object.value => WritablePlace }!>;
assert_const<!concept { Indirect => WritablePlace }!>;
assert_const<!concept { TemporaryIndex => Place }!>;
assert_const<!concept { SliceIndex => Place }!>;
assert_const<!concept { Choice::ready => Place }!>;
assert_const<!concept { Record::value => Place }!>;
assert_const<!concept { Record::value <=> i32 }!>;
assert_const<!concept { 42 => Place }!>;
form KeepPlace<P: Place>: Place => P;
use field: Place = KeepPlace<object.value>;
assert(field == 42);
use PlaceOrLiteral = patt (mut? _ = ... | 42);
assert_const<concept { Indexed => PlaceOrLiteral, 42 => PlaceOrLiteral }!>;
use patt mut (as Selected) = ... = Indexed;
assert(place_checks == 0);
Selected = 42;
assert(place_checks == 1 && places[0] == 42);


use ReadPointer = i32*;
use WritePointer = mut i32*;
use WriteSlot = i32 mut**;
use WriteBoth = mut i32 mut**;
assert_const<const ReadPointer != WritePointer>;
assert_const<const (*^mut*^mut i32) == WriteBoth>;
assert_const<const (*^(mut*^mut i32)) == WriteBoth>;
assert_const<concept { WriteBoth => patt mut i32 mut**, WriteBoth => patt _* }!>;
assert_const<!concept { ReadPointer => patt mut _* }!>;
assert_const<const (true^!^!) == !(!true)>;
assert_const<(!^!^true) == true!!>;

let first_target = 1;
let second_target = 2;
let mut read_pointer: ReadPointer = &first_target;
let write_slot: WriteSlot = &mut read_pointer;
*write_slot = &second_target;
assert(**write_slot == 2);
assert_const<concept { *write_slot => patt mut _ = ..., **write_slot => patt _ = ... }!>;
assert_const<!concept { **write_slot => patt mut _ = ... }!>;

let mut write_target = 20;
let mut write_pointer: WritePointer = &mut write_target;
let write_both: WriteBoth = &mut write_pointer;
**write_both += 21;
let frozen_pointer = &mut write_target;
let read_slot: mut i32** = &frozen_pointer;
**read_slot += 1;
assert(write_target == 42);

let read_address: i32* = write_target^&;
let readdressed: i32* = &*write_pointer;
let write_address: mut i32* = write_target^&mut;
assert(*read_address == 42 && *readdressed == 42 && *write_address == 42);
let mut addressed = [20, 22];
let mut position = 0;
addressed[position++]^&mut^* += 22;
assert(position == 1 && addressed[0] == 42);

form ctrl_inject<x!: i32> @label {
    const @_ { done:@label x + 1; };
    done 0;
}
assert_const<(ctrl_inject 41) == 42>;

form inner_done<x: i32> @label {
    const @inner { done:@inner x; };
    done x + 1;
}
assert_const<inner_done<41> == 42>;
