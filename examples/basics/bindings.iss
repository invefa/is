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
use saved_value: pattern let: _ = value;
let value: str = "some";
assert(value == "some");
assert(saved_value == 42);

use UnboundName = pattern use (as N) = @:N;
use name = 42;
use Saved = @name;
use name = @name;
use pattern UnboundName = @name;
assert_const<concept { (@:N) <=> (@name) }!>;
assert_const<Saved! == 42>;

space Links {
    pub use first = @second;
    pub use second = @third;
    pub use third = @first;
};
use pattern use (as First) = (as Next) = Links::first;
assert_const<concept { (@:First) <=> Links::first, (@:Next) <=> Links::second }!>;
assert_const<!concept { Links::first <=> UnboundName }!>;
