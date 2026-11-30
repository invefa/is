let mut answer = 0;
use base = 20 in answer += base;
const extra = 21 in answer += extra;
let mut one = 0 in answer += ++one;
assert(answer == 42);

let mut x = 20;
assert(x++ + ++x == 42);
assert(x == 22);

let mut values = [20, 22];
let mut i = 0;
values[i++] += values[1];
assert(i == 1);
assert(values[0] == 42);

assert((1u8 << 7) == 128u8);
assert((-2i8 >> 1) == -1i8);
assert((12u8 & 10u8) == 8u8);
assert((12u8 | 10u8) == 14u8);
assert(((12u8 & 10u8) xor 2u8) == 10u8);
assert(~0u8 == 255u8);
assert(true || (1 / 0 == 0));
assert(false^!);
assert(!^ (6 * 7) == 42);
