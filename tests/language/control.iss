let mut count = 0;
let direct = if(true) { count += 1; 42 } else { assert(false); 0 };
let braced = if true { count += 1; 42 } else { assert(false); 0 };
assert(direct == 42);
assert(braced == direct);
assert(count == 2);
assert((if false { 0 } else { if true { 42 } else { 0 } }) == 42);

fn branch_local(cond: bool): i32 {
    if (cond) (let 1 as x) + x + 1 else x + (let 2 as x) + 2
}
assert(branch_local(true) == 3);
assert(branch_local(false) == 6);

let mut first = 0;
let mut second = 0;
let expression_loop = while (first < 3) { first += 1; } else first;
let block_loop = while second < 3 { second += 1; } else { second };
assert(expression_loop == 3);
assert(block_loop == expression_loop);

let mut visits = 0;
let choice = loop {
    visits += 1;
    if(visits == 1) continue;
    let inner = loop (break 40);
    break inner + visits;
};
assert(choice == 42);
assert(visits == 2);
assert((while(false) 1 / 0 else 42) == 42);

fn tick(n:mut i32*) { *n += 1; *n }
let mut ticks = 0;
use retained = const if (true) {{ tick(&mut ticks) }} else { 0 };
assert(ticks == 0);
assert(retained == 1);
assert(retained == 2);
assert((const if false { 1 / 0 } else { 42 }) == 42);

let labeled_result = @out {
    { if (true) done:@out 42 else (); };
    0
};
assert(labeled_result == 42);

let labeled_while = while@search true {
    done:@search 42;
} else {
    0
};
assert(labeled_while == 42);

let mut rounds = 0;
while@outer rounds < 2 @iteration {
    rounds += 1;
    if (rounds == 1) done:@iteration;
    loop { continue:@outer; };
    assert(false);
};
assert(rounds == 2);

let labeled_loop = loop@outer {
    loop { break:@outer 42; };
};
assert(labeled_loop == 42);

let labeled_if = if@choice (true) (done:@choice 42) else 0;
assert(labeled_if == 42);

use Selected = enum { missing, present };
let labeled_match = match@selection Selected::present() {
    missing => 0,
    present => done:@selection 42,
};
assert(labeled_match == 42);

use const_label = const @out {
    const @inner { done:@out 42; };
    0
};
assert_const<const_label == 42>;

@__exit0 {};
let numbered = {
    let inner = { use x = 2 in done x; 0 };
    use x = 40 in done x + inner;
    0
};
assert(numbered == 42);

form KeepName<N: ::Kinds::Name>: ::Kinds::Name => @:N;
use outer_name = KeepName<@computed>;
let computed_if = if@(KeepName<@computed>) (true) done:outer_name 42 else 0;
assert(computed_if == 42);
let computed_scope = @(outer_name!) {
    done:computed 42;
};
assert(computed_scope == 42);
let mut tries = 0;
let computed_loop = loop@(outer_name!) {
    tries += 1;
    if (tries == 1) continue:outer_name;
    break:KeepName<outer_name> 42;
};
assert(tries == 2 && computed_loop == 42);
use DefinedElsewhere = @(const { use computed = 7; done @computed; });
let same_spelling = @(DefinedElsewhere!) { done:DefinedElsewhere (42); };
assert(same_spelling == 42);
let computed_while = while@(outer_name!) true { break:outer_name 42; } else { 0 };
assert(computed_while == 42);
let computed_match = match@(outer_name!) Selected::present() {
    missing => 0,
    present => done:outer_name 42,
};
assert(computed_match == 42);
use ComputedConst = const @(outer_name!) { done:@(outer_name!) 42; };
assert_const<ComputedConst == 42>;
assert(@outer { let x = 42; done:outer x; } == 42);
assert(@outer { done:(const { done @outer; }) 42; } == 42);
assert(@outer { done:(outer) (42); } == 42);
assert(@outer { done:(@outer) 42; } == 42);
assert(@outer { done:@outer { 42 }; } == 42);
assert(@outer { done:@outer -42; } == -42);
let array_exit = @outer { done:@outer [20, 22]; };
assert(array_exit[0] + array_exit[1] == 42);
assert(@(KeepName<@calculated>) { done:KeepName<@calculated> 42; } == 42);
assert(@(KeepName<KeepName<@nested>>) { let n = 42; done:KeepName<KeepName<@nested>> n; } == 42);
assert(@shadow { use shadow = 0; done:@shadow 42; } == 42);
let body_result = @result {
    let mut i = 0;
    while i < 2 @(outer_name!) {
        i += 1;
        if (i == 1) done:outer_name;
        done:result 42;
    };
    0
};
assert(body_result == 42);
let ignored_computed = {
    @(KeepName<@_>) { if (true) done 42 else 0; };
    0
};
assert(ignored_computed == 42);
fn remaining() => (20, 22);
let expanded_exit = {
    let values = (if (true) done 42 else 0, remaining()!);
    values.0
};
assert(expanded_exit == 42);


@reuse {};
@reuse {};

assert((if (true) { 42 } else 0) == 42);
assert((if (false) 0 else { 42 }) == 42);
assert((if (true) const { 42 } else 0) == 42);
assert({ if (true) done 42 else (); 0 } == 42);
assert({ if (true) { done 0; } else 0; 42 } == 42);

form FinishFn<X!: i32> @form_body {
    @_ { done X + 1; }
}
fn injected_done(): i32 {
    FinishFn 41;
    0
}
fn scoped_done(): i32 {
    let inner = { done 40; };
    inner + 2
}
fn nested_return(): i32 {
    { return 42; };
    0
}
assert(injected_done() == 42);
assert(scoped_done() == 42);
assert(nested_return() == 42);
