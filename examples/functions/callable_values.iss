// The implementation fixes a function in the type and stores its first argument inline.
use library = mod "../../lib/callable";
fn add(a: i32, b: i32): i32 => a + b;
use Adder = library::BindLeft<add>;
use Adder::*;
struct Table { base: i32 }
fn read_offset(patt: (as table: Table)[(as i: i32)]): Bound
    => bind(table.base + i);

let add20 = bind(20);
assert(add20(22) == 42);
assert(Table{16}[4](22) == 42);

fn receiver(log: mut i32*): Bound {
    *log = *log * 10 + 1;
    bind(20)
}
fn argument(log: mut i32*): i32 {
    *log = *log * 10 + 2;
    22
}
let mut order = 0;
assert(receiver(&mut order)(argument(&mut order)) == 42);
assert(order == 12);
