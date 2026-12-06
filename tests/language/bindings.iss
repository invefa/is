use seed = 1;
use deferred = seed + 41;
use seed:_ = 100;
assert(seed == 100);
assert(deferred == 42);

use number: ::Kinds::Region = let mut:i64 = 20;
use alias: ::Kinds::Region = number;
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

use BlockKind = Kinds::Scope;
use a_block:BlockKind = {42};
assert(a_block == 42);
form AcceptNumber<N:i32>:i32 => N;
assert_const<AcceptNumber<42> == 42>;
form SameType<T:Kinds::Type>:Kinds::Type => T;
assert_const<const SameType<i32> == i32>;
{
    use region = i32;
    use literal = str;
    use Kinds = 1;
    use by_type:region = 42;
    let by_kind = by_type;
    assert(by_kind == 42);
};

let scoped_value = (use input = 20 in input + 22);
assert(scoped_value == 42);
use ScopedType = use Inner = i32 in const Inner;
let scoped_typed:ScopedType = 42;
assert(scoped_typed == 42);

fn touch(counter:mut i32*):bool {
    *counter += 1;
    true
}
let mut touches = 0;
let short_circuited = false && (let touch(&mut touches) as ready);
assert(!short_circuited);
assert(ready);
assert(touches == 1);
let chosen = if (false) (let touch(&mut touches) as unused_arm) else true;
assert(chosen);
assert(touches == 1);
let skipped_initial = let skipped = touch(&mut touches) in 42;
let scoped_wide: i64 = use Unused = i64 in 42;
assert(skipped_initial == 42 && touches == 1);
assert(scoped_wide == 42i64);
let shared_initial = let shared = touch(&mut touches) in shared && shared;
assert(shared_initial && touches == 2);
let mixed_initial = let { used = touch(&mut touches), idle = touch(&mut touches) } in used;
assert(mixed_initial && touches == 3);
use DeferredInitial = const {
    let local = touch(&mut touches);
    { local && local }
};
assert(touches == 3);
assert(DeferredInitial && touches == 4);

let mut indexed = [20, 22];
(use Index = 0 in indexed[Index]) = 42;
assert(indexed[0] == 42);
use SumOfFields = use Index = 1 in indexed[0] + indexed[Index];
assert_const<concept { SumOfFields => patt expr (_ + _) }!>;
assert(SumOfFields == 64);
let postposed_use = (use 20 + 22 as deferred_sum);
assert(postposed_use == deferred_sum);
fn local_postposed(n:i32) => (let n + 1 as result:i32);
assert(local_postposed(41) == 42);
const scoped_constant = use a = 20 in use b = a + 2 in const a + b;
assert_const<scoped_constant == 42>;
use scoped_done = const {
    use x = 42 in if (true) done x;
    0
};
assert_const<scoped_done == 42>;

use Target = @const { done 42; };
use Indirection = @Target;
use Direct: ::Kinds::Name = @:Indirection;
assert_const<@:Indirection!! == 42>;
assert_const<@Indirection!! == 42>;
use Labels = space {
    pub use local = @Target;
};
use PathTarget: ::Kinds::Name = @:Labels::local;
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

use let mut := 20 as cell;
use cell as same_cell;
same_cell += 22;
assert(cell == 42);
use struct { value: i32 } as PostposedType;
let postposed_struct = PostposedType{42};
assert(postposed_struct.value == 42);
use ScopedTypeWithoutConst = use T = i32 in T;
assert_const<const ScopedTypeWithoutConst == i32>;
use scoped_literal = use n = 42 in n;
assert_const<scoped_literal == 42>;
use p = i32 in concept { 1 => p };
use ExistingScope = { 42 };
use ScopedAlias = use T = i32 in ExistingScope;
assert_const<concept { ScopedAlias <=> ExistingScope }!>;
assert(ScopedAlias == 42);

form BindingName<> => @computed_target;
use (BindingName<>) = 42;
assert_const<computed_target == 42>;
