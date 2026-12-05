use Slice = mod "../../lib/slice";
use Text = mod "../../lib/text";
use Types = mod "../../lib/types";

use Index = Types::Option<usize>;
use Character = Types::Option<char>;
use Checked = Types::Result<usize, str>;

fn digit_position(input: char[]): Checked {
    match Slice::position<char>(input, Text::is_ascii_digit) {
        Index::some(as index) => Checked::ok(index),
        Index::none() => Checked::err("no ASCII digit"),
    }
}

let label = ['A', '-', '中', '7', 'z'];
let input = label[..];
assert(match digit_position(input) {
    Checked::ok(as index) => index == 3usize,
    Checked::err(_) => false,
});
assert(match digit_position(input[..3]) {
    Checked::ok(_) => false,
    Checked::err(as reason) => reason == "no ASCII digit",
});
assert(match Slice::first<char>(input) {
    Character::some('A') => true,
    _ => false,
});
assert(match Slice::last<char>(input) {
    Character::some('z') => true,
    _ => false,
});
assert(match Slice::get<char>(input, input.len) {
    Character::none() => true,
    _ => false,
});

let empty = input[..0];
assert(match Slice::first<char>(empty) { Character::none() => true, _ => false });
assert(match Slice::last<char>(empty) { Character::none() => true, _ => false });
assert(!Slice::any<char>(empty, Text::is_ascii_digit));
assert(Slice::all<char>(empty, Text::is_ascii_digit));
assert(Slice::any<char>(input, Text::is_ascii_digit));
assert(!Slice::all<char>(input, Text::is_ascii_alphanumeric));
assert(Slice::all<char>(input[3..], Text::is_ascii_alphanumeric));

let mut seen = 0;
fn inspect(value: char): bool {
    seen += 1;
    Text::is_ascii_digit(value)
}
assert(Slice::any<char>(input, inspect));
assert(seen == 4);
seen = 0;
assert(!Slice::all<char>(input, inspect));
assert(seen == 1);
seen = 0;
assert(!Slice::any<char>(empty, inspect) && Slice::all<char>(empty, inspect));
assert(seen == 0);

struct Entry { name: str, ready: bool };
let entries = [Entry{"draft", false}, Entry{"final", true}, Entry{"backup", true}];
fn ready(entry: Entry): bool { entry.ready }
assert(match Slice::position<Entry>(entries[..], ready) {
    Index::some(1usize) => true,
    _ => false,
});

// Equal payload types still produce distinct result variants.
use Shared = Types::Result<i32, i32>;
let failure = Shared::err(42);
assert(match failure { Shared::ok(_) => false, Shared::err(42) => true, _ => false });

assert(Text::is_ascii_digit('0') && Text::is_ascii_digit('9'));
assert(Text::is_ascii_alpha('Z') && Text::is_ascii_alpha('a'));
assert(!Text::is_ascii_alphanumeric('９') && !Text::is_ascii_alpha('中'));
assert(Text::is_ascii_whitespace(' ') && Text::is_ascii_whitespace('\t'));
assert(Text::is_ascii_whitespace('\u{b}') && Text::is_ascii_whitespace('\r'));
assert(!Text::is_ascii_whitespace('\u{e}') && !Text::is_ascii_whitespace('\u{a0}'));
