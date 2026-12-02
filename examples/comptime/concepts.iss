use Calculation: pattern { ... } = { 20 + 22 };
concept ValidCalculation { Calculation <=> pattern { ... }, Calculation => i32 };
assert_const<ValidCalculation!>;

concept FitsCount<X: pattern _> { X => i32 }
use total: FitsCount = Calculation;
assert(total == 42);
assert_const<!FitsCount<true>!>;

space Factory {
    pub fn make(value: i32): i32 => value + 1;
}
concept CanMake<S: pattern _> { S::make => fn(i32): i32 }
form Maker<S: CanMake> => S::make;

use Check = CanMake<Factory>;
assert_const<Check!>;
use make = Maker<Factory>;
assert(make(41) == 42);

use Empty = space {};
assert_const<!CanMake<Empty>!>;

use pattern space { use make = (as FactoryMake); } = Factory;
use pattern fn(value: i32): i32 { ... } = FactoryMake;
assert(FactoryMake(41) == 42);

concept CountRequirement { 42 => i32 };
use pattern concept { (as Subject) => (as Constraint) } = CountRequirement;
assert_const<Subject == 42>;
assert_const<concept { Constraint <=> i32 }!>;
