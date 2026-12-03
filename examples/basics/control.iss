let from_expression = if (true) 2 else { 0 };
let from_block = if false { 0 } else { 3 };
assert(from_expression == 2);
assert(from_block == 3);

fn sum_branch(first: bool): i32 {
    if (first) (let 20 as part) + part + 2 else part + (let 21 as part)
}
assert(sum_branch(true) == 42);
assert(sum_branch(false) == 42);

let mut i = 0;
let counted = while(i < 3) {
    i = i + 1;
} else i;
assert(counted == 3);

let found = while i > 0 {
    if(i == 2) break i;
    i = i - 1;
} else {
    0
};
assert(found == 2);
assert((while(false) assert(false) else 7) == 7);

let mut attempts = 0;
let picked = loop {
    attempts = attempts + 1;
    if(attempts < 3) continue;
    break attempts;
};
assert(picked == 3);

use choose = fn(early: bool): i32 {
    if early {
        return 10;
    };
    20
};

assert(choose(true) == 10);
assert(choose(false) == 20);

let mut reached_tail = false;
let delivered = {
    if(picked == 3) done 20;
    reached_tail = true;
    0
};
assert(delivered == 20);
assert(!reached_tail);
