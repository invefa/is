fn row_total(row:i32[2]):i32 {
    row[0] + row[1]
}

let mut grid:i32[3;2] = [[1,2], [3,4], [5,6]];
let saved = grid;
let row:usize = 1;
grid[row;0] = 38;

assert(row_total(grid[row]) == 42);
assert(saved[row][0] == 3);

const coefficients = [1.25f32, 2.5f32];
assert_const<coefficients[1] == 2.5f32>;

let empty:u8[0] = [];
assert_const<const u8[0] == u8[0usize]>;
