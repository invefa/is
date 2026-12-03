let counter = 42;
use Parts = <kind: i32, slot: counter, @counter>;
assert_const<Parts::kind == 0>;
assert_const<concept { Parts.kind <=> i32, Parts.slot <=> counter }!>;
use patt <kind: as Element, ...> = Parts;
assert_const<concept { Element <=> i32 }!>;

form Collect<N: const ...> => N;
use Values = Collect< <10, right: 20>!, 12>;
assert_const<Values.0 + Values.1 + Values.2 == 42>;
assert_const<concept { Collect<> <=> patt <> }!>;

use Tail = <right: i32, @counter>;
use Extended = <0, Tail!>;
assert_const<Extended::right == 1>;
assert_const<concept { Extended.1 <=> i32, Extended.2 <=> @counter }!>;
assert_const<Collect< <20, 22>! >.0 + 22 == 42>;

form Select<T: type, X: T>: T => X;
use patt form<(as Names): (as Constraints) ...>: (as Result) = Select;
assert_const<concept { Names.0 <=> @T, Names.1 <=> @X }!>;
assert_const<Select<i32, 42> == 42>;

use Signature = fn(i32, bool, i32): str;
use patt fn((as Types) ...): (as Output) = Signature;
assert_const<concept { Types.1 <=> bool, Output <=> str }!>;
