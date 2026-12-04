assert(0b10_1010 == 42);
assert(0o52 == 42);
assert(0X2A == 42);
assert(0042 == 42);
assert(-0x80i8 == -128i8);
assert(0xffff_ffff_ffff_ffffu64 == 18446744073709551615u64);
let byte: u8 = 0o377;
assert(byte == 255u8);
assert_const<concept { 0x2a <=> 42 }!>;

let sign: char = '中';
fn identity(x: char): char { x }
assert(identity(sign) == '\u{4e2d}');
assert('\n' < 'A');
assert('\'' != '\\');
assert_const<(const ('🚀' == '\u{1f680}'))>;
assert_const<concept { (type sign) <=> char }!>;

fn digits(a: i32, b: i32, c: i32): i32 { 100 * a + 10 * b + c }
fn four(a: i32, b: i32, c: i32, d: i32): i32 { 1000 * a + 100 * b + 10 * c + d }
fn five(a: i32, b: i32, c: i32, d: i32, e: i32): i32 {
    10000 * a + 1000 * b + 100 * c + 10 * d + e
}
let x = 4;
let y = 5;
assert(x->digits(1, 2, _) == 124);
assert((x, y)!->five(1, 2, 3, _) == 12345);
assert((x, y)!->five(1, 2, 3) == 45123);
let mut effects = 0;
fn next(): i32 { effects += 1; effects }
fn pair(): (i32, i32) { (next(), next()) }
assert(pair()!->four(next(), _, next()) == 1234);
assert(effects == 4);

form Collect<N: const ...> { done N; }
use A = 4^Collect<1, _, 3>;
use B = <4, 5>!^Collect<1, _, 3>;
use C = <4, 5>!^Collect<1, 3>;
assert_const<concept { A <=> patt <1, 4, 3> }!>;
assert_const<concept { B <=> patt <1, 4, 5, 3> }!>;
assert_const<concept { C <=> patt <4, 5, 1, 3> }!>;

use Arithmetic = type 1 + 1;
use Return = type next();
struct Sample { value: i32 }
use Constructed = type Sample{ 42 };
assert_const<concept { Arithmetic <=> i32, Return <=> i32, Constructed <=> Sample }!>;
assert(effects == 4);
type Distinct = i32;
assert_const<!concept { Distinct <=> i32 }!>;
assert_const<concept { (type (1 / 0)) <=> i32 }!>;

fn ascending(n: i32): i32 { match n { 1..100..2 => 1, _ => 0 } }
assert(ascending(1) == 1);
assert(ascending(2) == 0);
assert(ascending(99) == 1);
assert(ascending(100) == 0);
fn descending(n: i32): i32 { match n { 100..=0..-3 => 1, _ => 0 } }
assert(descending(100) == 1);
assert(descending(1) == 1);
assert(descending(0) == 0);
fn at_bound(n: u8): i32 { match n { 254..=255 => 1, _ => 0 } }
assert(at_bound(255u8) == 1);

fn letter(c: char): i32 { match c { 'a'..='z'..2 => 1, '0'..='9' => 2, _ => 0 } }
assert(letter('a') == 1);
assert(letter('b') == 0);
assert(letter('7') == 2);
assert(letter('中') == 0);

fn wide(n: i64): i32 {
    match n {
        -0x8000_0000_0000_0000i64..=0x7fff_ffff_ffff_ffffi64..0x8000_0000_0000_0000u64 => 1,
        _ => 0,
    }
}
assert(wide(0i64) == 1);
assert(wide(1i64) == 0);
assert_const<(const (match 99 { 1..=99..2 => true, _ => false }))>;
assert_const<concept { 5 <=> patt 1..=5..2, 0 <=> patt 4..=0..-2 }!>;
