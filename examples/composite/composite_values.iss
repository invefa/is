// Tuple positions and names refer to the same components.
use Entry = (count: i32, ready: bool);
let mut entry: Entry = (20, true);
entry.count = entry.0 + 22;
assert(entry.count == 42);
assert(entry.ready);

struct Point {
    x: i32,
    y: i32,
};
let mut points: Point[2] = [_{1, 2}, _{20, 22}];
let view: Point[] = points[1..];
points[1].x = 40;
assert(view.len == 1usize);
assert(view[0].x == 20);
assert(points[1].x == 40);

let mut left = [20, 0];
let mut right = [0, 22];
let rows: mut i32[2]*[2] = [&mut left, &mut right];
// Both forms dereference a row pointer before indexing the row.
rows[0]^*[1] = (*rows[1])[1];
assert(left[0] + left[1] == 42);

enum Reading {
    missing,
    received(i32, bool),
};
fn read(value: Reading): i32 {
    match value {
        Reading::received((as count, true)) => count,
        Reading::received(_) | Reading::missing() => 0,
    }
}
assert(read(Reading::received(42, true)) == 42);
assert(read(Reading::received(42, false)) == 0);
assert(read(Reading::missing()) == 0);

union Bits {
    integer: u32,
    real: f32,
    byte: u8,
    use low = byte;
};
let mut bits = Bits{integer: 1065353216};
assert(bits.real == 1f32);
bits.low = 1u8;
assert(bits.integer == 1065353217u32);
let copy = bits;
bits.real = 2f32;
assert(copy.integer == 1065353217u32);
assert(bits.integer == 1073741824u32);
