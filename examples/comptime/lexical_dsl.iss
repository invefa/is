use for = form<P!: (patt$ _ as name: ::Kinds::Name #[highlight(keyword)] $in _ as collection {...} as body)> {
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
for<${ n in [20, 22] {
    total += n;
} }>;
assert(total == 42);

// The escaped closing brace belongs to the DSL input.
form BeforeClose<P: (patt$ _ as value $})>: const => const P::value;
assert_const<BeforeClose<${ (20 + 22) $} }> == 42>;
