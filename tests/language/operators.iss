let mut state = 0;
use mark = { state += 1; true };
assert(!(false && mark));
assert(!(false & mark));
assert(true || mark);
assert(true | mark);
assert(state == 0);
assert(true && mark);
assert(false | mark);
assert(state == 2);

let mut post = 20;
let mut pre = 20;
assert(post++ + ++post == 42);
assert(pre^++ + ++^pre == 42);
assert(post == 22);
assert(pre == 22);

let mut cell = [20, 22];
let mut next = 0;
cell[next++] += cell[1];
assert(next == 1);
assert(cell[0] == 42);
assert(cell[1] == 22);
const updated = ({
    let mut cells = [20, 22];
    let mut here = 0;
    cells[here++] += cells[1];
    cells[0] + here
});
assert_const<updated == 43>;
assert(updated == cell[0] + next);

let first:i32;
let second:i32;
let mut calls = 0;
fn next_value() {
    calls += 1;
    42
}
assert((first = second = next_value()) == 42);
assert(first == second);
assert(calls == 1);

let mut index = 0;
let mut cells = [20, 22];
let assigned = { cells[index++] += cells[1] };
assert(assigned == 42);
assert(cells[0] == 42);
assert(index == 1);

let mut order = 0;
let assigned_element = cells[{ order = order * 10 + 2; 1 }] = { order = 1; 42 };
assert(assigned_element == 42);
assert(cells[1] == 42);
assert(order == 12);

let mut first_pair = [0, 0];
let mut second_pair = [0, 0];
let pair = first_pair = second_pair = [20, 22];
first_pair[0] = 0;
assert(pair[0] + second_pair[1] == 42);

const chain = ({
    let outer:i32;
    let inner:i32;
    let result = outer = inner = 42;
    result + outer + inner
});
assert_const<chain == 126>;

let mut bits = 128u8;
bits >>= 3;
bits <<= 1;
bits xor= 10u8;
assert(bits == 42u8);
assert_const<(((128u8 >> 3) << 1) xor 10u8) == 42u8>;
assert_const<(-16i8 >> 3) == -2i8>;
assert((~0u8 & 42u8) == bits);
assert(3u8 << 1 + 1 == 12u8);
assert_const<3u8 << 1 + 1 == 12u8>;
