let mut counter = 1;
use alias = counter;
use next = {
    alias = alias + 1;
    alias
};

let saved = next;
assert(saved == 2);
assert(counter == 2);

alias = 5;
assert(counter == 5);

let later = {
    use alias = 99;
    let result = next;
    assert(alias == 99);
    result
};

assert(later == 6);
assert(counter == 6);

let value: i32 = 42;
use saved_value: ::Kinds::Region = value;
let value: str = "some";
assert(value == "some");
assert(saved_value == 42);
