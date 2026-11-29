use seed = 1;
use deferred = seed + 41;
use seed:_ = 100;
assert(seed == 100);
assert(deferred == 42);

use number:region = let mut:i64 = 20;
use alias:region = number;
use before = alias + 1i64;
let saved:i64 = alias + 1i64;
alias += 21i64;
assert(number == 41i64);
assert(before == 42i64);
assert(saved == 21i64);

let number:str = "other";
assert(number == "other");
assert(const alias == (@:alias));
use alias:i64 = alias;
assert(alias == 41i64);

use fit = i64;
use is = i32;
use same:fit = alias;
use code:is = 42;
assert(const same == alias);
assert(code == 42);

let scoped_value = (use input = 20 in input + 22);
assert(scoped_value == 42);
use ScopedType = use Inner = i32 in Inner;
let scoped_typed:ScopedType = 42;
assert(scoped_typed == 42);
const scoped_constant = use a = 20 in use b = a + 2 in const a + b;
assert_const<scoped_constant == 42>;
use scoped_done = const {
    use x = 42 in if true { done x; };
    0
};
assert_const<scoped_done == 42>;

use Target = @const { done 42; };
use Indirection = @Target;
use Direct:name = @:Indirection;
assert_const<@:Indirection!! == 42>;
assert_const<@Indirection!! == 42>;
use Labels = space {
    pub use local = @Target;
};
use PathTarget:name = @:Labels::local;
assert_const<@:Labels::local!! == 42>;

use 41 + 1 as computed;
let computed as result:i32;
assert(result == 42);
assert({
    use { a = 20, b = a + 2 } in done a + b;
    0
} == 42);
assert({
    let 42 as local:i32 in done local;
    0
} == 42);
assert({
    const local = 6 * 7 in done local;
    0
} == 42);
