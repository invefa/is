let mut count = 0;
let direct = if(true) { count += 1; 42 } else { assert(false); 0 };
let braced = if true { count += 1; 42 } else { assert(false); 0 };
assert(direct == 42);
assert(braced == direct);
assert(count == 2);
assert((if false { 0 } else if true { 42 } else { 0 }) == 42);

let mut first = 0;
let mut second = 0;
let expression_loop = while (first < 3) { first += 1; } else first;
let block_loop = while second < 3 { second += 1; } else { second };
assert(expression_loop == 3);
assert(block_loop == expression_loop);

let mut visits = 0;
let choice = loop {
    visits += 1;
    if(visits == 1) continue;
    let inner = loop (break 40);
    break inner + visits;
};
assert(choice == 42);
assert(visits == 2);
assert((while(false) 1 / 0 else 42) == 42);

fn tick(n:i32*) { *n += 1; *n }
let mut ticks = 0;
use retained = const if (true) { tick(&ticks) } else { 0 };
assert(ticks == 0);
assert(retained == 1);
assert(retained == 2);
assert((const if false { 1 / 0 } else { 42 }) == 42);
