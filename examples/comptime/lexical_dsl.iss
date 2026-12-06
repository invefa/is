use ::Kinds::Name;

concept Collection<C: patt _> {
    C => patt (let | : _),
    (type C) => patt (_[(_ as: usize)] | _[]),
}

use ForSyntax = patt$
    _ as name: Name
    #[highlight(keyword)] $in
    _ as collection: Collection
    {...} as body;

use for = form<P!: ForSyntax> {
    @_ {
        let items = P::collection;
        let mut index: usize = 0;
        while index < items.len @_ {
            let (P::name)! = items[index];
            index += 1usize;
            @_ P::body;
        };
    }
};

let mut total = 0;
for n in [20, 22] {
    total += n;
};
assert(total == 42);

// The braced lexical argument contains both the collection and the loop body.
total = 0;
let readings = [20, 22];
for<${ n in readings[..] {
    total += n;
} }>;
assert(total == 42);

// The escaped closing brace belongs to the DSL input.
form BeforeClose<P: (patt$ _ as value $})>: const => const P::value;
use CloseInput: tokens = ${ (20 + 22) $} };
assert_const<BeforeClose<CloseInput> == 42>;

use AtEnd: token = $end;
use End = patt$ AtEnd;
use MatchEnd = patt End = $end;
assert_const<concept { MatchEnd => space }!>;

// Each annotation gives the quoted token a theme category in the DSL call.
form Route<P: (patt$ #[highlight(keyword)] $on #[highlight(type)] $Reading
    #[highlight(variant)] $ready #[highlight(operator)] $-> #[highlight(function)] $notify
)>: const => 42;
assert_const<Route<${ on Reading ready -> notify }> == 42>;
