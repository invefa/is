use Calculation: patt { ... } = { 20 + 22 };
concept ValidCalculation { Calculation => patt { ... }, Calculation => i32 };
assert_const<ValidCalculation!>;

concept FitsCount<X: patt _> { X => i32 }
use total: FitsCount = Calculation;
assert(total == 42);
assert_const<!FitsCount<true>!>;

space Factory {
    pub fn make(value: i32): i32 => value + 1;
}
concept CanMake<S: patt _> { S::make => fn(i32): i32 }
form Maker<S: CanMake> => S::make;

use Check = CanMake<Factory>;
assert_const<Check!>;
use make = Maker<Factory>;
assert(make(41) == 42);

use Empty = space {};
assert_const<!CanMake<Empty>!>;

use patt space { use make = (as FactoryMake); } = Factory;
use patt fn(value: i32): i32 { ... } = FactoryMake;
assert(FactoryMake(41) == 42);

concept CountRequirement { 42 => i32 };
use patt concept { (as Subject) => (as Constraint) } = CountRequirement;
assert_const<Subject == 42>;
assert_const<concept { Constraint <=> i32 }!>;

use IntValue = concept {
    use T = i32;
    _ => T;
};
use PositiveSample = patt 42;
use CheckedSample = IntValue & PositiveSample;
use n: CheckedSample = 42;
use FitsSample = concept n => i32 & n <=> 42;
assert_const<FitsSample!>;

use Worded = patt (true as flag);
use Choice = IntValue | Worded;
use patt Choice = true;
assert_const<flag>;
