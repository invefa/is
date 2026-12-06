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
