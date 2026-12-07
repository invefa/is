use Pointers = mod "pointer_ops.is";

let mut value = 20;
Pointers::add(&mut value, 22);
assert(*Pointers::same(&value) == 42);

// A local binding can still be resolved to a particular function.
let same = Pointers::same;
let selected = { done same(&value); };
assert(*selected == 42);

// Capture the region itself. A pointer created inside the call stays local.
fn make_reader() {
    let saved = 42;
    fn(): i32 { let p = &saved; *p }
}
assert(make_reader()() == 42);
