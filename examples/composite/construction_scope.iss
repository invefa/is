struct Point {
    x: i32,
    y: i32,
    scale: i32 = 2,
    use x_alias = x;
};

let mut p = Point{
    x_alias: 20,
    use offset = 22;
    .y = _.x + offset,
};
assert(p.y == 42);
assert(p.scale == 2);

let pointer = &mut p;
pointer.y++;
assert(p.y == 43);

use Bits = union { word: u32, byte: u8 };
let bits = Bits{
    word: 256,
    byte: _.byte + 42u8,
};
assert(bits.word == 298u32);

let mut row = [10, 20, 30];
let matrix: mut i32[3]*[2] = [&mut row, &mut row];
matrix[1]^*[2] = 42;
assert(matrix[0]^*[2] == 42);
