use Calculation: pattern { _ } = { 20 + 22 };
assert_const<concept { Calculation <=> pattern { _ }, Calculation => i32 }>;

// The form supplies the subject to the concept.
form FitsCount<X: pattern _>: bool => concept { X => i32 };
use total: FitsCount = Calculation;
assert(total == 42);
assert_const<!concept { true => FitsCount }>;
assert_const<!concept { 42 <=> pattern { _ } }>;
