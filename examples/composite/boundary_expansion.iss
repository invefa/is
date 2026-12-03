let mut evaluations = 0;
fn pair(): (i32, i32) {
    evaluations += 1;
    (20, 22)
}
fn add(left: i32, right: i32) => left + right;
assert(add(pair()!) == 42);
let values = (1, pair()!, 2);
assert(values.1 + values.2 == 42 && evaluations == 2);

let mut order = 0;
fn head(): i32 { order = order * 10 + 1; 1 }
fn rest(): (i32, i32) { order = order * 10 + 2; (2, 3) }
fn add_three(a: i32, b: i32, c: i32) => a + b + c;
assert(add_three(head(), rest()!) == 6 && order == 12);

fn first(pivot: i32, tail: i32 ...): i32 =>
    if tail.len == 0usize { pivot } else { pivot + tail[0] };
assert(first(20, 22) == 42 && first(42) == 42);

struct Point { x: i32, y: i32 };
let base = Point{20, 0};
let updated = Point{base!, y: 22};
assert(updated.x + updated.y == 42);

struct Animal { food: i32 };
struct Dog { super!: Animal, age: i32 };
let mut dog = Dog{Animal{20}, 4};
dog.food += 22;
assert(dog.super.food == 42);
assert(const dog.food == (dog.Dog::super).Animal::food);

struct HiddenDog { _!: Animal };
let hidden = HiddenDog{Animal{42}};
assert(hidden.food == 42);
