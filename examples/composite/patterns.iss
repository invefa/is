struct Sample {
    value: i32,
    ready: bool = true,
    use count = value;
};

// A struct type pattern captures the region declaration through a field alias.
use pattern struct { count: (let: i32) as count_field, ... } = Sample;
assert_const<concept { count_field <=> Sample::value }!>;

let samples = [Sample{20}, Sample{22, false}];
let pattern [
    Sample { count: as first, ... },
    Sample { value: as second, ... },
] = samples;
assert(first + second == 42);

fn first_ready(values: Sample[2]): i32 {
    match values {
        [Sample { ready: true, value: as n }, ...] => n,
        [_, Sample { ready: true, value: as n }] => n,
        _ => 0,
    }
}
assert(first_ready(samples) == 20);
assert(first_ready([Sample{20, false}, Sample{22}]) == 22);
assert(first_ready([Sample{20, false}, Sample{22, false}]) == 0);


// A type's member bindings include aliases. Both names select the same region.
use pattern struct {
    use value: let = (let: i32) as value_region;
    use count = _ as count_region;
    ...
} = Sample;
assert_const<concept { value_region <=> count_region }!>;
