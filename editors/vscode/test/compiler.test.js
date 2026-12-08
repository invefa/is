"use strict";

const test = require("node:test");
const assert = require("node:assert/strict");
const path = require("node:path");
const fs = require("node:fs/promises");
const os = require("node:os");
const { analyze } = require("../src/compiler");
const { AnalysisQueue } = require("../src/analysis_queue");
const { CompilerSession } = require("../src/compiler_session");
const { mergeTokens, translateTokens } = require("../src/coloring");
const { declaredKinds } = require("../src/declared_kinds");
const { signatureInfo, signatureText } = require("../src/signature");
const { documentOffsets, utf8Offsets } = require("../src/positions");

const executable = process.env.ISLANG_TEST_ISC || path.resolve(
    __dirname, "../../../build/gcc", process.platform === "win32" ? "isc.exe" : "isc",
);

function report(source, sourcePath) {
    return analyze(executable, source, new AbortController().signal, sourcePath);
}

test("analysis waits for the running task, prioritizes interaction and discards canceled work", async () => {
    const queue = new AnalysisQueue();
    const starts = [];
    const controller = new AbortController();
    const canceled = new AbortController();
    let release;
    const untilClosed = new Promise(resolve => { release = resolve; });
    const run = (name, interactive, signal = new AbortController().signal, result = name) =>
        queue.run(signal, () => interactive, () => {
            starts.push(name);
            return result;
        });
    const running = run("running", false, controller.signal, untilClosed);
    const background = run("background", false);
    const dropped = run("canceled", true, canceled.signal);
    const interaction = run("interaction", true);
    canceled.abort();
    controller.abort();
    assert.equal(await dropped, null);
    assert.deepEqual(starts, ["running"]);
    release(null);
    assert.deepEqual(await Promise.all([running, background, interaction]), [null, "background", "interaction"]);
    assert.deepEqual(starts, ["running", "interaction", "background"]);
});

test("editing reports omit the entity graph details until inspection", async () => {
    const session = new CompilerSession();
    const sourcePath = path.resolve(__dirname, "../../../tests/language/patterns.iss");
    const source = await fs.readFile(sourcePath, "utf8");
    const signal = new AbortController().signal;
    try {
        const editor = await session.read(executable, source, signal, sourcePath, []);
        assert.ok(editor.editor);
        assert.ok(editor.semantics.entities.includes(null));
        assert.ok(editor.semantics.occurrences.every(item =>
            item.role !== "definition" && item.role !== "expression"));
        const details = await session.read(executable, source, signal, sourcePath, [], editor);
        assert.deepEqual(details, await report(source, sourcePath));
        // Both modes carry the same syntax tree. Measure the entity report
        // that edit mode actually reduces, independent of the tree's size.
        assert.deepEqual(editor.syntax, details.syntax);
        assert.ok(JSON.stringify(editor.semantics).length < JSON.stringify(details.semantics).length / 2);
    } finally {
        await session.dispose();
    }
});

test("a shared module retains correct spans after the entry moves and sees unsaved edits", async () => {
    const session = new CompilerSession();
    const directory = await fs.mkdtemp(path.join(os.tmpdir(), "islang-analysis-session-"));
    const module = path.join(directory, "data.is");
    const firstPath = path.join(directory, "first.iss");
    const secondPath = path.join(directory, "second.iss");
    const source = "use mod data; data::build(42).value";
    const updated = "// A different source origin: 字\n" + source;
    const signal = new AbortController().signal;
    try {
        await fs.writeFile(module, [
            "pub struct Item { pub value: i32 }",
            "use Pattern = patt$ #[highlight(keyword)] $from _ as input: i32;",
            "form Parse<P: Pattern>: i32 => P::input;",
            "pub fn build(value: i32): Item { Item{Parse<${ from value }>} }",
        ].join("\n"));
        const first = await session.read(executable, source, signal, firstPath, []);
        const second = await session.read(executable, updated, signal, secondPath, []);
        assert.deepEqual(first.diagnostics, []);
        assert.deepEqual(second.diagnostics, []);
        assert.ok(first.snapshot < second.snapshot);
        const details = await session.read(executable, updated, signal, secondPath, [], second);
        assert.deepEqual(details, await report(updated, secondPath));

        const overlays = [{ path: module, text: "pub use renamed = 42;" }];
        const replacement = await session.read(executable, updated, signal, secondPath, overlays);
        assert.ok(replacement.diagnostics.some(item => item.message.includes("unknown member 'build'")));
        const probe = await session.read(executable, source, signal, firstPath, [], true);
        assert.deepEqual(probe, await report(source, firstPath));
        const replacementDetails = await session.read(executable, updated, signal, secondPath, overlays, replacement);
        assert.deepEqual(replacementDetails, await analyze(executable, updated, signal, secondPath, overlays));
    } finally {
        await session.dispose();
        await fs.rm(directory, { recursive: true, force: true });
    }
});

test("canceling a worker allows a new snapshot to be checked and inspected", async () => {
    const session = new CompilerSession();
    const signal = new AbortController().signal;
    try {
        const first = await session.read(executable, "let first = 1; first", signal, undefined, []);
        assert.ok(first.editor);
        const controller = new AbortController();
        const discarded = session.read(executable, "let stale = 2; stale", controller.signal, undefined, []);
        controller.abort();
        assert.equal(await discarded, null);
        const source = "let latest = 3; latest";
        const latest = await session.read(executable, source, signal, undefined, []);
        assert.ok(latest.editor);
        const details = await session.read(executable, source, signal, undefined, [], first);
        assert.deepEqual(details, await report(source));
    } finally {
        await session.dispose();
    }
});

test("reports contextual keywords and generated names in a redirected DSL body", async () => {
    const source = [
        "use Apply = form<P!: (patt$ _ as n: ::Kinds::Name #[highlight(keyword)] $from _ as v {...} as b)> {",
        "    @_ { let (P::n)! = P::v; @_ P::b; }",
        "};",
        "let answer = { Apply value from 42 { let local = value; done local; }; 0 };",
        "assert(answer == 42);",
    ].join("\n");
    const { diagnostics, semantics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    const keyword = source.lastIndexOf("from");
    assert.deepEqual(semantics.contextualKeywords, [[keyword, keyword + 4]]);
    const [scope] = semantics.redirectedBindings;
    assert.equal(source.slice(...scope.range), "{ let local = value; done local; }");
    const [binding] = scope.names;
    assert.equal(binding.name, "value");
    assert.equal(semantics.entities[binding.target].valueType, "i32");
    const at = source.lastIndexOf("value");
    const use = semantics.occurrences.find(item =>
        item.role === "reference" && item.range[0] === at && item.target === binding.target);
    assert.ok(use);
    assert.equal(use.declaration.range[0], source.indexOf("value from"));
    const visible = node => [node, ...node.children.flatMap(id => visible(syntax.nodes[id]))];
    assert.ok(visible(syntax.nodes[syntax.root]).some(node => node.kind === "binding" && node.label === "local"));

    const interrupted = await report(source.replace("let local = value", "let local = "));
    assert.ok(interrupted.diagnostics.length);
    assert.deepEqual(interrupted.semantics.contextualKeywords, [[keyword, keyword + 4]]);
});

test("reports lexical constraints and individual delimiters in a form and its argument", async () => {
    const source = [
        "form Pick<P!: (patt$ _ as value $} {...} as body)> {",
        "    @_ { let local = P::value; @_ P::body; }",
        "}",
        "Pick<${ 42 $} { assert(true); } }>;",
    ].join("\n");
    const { diagnostics, semantics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    const form = semantics.entities.find(item => item.kind === "form" && item.detail.includes("P!:"));
    assert.equal(signatureText(signatureInfo(form), "Pick"),
        "form Pick<P!: (patt$ _ as value $} {...} as body)>");
    const tokens = syntax.nodes.filter(node => node.kind === "lexical token");
    assert.deepEqual(tokens.map(node => source.slice(...node.range)), ["$}", "$}"]);
    const scope = syntax.nodes.find(node => node.kind === "scope" &&
        source.slice(...node.range).startsWith("{ assert"));
    assert.deepEqual(scope.operators.map(span => source.slice(...span)), ["{", "}"]);
    assert.ok(semantics.occurrences.some(item => item.role === "expression" &&
        source.slice(...item.range) === "{ assert(true); }"));

    const hints = declaredKinds(syntax, new Map());
    const member = source.indexOf("P::value") + 3;
    const declaration = source.indexOf("as value") + 3;
    assert.deepEqual(hints.get(`${member}:${member + 5}`).entity.declaration,
        [declaration, declaration + 5]);
});

test("reports highlight categories at the selector, quoted token and matched input", async () => {
    const source = [
        "form Route<P: (patt$ #[highlight(keyword)] $on #[highlight(type)] $Reading",
        "    #[highlight(variant)] $ready #[highlight(function)] $notify #[highlight(operator)] $}",
        ")>: const => 42;",
        "assert_const<Route<${ on Reading ready notify $} }> == 42>;",
    ].join("\n");
    const { diagnostics, semantics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    const expected = [
        ["on", "keyword"], ["Reading", "type"], ["ready", "variant"],
        ["notify", "function"], ["}", "operator"],
    ];
    const styled = items => items.map(({ range, category }) => [source.slice(...range), category]);
    assert.deepEqual(styled(semantics.contextualHighlights), expected);
    assert.deepEqual(
        syntax.nodes.filter(node => node.kind === "lexical token" && node.highlight)
            .map(node => [node.label, node.highlight]), expected);
    const categories = syntax.nodes.filter(node => node.kind === "highlight category");
    assert.deepEqual(styled(categories.map(node => ({ range: node.range, category: node.highlight }))),
        expected.map(([, category]) => [category, category]));

    const invalid = await report(source.replace("highlight(variant)", "highlight(unknown)"));
    assert.ok(invalid.diagnostics.some(item => item.message.includes("expected highlight category")));

    const ambiguous = await report([
        "form A<P: (patt$ #[highlight(type)] $item)>: const => 1;",
        "form B<P: (patt$ #[highlight(function)] $item)>: const => 2;",
        "form Apply<F: form>: const => F<${ item }>;",
        "assert_const<Apply<A> == 1 && Apply<B> == 2>;",
    ].join("\n"));
    assert.deepEqual(ambiguous.diagnostics, []);
    assert.deepEqual(ambiguous.semantics.contextualHighlights, []);

    const namedSource = [
        "use Word: token = $on;",
        "use Input: tokens = ${ on };",
        "form Named<P: (patt$ #[highlight(keyword)] $on)>: const => 42;",
        "assert_const<Named<Input> == 42>;",
    ].join("\n");
    const named = await report(namedSource);
    assert.deepEqual(named.diagnostics, []);
    assert.ok(named.semantics.entities.some(item => item.kind === "token"));
    assert.ok(named.semantics.entities.some(item => item.kind === "tokens"));
    const input = namedSource.indexOf(" on ") + 1;
    assert.deepEqual(named.semantics.contextualHighlights,
        [{ range: [input, input + 2], category: "keyword" }]);
});

test("the for example accepts empty integer-indexed arrays and rejects unsupported collections", async () => {
    const source = await fs.readFile(path.resolve(__dirname, "../../../examples/comptime/lexical_dsl.iss"),
        "utf8");
    const empty = await report(source + "\nlet empty: i32[0] = []; for x in empty {};");
    assert.deepEqual(empty.diagnostics, []);
    for (const suffix of [
        "for item in 42 {};",
        "enum Slot { one } let keyed: i32[Slot] = [42]; for item in keyed {};",
    ]) {
        const rejected = await report(source + "\n" + suffix);
        assert.ok(rejected.diagnostics.some(item => item.message === "fragment does not match lexical pattern"));
    }
});

test("tracks a module first imported while elaborating a lexical argument", async () => {
    const directory = await fs.mkdtemp(path.join(os.tmpdir(), "islang-lexical-overlay-"));
    try {
        const sourcePath = path.join(directory, "main.iss");
        const dependency = path.join(directory, "late.is");
        const source = [
            "form Apply<P!: (patt$ $body {...} as code)> { @_ P::code }",
            "let result = { Apply<${ body { use mod late; done late::answer; } }>; 0 };",
            "assert(result == 42);",
        ].join("\n");
        const { diagnostics, dependencies, semantics } = await analyze(
            executable, source, new AbortController().signal, sourcePath,
            [{ path: dependency, text: "pub use answer = 42;" }],
        );
        assert.deepEqual(diagnostics, []);
        assert.deepEqual(dependencies.map(file => path.resolve(file)), [dependency]);
        const at = source.indexOf("::answer") + 2;
        const reference = semantics.occurrences.find(item =>
            item.role === "reference" && item.range[0] === at);
        assert.equal(path.resolve(reference.declaration.file), dependency);
    } finally {
        await fs.rmdir(directory);
    }
});

test("reports named prototype parameters with the types from their function type", async () => {
    const source = [
        "fn Signature(i32, bool, i64): i32;",
        "use Named = Signature(x, y, _);",
        "use Run = Named { if y { x } else { 0 } };",
        "Run(42, true, 0i64)",
    ].join("\n");
    const { diagnostics, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const parameters = semantics.occurrences.filter(item => item.role === "parameter");
    assert.deepEqual(parameters.map(item =>
        [source.slice(...item.range), semantics.entities[item.target].valueType]),
    [["x", "i32"], ["y", "bool"]]);
    for (const item of parameters) {
        assert.ok(semantics.occurrences.some(reference => reference.role === "reference" &&
            reference.declaration?.range[0] === item.range[0] &&
            reference.declaration?.range[1] === item.range[1]));
    }
});

test("UTF-8 compiler spans map to UTF-16 positions across CRLF and surrogate pairs", () => {
    const text = 'let 量 = "😃";\r\n量';
    const offsets = utf8Offsets(text);
    const begin = Buffer.byteLength(text.slice(0, text.lastIndexOf("量")));
    assert.deepEqual(documentOffsets(offsets, [begin, begin + 3]), [text.length - 1, text.length]);
});

test("returns syntax and resolved entities with precise UTF-8 ranges", async () => {
    const text = 'struct S { x:i32 }; let 物 = S{42}; use alias = 物; alias.x';
    const analysis = await report(text);
    assert.deepEqual(analysis.diagnostics, []);
    const { syntax, semantics } = analysis;
    assert.equal(syntax.nodes[syntax.root].kind, "file");
    const bindings = new Map(semantics.bindings.map(binding => [binding.name, binding.target]));
    assert.equal(bindings.get("物"), bindings.get("alias"));
    assert.equal(semantics.entities[bindings.get("S")].kind, "struct");
    assert.equal(semantics.entities[semantics.entryType].detail, "i32");
    const sourceBytes = Buffer.from(text);
    const member = semantics.occurrences.find(item =>
        item.role === "reference" && sourceBytes.subarray(...item.range).toString() === "x");
    assert.equal(semantics.entities[member.target].kind, "field position");
});

test("shows all analyzed instantiations at the same form parameter", async () => {
    const text = "use Keep = form<T: ::Kinds::Type>: ::Kinds::Type => T; use A = Keep<i32>; use B = Keep<str>;";
    const { diagnostics, semantics } = await report(text);
    assert.deepEqual(diagnostics, []);
    const types = semantics.occurrences.filter(item => item.role === "parameter")
        .map(item => semantics.entities[item.target].detail);
    assert.deepEqual(types.sort(), ["i32", "str"]);
});

test("reports parse, elab and definite-initialization errors without running the VM", async () => {
    const cases = [
        ["let n = ;", "parse", true, true],
        ["let n = missing;", "elab", true, true],
        ["let n:i32; n", "project", true, true],
    ];
    for (const [source, stage, syntax, semantics] of cases) {
        const result = await report(source);
        assert.equal(result.diagnostics[0].stage, stage);
        assert.equal(Boolean(result.syntax), syntax);
        assert.equal(Boolean(result.semantics), semantics);
    }
    assert.deepEqual((await report("assert(false);")).diagnostics, []);
});

test("keeps bindings on either side of a failed statement", async () => {
    for (const bad of ["let n = ;", "let n = absent;", "let n = (3;", 'let n = ";',
        "fn bad() { let n = ; }", "fn bad() { let n = absent; }"]) {
        const result = await report("fn first():i32 { 1 }\n" + bad +
            "\nfn last():i32 { first() + 1 }\nlast()");
        assert.equal(result.diagnostics.length, 1, bad);
        assert.deepEqual(result.semantics.bindings.map(binding => binding.name), ["first", "last"], bad);
    }
});

test("locates a missing separator and avoids cascading unknown names", async () => {
    const first = "use SomeSpace = space { use a = 1; }";
    const source = [first, "use p = SomeSpace::a;", "assert(p == 1);", "use q = missing;"].join("\n");
    const { diagnostics, semantics } = await report(source);
    const afterBinding = first.length;
    const member = source.indexOf("::a") + 2;
    const declaration = source.indexOf("a = 1");
    assert.deepEqual(diagnostics.map(diagnostic => diagnostic.message), [
        "expected ';' after use binding",
        "member 'a' is private",
        "unknown name 'missing'",
    ]);
    assert.deepEqual(diagnostics[0].range, [afterBinding, afterBinding]);
    assert.deepEqual(diagnostics[1].range, [member, member + 1]);
    assert.deepEqual(diagnostics[1].notes, [{
        range: [declaration, declaration + 1], message: "mark this binding with 'pub' to export it",
    }]);
    assert.ok(semantics.bindings.some(binding => binding.name === "SomeSpace"));
    assert.deepEqual((await report(first.replace("use a", "pub use a") + "; use p = SomeSpace::a;")).diagnostics, []);
});

test("explains type mismatches at the operand or branch that produced the type", async () => {
    const source = "fn f(n: i32): i32 { n } f(true);";
    const call = (await report(source)).diagnostics[0];
    const arg = source.indexOf("true");
    assert.deepEqual(call.range, [arg, arg + 4]);
    assert.match(call.message, /argument 1: expected i32, found bool/);
    const branch = (await report("if(true) 42 else false")).diagnostics[0];
    assert.deepEqual(branch.range, [17, 22]);
    assert.match(branch.message, /expected i32, found bool/);
    assert.deepEqual(branch.notes, [{ range: [9, 11], message: "the first branch produces i32" }]);
    const tuple = (await report("use T = i32; use Mix = (T, 42);")).diagnostics[0];
    assert.match(tuple.message, /tuple value requires a value here, found type i32/);
    assert.equal(tuple.notes.length, 1);
});

test("keeps and shifts cached tokens outside affected UTF-16 ranges", () => {
    const before = [{ start: 0, end: 3 }, { start: 7, end: 11 }, { start: 13, end: 20 }];
    const translated = translateTokens(before, [
        { rangeOffset: 6, rangeLength: 3, text: "🙂\n" },
        { rangeOffset: 4, rangeLength: 0, text: "\n" },
    ]);
    assert.deepEqual(translated, [{ start: 0, end: 3 }, { start: 14, end: 21 }]);
    assert.deepEqual(mergeTokens([{ start: 13, end: 20 }], translated),
        [{ start: 0, end: 3 }, { start: 13, end: 20 }]);
});

test("clears stale semantic tokens from newly commented lines", () => {
    const source = "let first = 1;\r\nlet later = 2;";
    const both = ["first", "later"].map(name => ({
        start: source.indexOf(name), end: source.indexOf(name) + name.length,
    }));
    const prefix = text => [{ rangeOffset: 0, rangeLength: 0, text }];
    const line = "// ";
    const block = "/*";
    assert.deepEqual(translateTokens(both, prefix(line), source, line + source), [
        { start: both[1].start + line.length, end: both[1].end + line.length },
    ]);
    assert.deepEqual(translateTokens(both, prefix(block), source, block + source), []);
});

test("resolves a library from a buffer and places errors in the dependency file", async () => {
    const dir = await fs.mkdtemp(path.join(os.tmpdir(), "islang-mod-"));
    const lib = path.join(dir, "库.is");
    const entry = path.join(dir, "main.iss");
    const source = "use mod 库; fn entry():i32 { 库::next(41) }\nentry()";
    try {
        await fs.writeFile(lib, "pub fn next(n:i32):i32 { n + 1 }");
        const valid = await report(source, entry);
        assert.deepEqual(valid.diagnostics, []);
        const { semantics } = valid;
        const next = semantics.occurrences.find(item => item.role === "reference" &&
            Buffer.from(source).subarray(...item.range).toString() === "next");
        assert.equal(semantics.entities[next.target].kind, "fn");
        const definition = semantics.entities[next.target].definition;
        assert.equal(path.normalize(definition.file), lib);
        assert.match(definition.text, /^fn next\(n:i32\):i32 \{ n \+ 1 \}$/);
        assert.equal(definition.preview, "fn next(n:i32):i32 { … }");
        assert.deepEqual(definition.position, [0, 4, 0, 32]);
        assert.ok(semantics.occurrences.every(item => item.range[1] <= Buffer.byteLength(source)));

        const prefix = "/*" + "界🙂".repeat(80) + "*/ ";
        await fs.writeFile(lib, "\ufeff// UTF-8 BOM and CRLF\r\n" + prefix +
            "pub fn next(n:i32):i32 { n + 1 }\r// trailing line");
        const indexed = await report(source, entry);
        assert.deepEqual(indexed.diagnostics, []);
        const linked = indexed.semantics.occurrences.find(item => item.declaration?.file &&
            Buffer.from(source).subarray(...item.range).toString() === "next");
        assert.deepEqual(linked.declaration.position, [1, prefix.length + 7, 1, prefix.length + 11]);
        assert.deepEqual(indexed.semantics.entities[linked.target].definition.position,
            [1, prefix.length + 4, 1, prefix.length + 32]);

        await fs.writeFile(lib, 'use text = "🙂"; pub use answer = missing;');
        const broken = await report(source, entry);
        assert.equal(path.normalize(broken.diagnostics[0].file), lib);
        assert.deepEqual(broken.diagnostics[0].position, [0, 34, 0, 41]);
    } finally {
        await fs.rm(dir, { recursive: true, force: true });
    }
});

test("keeps a form definition before application and resolves retained names", async () => {
    const source = "use Keep = form<T: ::Kinds::Type>: ::Kinds::Type => T; use Build = @const { 42 }; use R = (@Build)!;";
    const { diagnostics, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const bindings = new Map(semantics.bindings.map(binding => [binding.name, binding.target]));
    assert.equal(semantics.entities[bindings.get("Keep")].definition.text, "form<T: ::Kinds::Type>: ::Kinds::Type => T");
    assert.equal(semantics.entities[bindings.get("Build")].definition.text, "const { 42 }");
    assert.ok(semantics.occurrences.some(item => item.role === "reference" &&
        item.target === bindings.get("Build")));
});

test("a superseded analysis can be canceled", async () => {
    const cancel = new AbortController();
    const running = analyze(executable, "42", cancel.signal);
    cancel.abort();
    assert.equal(await running, null);
});

test("reports compile-time staging warnings without suppressing projection", async () => {
    const result = await report(
        "fn runtime():i32 { 42 } use Deferred = const { runtime() }; let n:i32; n + Deferred",
    );
    const warning = result.diagnostics.find(item => item.severity === "warning");
    assert.match(warning.message, /expression will execute at runtime/);
    assert.ok(result.diagnostics.some(item => item.stage === "project" && !item.severity));
    assert.deepEqual((await report("fn runtime():i32 { 42 } use Deferred = const { { runtime() } }; Deferred")).diagnostics, []);
});

test("reports declaration sites separately from entity identity and describes construction products", async () => {
    const source = [
        "use First = 42; use Second = First;",
        "struct Packet { value:i64 }",
        "use Make = form<T: ::Kinds::Type>: ::Kinds::Type => struct { value:T };",
        "use Lift = form<>: ::Kinds::Form => form<T: ::Kinds::Type>: ::Kinds::Struct => struct { value:T };",
        "use Alias = Lift; let p = Packet{42};",
        "let n = p.value; Second",
    ].join("\n");
    const { diagnostics, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const entities = new Map(semantics.bindings.map(item => [item.name, semantics.entities[item.target]]));
    for (const [name, order] of [["Make", 1], ["Lift", 2], ["Alias", 2]]) {
        assert.deepEqual(entities.get(name).product, { kind: "struct", order });
    }
    const reference = name => semantics.occurrences.find(item =>
        item.role === "reference" && source.slice(...item.range) === name);
    const second = reference("Second");
    assert.equal(second.target, semantics.bindings.find(item => item.name === "First").target);
    assert.deepEqual(second.declaration.range,
        [source.indexOf("Second"), source.indexOf("Second") + "Second".length]);
    const field = semantics.entities[reference("value").target];
    assert.equal(field.valueType, "i64");
    assert.equal(field.ownerType, "Packet");
});

test("recognizes enum variants in uninstantiated library forms", async () => {
    const sourcePath = path.resolve(__dirname, "../../../lib/slice.is");
    const source = (await fs.readFile(sourcePath, "utf8")).replace(/\r\n/g, "\n");
    const { diagnostics, semantics, syntax } = await report(source, sourcePath);
    assert.deepEqual(diagnostics, []);

    const resolved = new Map(semantics.occurrences.filter(item =>
        !item.instantiated && !["expression", "definition"].includes(item.role))
        .map(item => [item.range.join(":"), semantics.entities[item.target]]));
    const hints = declaredKinds(syntax, resolved, semantics.entities);
    const variants = [...source.matchAll(/::(some|none)\b/g)];
    assert.equal(variants.length, 10);
    for (const match of variants) {
        const start = match.index + 2;
        const hint = hints.get(`${start}:${start + match[1].length}`);
        assert.equal(hint?.entity.kind, "enum variant", `missing hint at offset ${start}`);
        assert.equal(hint.role, "reference");
    }
});

test("only infers declared variant names for a local form's enum product", async () => {
    const source = [
        "form Reading<T: type>: enum => enum { missing, value(T) };",
        "fn read<T>(input: T) {",
        "    use Local = Reading<T>;",
        "    Local::value(input);",
        "    Reading<T>::missing();",
        "    Local::unknown();",
        "}",
    ].join("\n");
    const { diagnostics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    const hints = declaredKinds(syntax, new Map());
    for (const name of ["value", "missing", "unknown"]) {
        const start = source.lastIndexOf(`::${name}`) + 2;
        assert.equal(hints.get(`${start}:${start + name.length}`)?.entity.kind,
            name === "unknown" ? undefined : "enum variant");
    }
});

test("reports exact operator spans, types, and observed compile-time values", async () => {
    const source = [
        "use x = 3; use y = 5;",
        "const folded = (x /* + == */ + 2) == y;",
        "assert(x == y);",
    ].join("\n");
    const { diagnostics, syntax, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const operators = syntax.nodes.filter(node => node.kind === "binary");
    assert.equal(operators.length, 3);
    const observed = operators.map(node => {
        const expression = semantics.occurrences.find(item =>
            item.role === "expression" && item.range.join(":") === node.range.join(":"));
        return [node.operators[0][0], source.slice(...node.operators[0]),
            semantics.entities[expression.target].valueType,
            semantics.entities[expression.target].constant];
    }).sort((a, b) => a[0] - b[0]);
    assert.deepEqual(observed, [
        [source.indexOf("+ 2"), "+", "i32", "5"],
        [source.indexOf("== y"), "==", "bool", "true"],
        [source.lastIndexOf("== y"), "==", "bool", undefined],
    ]);
    const name = semantics.occurrences.find(item =>
        item.role === "reference" && source.slice(...item.range) === "x");
    assert.equal(semantics.bindingSources[name.bindingSource].text, "x = 3");
});

test("keeps each form application observation separate from its source declaration", async () => {
    const source = [
        "form Vector<T: ::Kinds::Type, N: ::Kinds::Literal>: ::Kinds::Type {",
        "    use length = const N + 1;",
        "    done T[length];",
        "}",
        "use Short = Vector<i32, 2>;",
        "use Long = Vector<i32, 7>;",
    ].join("\n");
    const { diagnostics, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const definitions = semantics.occurrences.filter(item =>
        item.role === "binding" && source.slice(...item.range) === "length");
    assert.equal(definitions.length, 2);
    assert.ok(definitions.every(item => item.instantiated));
    assert.deepEqual(definitions.map(item => semantics.entities[item.target].constant).sort(), ["3", "8"]);
    for (const [name, size] of [["Short", 3], ["Long", 8]]) {
        const entity = semantics.entities[semantics.bindings.find(item => item.name === name).target];
        assert.equal(entity.detail, "i32[" + size + "]");
    }
});
test("reports bare category keywords without changing constructor kinds", async () => {
    const source = [
        "use Sample: struct = struct { n: i32 };",
        "form Keep<T: type>: type => T;",
        "concept Valid { Sample => struct };",
        "use N: const = const 6 * 7;",
        "assert_const<Valid!>;",
        "use T = Keep<Sample>;",
    ].join("\n");
    const { diagnostics, syntax, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const kinds = syntax.nodes.filter(node => node.kind === "kind" && node.range[0] < node.range[1]);
    assert.deepEqual(kinds.map(node => [source.slice(...node.selection), node.label]), [
        ["struct", "struct"],
        ["type", "type"],
        ["type", "type"],
        ["struct", "struct"],
        ["const", "literal"],
    ]);
    const entity = name => semantics.entities[semantics.bindings.find(item => item.name === name).target];
    assert.equal(entity("Sample").kind, "struct");
    assert.equal(entity("N").constant, "42");
    assert.equal(entity("Keep").detail, "form<T: type>: type");
});

test("reports inline struct bindings, grouped calls and array initializers", async () => {
    const source = "let s:struct S { a:i32 } = S{42};\n" +
        "fn f(a:i32; b:i32):i32 { a+b }\n" +
        "form Element<A: ::Kinds::Expr>: ::Kinds::Expr => A[0];\n" +
        "let list = [s.a, f(20)(22)]; list[1]";
    const { diagnostics, syntax, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const structure = semantics.bindings.find(item => item.name === "S");
    assert.equal(semantics.entities[structure.target].kind, "struct");
    const calls = syntax.nodes.filter(node => node.kind === "call");
    assert.equal(calls.length, 2);
    assert.ok(calls.every(node => node.children.length === 2 && node.operators.length === 2));
    assert.equal(syntax.nodes[calls[1].children[0]], calls[0]);
    const array = semantics.entities.find(item => item.kind === "array initializer");
    assert.equal(array.valueType, "i32[2]");
    const element = semantics.bindings.find(item => item.name === "Element");
    assert.equal(semantics.entities[element.target].product, undefined);
    assert.equal(semantics.entities[semantics.entryType].detail, "i32");
});
test("analyzes typed numbers and compile-time floating results", async () => {
    const { diagnostics, semantics } = await report("const sum = 1.5f32 + 2.25f32; let n:u64 = 18446744073709551615; sum");
    assert.deepEqual(diagnostics, []);
    const sum = semantics.bindings.find(item => item.name === "sum").target;
    assert.equal(semantics.entities[sum].valueType, "f32");
    assert.equal(semantics.entities[sum].constant, "3.75f32");
    const n = semantics.bindings.find(item => item.name === "n").target;
    assert.equal(semantics.entities[n].valueType, "u64");
});

test("reports composite value types, field owners and slice operators", async () => {
    const source = [
        "use T = (count:i32, ready:bool);",
        "let record:T = (42, true); let n = record.count;",
        "let a = [20,42]; let view:i32[] = a[1..]; let p:i32* = &a[1];",
        "let mut cell = 0; let mut writable = &mut cell; let nested = writable^&mut;",
        "use E = enum { none, value(i32) };",
        "use Bits = union { byte:u8, word:u32 };",
        "let bits = Bits{byte: 1}; let byte = bits.byte;",
        "match E::value(*p) { none => 0, value(as payload) => payload }",
    ].join("\n");
    const { diagnostics, syntax, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const entityFor = (name, role) => semantics.entities[semantics.occurrences.find(item =>
        item.role === role && source.slice(...item.range) === name).target];
    assert.equal(entityFor("count", "reference").ownerType, "T");
    assert.equal(entityFor("count", "reference").valueType, "i32");
    assert.equal(entityFor("byte", "reference").ownerType, "Bits");
    assert.equal(entityFor("payload", "reference").valueType, "i32");
    assert.equal(entityFor("p", "binding").valueType, "i32*");
    assert.equal(entityFor("writable", "binding").valueType, "mut i32*");
    assert.equal(entityFor("nested", "binding").valueType, "mut i32 mut**");
    assert.equal(entityFor("view", "binding").valueType, "i32[]");
    const slice = syntax.nodes.find(item => item.kind === "slice");
    assert.deepEqual(slice.operators.map(span => source.slice(...span)), ["[", "..", "]"]);
});

test("resolves bare and computed exit targets to their label declarations", async () => {
    const source = [
        "form Label<T: patt _>: ::Kinds::Name => @selected;",
        "let literal = @outer { done:outer 42; };",
        'let computed = @(Label<"entry">) { done:Label<"entry"> 42; };',
        'let nested = @(Label<Label<"nested">>) { done:@(Label<Label<"nested">>) 42; };',
    ].join("\n");
    const { diagnostics, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const bare = semantics.occurrences.find(item => item.declaration &&
        item.range[0] === source.indexOf("done:outer") + "done:".length);
    assert.equal(source.slice(...bare.declaration.range), "outer");
    const calculated = semantics.occurrences.find(item => item.declaration &&
        item.range[0] === source.lastIndexOf('Label<"entry">') &&
        source.slice(...item.range) === 'Label<"entry">');
    assert.equal(source.slice(...calculated.declaration.range), '(Label<"entry">)');
    assert.equal(calculated.colorable, false);
    const labelBinding = semantics.occurrences.find(item => item.role === "binding" &&
        source.slice(...item.range) === '(Label<"entry">)');
    assert.equal(labelBinding.colorable, false);
    const formReferences = semantics.occurrences.filter(item => item.role === "reference" &&
        source.slice(...item.range) === "Label" && semantics.entities[item.target].kind === "form");
    assert.equal(formReferences.length, 6);
    assert.ok(formReferences.every(item => item.colorable !== false));
});

test("analyzes initializer subjects, scoped bindings and unary inversion", async () => {
    const source = [
        "struct Point { x:i32, y:i32 };",
        "let mut p = Point{x:20, .y = _.x + 22};",
        "const d = 1 in p.y += d;",
        "let mut row = [20,42];",
        "let rows = [&mut row]; rows[0]^*[1]++;",
        "p.y",
    ].join("\n");
    const { diagnostics, syntax, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const operator = spelling => syntax.nodes.find(node =>
        node.operators?.some(span => source.slice(...span) === spelling));
    assert.equal(operator("in").kind, "scoped binding");
    assert.equal(operator("+=").kind, "assignment");
    assert.equal(operator("^").kind, "dereference");
    assert.equal(operator("++").kind, "update");
    const field = semantics.occurrences.find(item =>
        item.role === "reference" && item.range[0] === source.indexOf("x:20"));
    assert.equal(semantics.entities[field.target].ownerType, "Point");
});

test("distinguishes compile-time values from expressions observed during evaluation", async () => {
    const { diagnostics, semantics } = await report([
        "use expression = 20 + 22;",
        "use scalar = const expression;",
        "use array = const [20,22];",
        "use alias = array;",
        "let region = scalar;",
        "region",
    ].join("\n"));
    assert.deepEqual(diagnostics, []);
    const entities = new Map(semantics.bindings.map(item => [item.name, semantics.entities[item.target]]));
    assert.equal(entities.get("expression").constant, "42");
    assert.equal(entities.get("expression").constexpr, undefined);
    assert.equal(entities.get("scalar").constexpr, true);
    assert.equal(entities.get("array").constexpr, true);
    assert.equal(entities.get("alias"), entities.get("array"));
    assert.equal(entities.get("region").constexpr, undefined);
});

test("shares lowered expression spelling with isprim output", async () => {
    const source = "struct S { field:i32 }; let value = S{20}; fn add(a:i32; b:i32) { a + b }\n" +
        "let from_wrapper = value.field->add; add(value.field; 22)";
    const analysis = await report(source);
    assert.deepEqual(analysis.diagnostics, []);
    const primitives = analysis.semantics.primitives.map(item => item.text);
    assert.ok(primitives.includes("add(value.S::field)"));
    assert.ok(primitives.includes("add(value.S::field)(22i32)"));
});

test("describes the regions owned and referenced by retained expressions", async () => {
    const source = [
        "let mut state = 20;",
        "fn initial(): i32 => 20;",
        "use Store = const { let mut x = initial(); done x = x + 22; };",
        "use Aliased = const { let mut x = initial(); use alias = x; done x = alias + 22; };",
        "use External = const { done state = state + 22; };",
        "use Sum = 20 + 22;",
        "assert(Store == 42); assert(Aliased == 42); assert(External == 42);",
    ].join("\r\n");
    const { diagnostics, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const bindings = new Map(semantics.bindings.map(({ name, target }) =>
        [name, semantics.entities[target]]));
    const store = bindings.get("Store");
    assert.equal(store.valueType, "i32");
    assert.equal(store.constant, undefined);
    const local = store.expressionPreview.local;
    assert.deepEqual(store.expressionPreview, {
        text: "x = x + 22",
        local: { target: local.target, names: ["x"], mutable: true, initial: "initial()" },
        references: [],
    });
    assert.equal(semantics.entities[local.target].kind, "region");
    assert.deepEqual(bindings.get("Aliased").expressionPreview.local.names, ["x", "alias"]);
    assert.deepEqual(bindings.get("External").expressionPreview, {
        text: "state = state + 22",
        references: [{ name: "state", range: [8, 13] }],
    });
    assert.deepEqual(bindings.get("Sum").expressionPreview, {
        text: "20 + 22",
        references: [],
    });
});

test("warns at the legacy payload capture without changing its binding", async () => {
    const source = [
        "enum E { value(i32) }",
        "use n = 0;",
        "let result = match E::value(42) { value(n) => n };",
        "assert(result == 42);",
    ].join("\n");
    const { diagnostics, syntax, semantics } = await report(source);
    assert.equal(diagnostics.length, 1);
    const [warning] = diagnostics;
    assert.equal(warning.severity, "warning");
    assert.equal(source.slice(...warning.range), "n");
    assert.match(warning.message, /write 'as n'/);
    const selector = syntax.nodes.find(node => node.kind === "pattern capture");
    assert.equal(source.slice(...selector.selection), "n");
    const wildcard = syntax.nodes[selector.children[0]];
    assert.equal(wildcard.range[0], wildcard.range[1]);
    const reference = semantics.occurrences.find(item => item.role === "reference" &&
        source.slice(...item.range) === "n" && item.range[0] > warning.range[0]);
    assert.deepEqual(reference.declaration.range, warning.range);
});

test("reports pattern captures and keeps failed destructuring atomic", async () => {
    const source = [
        "use Pair = patt: (as good: i32, as next: i32);",
        "let patt Pair = (20, 22);",
        "use patt: (as partial, 0) = (42, 1);",
        "good + next",
    ].join("\n");
    const { diagnostics, semantics, syntax } = await report(source);
    assert.ok(syntax.nodes.some(node => node.kind === "pattern"));
    const keywords = syntax.nodes.filter(node => ["pattern", "pattern application"].includes(node.kind))
        .flatMap(node => node.operators ?? [])
        .filter(([begin, end]) => source.slice(begin, end) === "patt");
    assert.equal(keywords.length, 3);
    assert.ok(diagnostics.some(item => /destructuring pattern did not match/.test(item.message)));
    const bindings = new Map(semantics.bindings.map(binding => [binding.name, binding.target]));
    assert.equal(semantics.entities[bindings.get("Pair")].kind, "pattern");
    assert.equal(semantics.entities[bindings.get("good")].valueType, "i32");
    assert.equal(semantics.entities[bindings.get("next")].valueType, "i32");
    assert.equal(bindings.has("partial"), false);
});

test("resolves named struct pattern fields and nested array captures", async () => {
    const source = [
        "struct Point { x: i32; use horizontal = x; y: i32; };",
        "let patt [Point { horizontal: as px, ... }, ...] = [Point{42, 0}];",
        "px",
    ].join("\n");
    const { diagnostics, semantics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    const offset = source.indexOf("horizontal:");
    const field = semantics.occurrences.find(item =>
        item.role === "reference" && item.range[0] === offset);
    assert.ok(field);
    assert.equal(semantics.entities[field.target].ownerType, "Point");
    assert.equal(semantics.entities[field.target].valueType, "i32");
    assert.equal(source.slice(...field.declaration.range), "horizontal");
    const capture = semantics.bindings.find(item => item.name === "px");
    assert.equal(semantics.entities[capture.target].valueType, "i32");
  assert.ok(syntax.nodes.some(node => node.kind === "pattern field" &&
    node.selection[0] === offset && syntax.nodes[node.children[0]].kind === "pattern"));
});

test("reports pattern member targets, constraints and missing bindings", async () => {
    const source = [
        "struct Point { x: i32; use horizontal = x; };",
        "use patt struct { use horizontal: let = (let mut: i32) as field; ..? } = Point;",
        "assert_const<!concept { Point => patt struct { use missing = _; ... } }!>;",
    ].join("\n");
    const { diagnostics, semantics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    const offset = source.indexOf("horizontal:");
    const selector = syntax.nodes.find(node => node.kind === "pattern member" && node.selection[0] === offset);
    assert.ok(selector);
    assert.equal(syntax.nodes[selector.children[1]].kind, "kind");
    const resolved = semantics.occurrences.find(item => item.role === "reference" && item.range[0] === offset);
    assert.equal(semantics.entities[resolved.target].valueType, "i32");
    assert.equal(source.slice(...resolved.declaration.range), "horizontal");
    assert.ok(semantics.probes.some(probe => probe.flags & 4 &&
        source.slice(...probe.range) === "missing"));
});

test("reports tuple index selectors and expression-pattern operators", async () => {
    const source = [
        "use Pair = (left: i32, right: i32);",
        "use patt ((as position): i32, right: i32) = Pair;",
        "use Add = patt expr ((as lhs) + (as rhs));",
        "use patt Add = (20 + 22);",
    ].join("\n");
    const { diagnostics, semantics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    const position = syntax.nodes.find(node => node.kind === "pattern index capture");
    assert.equal(source.slice(...position.selection), "position");
    assert.ok(syntax.nodes.some(node => node.kind === "pattern tuple selector" &&
        source.slice(...node.selection) === "right"));
    assert.ok(syntax.nodes.some(node => node.label === "Expression pattern +" &&
        node.operators.some(range => source.slice(...range) === "+")));
    const captured = semantics.bindings.find(item => item.name === "position");
    assert.equal(semantics.entities[captured.target].valueType, "i32");
});

test("reports the inner keyword of a pattern category", async () => {
    const source = "use PatternOnly = patt patt _;\nuse Matcher: PatternOnly = patt true;";
    const { diagnostics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    const category = syntax.nodes.find(node => node.label === "Pattern category");
    assert.deepEqual(category.operators, [[source.lastIndexOf("patt _"), source.lastIndexOf("patt _") + 4]]);
});

test("indexes constructor pattern field references and input captures", async () => {
    const source = [
        "struct Point { x: i32 };",
        "use Init = patt: (Point { _.Point::x = as Input; ... });",
        "use patt Init = Point{x: 42};",
    ].join("\n");
    const { diagnostics, semantics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    const pattern = syntax.nodes.find(node => node.label === "Constructor pattern");
    assert.deepEqual(pattern.operators.map(range => source.slice(...range)), [".", "="]);
    const target = semantics.occurrences.find(item => item.range[0] === source.indexOf("::x") + 2);
    assert.equal(source.slice(...target.declaration.range), "x");
    const input = semantics.bindings.find(item => item.name === "Input");
    assert.equal(semantics.entities[input.target].valueType, "i32");
});

test("indexes both delimiters of sum constructions and sum patterns", async () => {
    const source = "use Reading = |i32, str|;\nuse HasText = patt |str, ..?|;";
    const { diagnostics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    const sum = syntax.nodes.find(node => node.kind === "sum");
    const pattern = syntax.nodes.find(node => node.label === "Sum type pattern");
    assert.deepEqual(sum.operators.map(range => source.slice(...range)), ["|", "|"]);
    assert.deepEqual(pattern.operators.map(range => source.slice(...range)), ["|", "|"]);
});

test("distinguishes array key lists, bitwise lists and captures from named patterns", async () => {
    const source = [
        "enum E { first, second, third };",
        "let values: i32[E] = [|first, second|: 2, _ => 3];",
        "use Flag = |1, 2|;",
        "use N = patt: (as captured, _);",
        "use captured = 0;",
        "use patt N = (20, 22);",
        "captured",
    ].join("\n");
    const { diagnostics, syntax, semantics } = await report(source);
    assert.equal(diagnostics.length, 1);
    assert.match(diagnostics[0].message, /pattern capture replaces binding 'captured'/);
    assert.equal(source.slice(...diagnostics[0].range), "N");
    assert.equal(source.slice(...diagnostics[0].notes[0].range), "captured");
    for (const kind of ["array keys", "bitwise list"]) {
        const node = syntax.nodes.find(item => item.kind === kind);
        assert.deepEqual(node.operators.map(range => source.slice(...range)), ["|", "|"]);
    }
    const pattern = semantics.bindings.find(binding => binding.name === "N");
    assert.equal(semantics.entities[pattern.target].detail, "Captures captured");
});

test("indexes declarations in files with pattern captures and space selection aliases", async () => {
    const source = [
        "use S = space { pub use item = 42; };",
        "use Selected = S::{item as alias};",
        "let patt [as count] = [Selected::alias];",
        "count",
    ].join("\n");
    const { diagnostics, syntax } = await report(source);
    assert.deepEqual(diagnostics, []);
    assert.doesNotThrow(() => declaredKinds(syntax, new Map()));
});

test("reports an invalid digit separator without losing subsequent bindings", async () => {
    const source = "let broken = 1__00;\nuse valid = 1_000;";
    const { diagnostics, semantics } = await report(source);
    const separator = diagnostics.find(item => /numeric separator/.test(item.message));
    const offset = source.indexOf("_");
    assert.deepEqual(separator?.range, [offset, offset + 1]);
    assert.ok(semantics.bindings.some(binding => binding.name === "valid"));
});

test("reports anonymous sum alternatives and the narrowed payload type", async () => {
    const source = [
        "use Choice = i32 | str;",
        "let item: Choice = 42;",
        "match item { i32(as n) => n, str(_) => 0 }",
    ].join("\n");
    const { diagnostics, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const binding = semantics.bindings.find(item => item.name === "Choice");
    const sum = semantics.entities[binding.target];
    assert.equal(sum.kind, "sumtype");
    assert.deepEqual(sum.links.map(item => item.name).sort(), ["alternative i32", "alternative str"]);
    const captured = semantics.occurrences.find(item =>
        item.role === "reference" && source.slice(...item.range) === "n");
    assert.equal(semantics.entities[captured.target].valueType, "i32");
});

test("analyzes transitive modules using unsaved UTF-8 buffers", async () => {
    const root = await fs.mkdtemp(path.join(os.tmpdir(), "islang-overlay-"));
    try {
        const first = path.join(root, "first.is");
        const second = path.join(root, "second.is");
        const entry = path.join(root, "entry.iss");
        await fs.writeFile(first, 'pub use dependency = mod "second";\n');
        await fs.writeFile(second, 'pub use original = 42;\n');
        const source = 'use dependency = mod "first"; assert(dependency::dependency::更新 == 42);';
        const snapshot = { path: second, text: "pub use 更新 = 42;\r\n" };
        const saved = await report(source, entry);
        assert.ok(saved.diagnostics.some(item => item.message.includes("unknown member")));
        const live = await analyze(executable, source, new AbortController().signal, entry, [snapshot]);
        assert.deepEqual(live.diagnostics, []);
        assert.equal(live.dependencies.length, 2);
        assert.equal(await fs.readFile(second, "utf8"), "pub use original = 42;\n");
    } finally {
        await fs.rm(root, { recursive: true, force: true });
    }
});
