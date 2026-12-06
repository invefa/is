enum Reading { empty, number(i32), pair(i32, bool) }
use Explicit: enum = enum {
    pub use empty: let = let: ();
    pub use number: let = let: i32;
    pub use pair: let = let: (i32, bool);
};
assert_const<const Reading == Explicit>;
assert_const<concept {
    Reading::empty => patt let mut: (),
    Reading::number => patt let mut: i32,
}!>;

enum Local {
    use empty: let = let: ();
    use count: let = let: i32;
    use amount = count;
}
assert_const<concept { Local::amount <=> Local::count }!>;
fn read(value: Local): i32 => match value {
    empty() => 0,
    count(as n) => n,
};
assert(read(Local{ _.count = 42 }) == 42);
assert(read(Local{ count: 42 }) == 42);
assert(read(Local{ .amount = 42 }) == 42);
assert(read(Local::amount(42)) == 42);
use Amount = Local::amount;
assert(read(Amount(42)) == 42);
assert(read(Local{ _.empty = () }) == 0);
assert(read(Local::empty()) == 0);
let inferred: Local = _{ count: 42 };
assert(read(inferred) == 42);

let mut effects = 0;
fn ping(target: mut i32*): () {
    *target += 1;
}
assert(read(Local{ _.empty = ping(&mut effects) }) == 0);
assert(effects == 1);

fn read_pair(value: Reading): i32 => match value {
    pair((as n, true)) => n,
    _ => 0,
};
assert(read_pair(Reading::pair(42, true)) == 42);
assert(read_pair(Reading::pair((42, true))) == 42);
assert(read_pair(Reading{ _.pair = (42, true) }) == 42);

struct Entry { number: i32, ready: bool }
enum Packet { received(Entry) }
fn read_entry(value: Packet): i32 => match value {
    received(Entry { number: as n, ready: true }) => n,
    _ => 0,
};
assert(read_entry(Packet::received(42, true)) == 42);
assert(read_entry(Packet{ _.received = Entry{42, true} }) == 42);
