struct Sample {
    value: i32,
    ready: bool = true,
    use count = value;
};

// A struct type pattern captures the region declaration through a field alias.
use patt struct { count: (let mut: i32) as count_field, ... } = Sample;
assert_const<concept { count_field <=> Sample::value }!>;

let samples = [Sample{20}, Sample{22, false}];
let patt [
    Sample { count: as first, ... },
    Sample { value: as second, ... },
] = samples;
assert(first + second == 42);

fn first_ready(values: Sample[2]): i32 {
    match values {
        [Sample { value: as n, ready: true }, ...] => n,
        [_, Sample { value: as n, ready: true }] => n,
        _ => 0,
    }
}
assert(first_ready(samples) == 20);
assert(first_ready([Sample{20, false}, Sample{22}]) == 22);
assert(first_ready([Sample{20, false}, Sample{22, false}]) == 0);


// A type's member bindings include aliases. Both names select the same region.
use patt struct {
    use value: let = (let mut: i32) as value_region;
    ...;
    use count = _ as count_region;
    ...
} = Sample;
assert_const<concept { value_region <=> count_region }!>;

// An unordered pattern chooses distinct items and keeps the first complete match.
use patt [as first_other, 1, ..?] = [1, 2, 3];
assert_const<first_other == 2>;

use SampleOrText = Sample | str;
assert_const<concept { SampleOrText <=> patt |str, Sample| as: type }!>;

// The call pattern captures the target and arguments before the call runs.
use reading = first_ready(samples);
use patt: ((as Inspect)(as Input, ...)) = reading;
assert(Inspect(Input) == 20);

// An initializer pattern captures the input to the field, before construction runs.
use Build = Sample{count: 20};
use patt Sample { _.Sample::value = as Initial; ... } = Build;
assert_const<concept { Build <=> ::Kinds::Construct }!>;
assert_const<Initial == 20>;
