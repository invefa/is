use Original = (x: i32, y: bool);
use Same = (x: i32, y: bool);
use Renamed = (a: i32, y: bool);

use Nominal = type Original;
use AnotherNominal = type Original;
use Alias = Nominal;

assert(const Original == Same);
assert(const Original != Renamed);
assert(const Nominal != AnotherNominal);
assert(const Nominal == Alias);

use Grid = i32[2;3];
use Transposed = i32[3][2];

assert(const Grid == i32[1 + 1;3]);
assert(const Grid == i32[2][3]);
assert(const Grid != Transposed);

use Event = enum { empty, number(i32) };
use Number = Event::number;
use SameEvent = enum { empty(), number(i32) };
use Reordered = enum { number(i32), empty };

assert(const Event == SameEvent);
assert(const Event != Reordered);

use Bits = union {
    integer: i32, flag: bool;
    use alias = integer;
};
assert(const Bits::alias == Bits::integer);
