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
