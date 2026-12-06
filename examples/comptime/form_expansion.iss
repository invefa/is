// Construction sees definition-site bindings. Unresolved names use the caller.
use offset = 2;
form! publish<N: i32>: i32 @_ {
    pub use answer = N + offset;
    pub @notify;
    done answer + @extra;
}
let mut calls = 0;
fn note(): () { calls += 1; }
assert({
    use offset = 100;
    use notify = note();
    use extra = 19;
    publish!<21>;
    0
} == 42);
assert(calls == 1);

form! bind<N: i32> {
    pub use answer = N;
}
bind!<42>;
assert(answer == 42);

form! replace<N: i32> {
    pub use answer := N;
}
replace!<20>;
assert(answer == 20);

// A retained name can be resolved after reaching the end of a definition-side chain.
use Unresolved = @action;
form! run_deferred<> {
    pub Unresolved;
}
{
    use action = note();
    run_deferred!<>;
};
assert(calls == 2);

form! increment<> {
    pub @calls += 1;
}
increment!<>;
assert(calls == 3);

form! make_region<> {
    let base: i32 = 38;
    pub let mut result: i32 = base + 2;
}
make_region!<>;
result += 2;
assert(result == 42);

// An explicit @ asks for the call-site binding even when the definition has one.
use collision = 70;
form! select_names<> {
    pub use from_definition = collision;
    pub use from_call = @collision;
    pub use retained: ::Kinds::Name = @@collision;
    pub use missing_from_definition = implicit_argument;
    pub use (@new_name) := from_call;
}
{
    use collision = 42;
    use implicit_argument = 2;
    use new_name = 10;
    select_names!<>;
    assert(from_definition == 70 && from_call == 42);
    assert((@:retained)! == 42);
    assert(missing_from_definition == 2 && new_name == 42);
};

form! caller_value<> => @collision;
{
    use collision = 42;
    assert(caller_value!<> == 42);
};

form! keep_delayed<> => @const { done @ordinal; };
use ordinal = 42;
use Delayed = keep_delayed!<>;
use ordinal := 7;
assert_const<Delayed == 42>;
