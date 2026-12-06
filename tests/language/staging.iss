use word: ::Kinds::Type = const { done i32; };
use Scaled = use Inner = i32 in const { done Inner; };
let n: Scaled = 42;
assert(n == 42);

fn runtime() => 42;
use Kept: ::Kinds::Scope = const if (true) {{ runtime() }} else missing;
assert(Kept == 42);
use Open = const if (true) const { done i32; } else missing;
use Closed = const if true { done i32; } else { missing; };
assert_const<const word == Open>;
assert_const<const Open == Closed>;

use Once = @const { type i32 };
use OnceA = Once!;
use OnceB = Once!;
form Fresh<> { done type i32; }
use FreshA = Fresh<>;
use FreshB = Fresh<>;
assert_const<const OnceA == OnceB>;
assert_const<const FreshA != FreshB>;

form ChooseType<B: const> { const if B { i32 } else { missing_member_for_construction } }
use SelectedType = ChooseType<true>;
assert_const<concept { SelectedType <=> i32 }!>;
let mut choose_runtime = false;
form RuntimeChoice<B: let> => if B { 42 } else { 0 };
use Choice = RuntimeChoice<choose_runtime>;
assert(Choice == 0);
choose_runtime = true;
assert(Choice == 42);

const Folded = {
    const a = 20;
    const b = 22;
    done a + b;
};
assert_const<Folded == 42>;

const FromDeferred = {
    use pending: ::Kinds::Expr = 20 + 22;
    done pending;
};
assert_const<FromDeferred == 42>;

use Construction: ::Kinds::Construct = [20 + 22, 3];
const Values = Construction;
use Checked: ::Kinds::Literal = Values;
assert_const<Checked[0] == 42>;

struct Packet { items: i32[2], ready: bool };
const Packed = Packet{Values, true};
const Pair = (Packed, 42);
use CheckedPair: ::Kinds::Literal = Pair;
assert_const<CheckedPair.0.items[0] == CheckedPair.1>;
assert_const<const CheckedPair.0.ready>;

use a_name = 42;
assert_const<(use ata = @a_name in const @:ata == @a_name)>;
use before = @a_name;
use a_name := 12;
assert_const<const @:before != @a_name>;

let mut effects = 0;
fn initial() {
    effects += 1;
    20
}
const Ignored = {
    let hidden = initial();
    done 42;
};
assert_const<Ignored == 42>;
assert(effects == 0);

use Work: ::Kinds::Expr = const {
    let mut x = initial();
    done x = x + 22;
};
assert(effects == 0);
assert(Work == 42);
assert(Work == 42);
assert(effects == 2);

use FirstWrite = const {
    let x:i32;
    done (x = 42);
};
assert(FirstWrite == 42);
(let mut=1) = 2;
(let:i32) = 42;

use Storage = const { let mut x = 20; done x; };
Storage = 42;
assert(Storage == 42);

form MakeRegion<N: const> => let mut: i32 = N;
form RelayRegion<R: let> => R;
let mut existing = 20;
struct RegionOwner {
    use prior = RelayRegion<existing>;
    use fresh = RelayRegion<MakeRegion<22>>;
};
let owner = RegionOwner{};
assert_const<concept { RegionOwner::prior <=> existing }!>;
assert(RegionOwner::prior + owner.fresh == 42);

use { first = 20, second = first + 22, };
use left = 20, right = left + 22;
assert(second == right);
assert((use { a = 20, b = a + 22 } in b) == 42);
assert((use a = 20, b = a + 22 in b) == 42);

let mut initializer_order = 0;
fn observe_initializer(step: i32, value: i32): i32 {
    initializer_order = initializer_order * 10 + step;
    value
}

let from_in = let {
    start = observe_initializer(1, 20),
    ignored = observe_initializer(9, 0),
    end = observe_initializer(2, start + 1),
} in end + end;
assert(from_in == 42 && initializer_order == 12);

use FromConstscope = const {
    let start = observe_initializer(3, 20);
    let ignored = observe_initializer(9, 0);
    let end = observe_initializer(4, start + 1);
    done end + end;
};
assert(initializer_order == 12);
assert(FromConstscope == 42 && initializer_order == 1234);

use ReturnedRegion = const { done let mut: i32 = observe_initializer(5, 20); };
use SameRegion = ReturnedRegion;
assert_const<concept { SameRegion <=> ReturnedRegion }!>;
SameRegion += 22;
assert(ReturnedRegion == 42 && initializer_order == 12345);
let mut space_calls = 0;
fn space_initial() { space_calls += 1; 20 }
const {
    space Discarded { let item = space_initial(); };
};
assert(space_calls == 0);
use Escaped = const {
    space Outer {
        pub space Inner { pub let mut item = space_initial(); };
        pub let extra = 22;
    };
    done Outer;
};
assert(Escaped::Inner::item + Escaped::extra == 42 && space_calls == 1);
use Escaped::Inner;
use Inner;
item += 2;
assert(Escaped::Inner::item == 22 && space_calls == 1);
{
    use let mut=Inner;
    item = 0;
    assert(Inner::item == 22);
};

// Visibility blocks splice declarations into the surrounding binding list.
space Spliced {
    pub {
        use First = 20;
        pub { use Second = First + 22; }
        !pub { use Hidden = Second; }
    }
    pub use Last = Hidden;
}
assert_const<Spliced::Second == 42>;
assert_const<Spliced::Last == 42>;

form! Install<> {
    pub {
        pub static let shared = 20;
        let part = 22;
        pub use answer = shared + part;
    }
}
space Installed {
    Install!<>;
    pub use alias = part;
}
assert(Installed::shared + Installed::alias == 42);
assert(Installed::answer == 42);

form! Fields<> {
    pub pub let first:i32;
    pub let second:i32 = 22;
}
struct Record {
    Fields!<>;
    pub { third:i32 = 1 }
}
let record = Record{first: 19};
assert(record.first + record.second + record.third == 42);

let mut splice_order = 0;
use step1 = splice_order = 4;
use step2 = splice_order = splice_order * 10 + 2;
form! RunSteps<> { pub { @step1; @step2; } }
RunSteps!<>;
assert(splice_order == 42);
