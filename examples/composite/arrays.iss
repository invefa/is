fn row_total(row: i32[2]): i32 {
    row[0] + row[1]
}

// The outer dimension counts rows. The inner dimension counts cells per row.
let mut grid: i32[3; 2] = [[1, 2], [3, 4], [5, 6]];
assert_const<const i32[3; 2] == i32[3][2]>;
assert_const<const i32^[2; 3] == i32[3][2]>;
let saved = grid;
let row: usize = 1;
grid[row; 0] = 38;

assert(row_total(grid[row]) == 42);
assert(saved[row][0] == 3);
assert(grid^[0; row] == grid[row][0]);

const coefficients = [1.25f32, 2.5f32];
assert_const<coefficients[1] == 2.5f32>;

let empty: u8[0] = [];
assert(empty.len == 0usize);
assert_const<const u8[0] == u8[0usize]>;

// Numeric keys select individual positions. Parentheses evaluate the bitwise OR as one key.
let keyed: i32[5] = [0 => 4, 3: 2, (0 | 1) => 3, 4 => 1, 2 => 0];
assert(keyed[0] == 4 && keyed[1] == 3 && keyed[3] == 2);

enum Event { idle, reading(i32), paused, failed, complete };

// Values with the same enum variant share one position regardless of payload.
let mut cost: i32[Event] = [
    _ => 0,
    |failed, complete| => 4,
    reading: 2,
    1,
];
assert(cost[Event::idle] == 1 && cost[Event::paused] == 0);
assert(cost[Event::reading(5)] == cost[Event::reading(9)]);
cost[Event::reading(99)] = 22;
assert(cost[Event::reading(0)] == 22 && cost[Event::complete] == 4);
