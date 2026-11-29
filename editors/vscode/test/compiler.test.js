"use strict";

const test = require("node:test");
const assert = require("node:assert/strict");
const path = require("node:path");
const fs = require("node:fs/promises");
const os = require("node:os");
const { analyze } = require("../src/compiler");
const { mergeTokens, translateTokens } = require("../src/coloring");
const { documentOffsets, utf8Offsets } = require("../src/positions");

const executable = process.env.ISLANG_TEST_ISC || path.resolve(
    __dirname, "../../../build/gcc", process.platform === "win32" ? "isc.exe" : "isc",
);

function report(source, sourcePath) {
    return analyze(executable, source, new AbortController().signal, sourcePath);
}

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
    const text = "use Keep = form<T:type>:type => T; use A = Keep<i32>; use B = Keep<str>;";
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

test("resolves a library from a buffer and places errors in the dependency file", async () => {
    const dir = await fs.mkdtemp(path.join(os.tmpdir(), "islang-mod-"));
    const lib = path.join(dir, "库.is");
    const entry = path.join(dir, "main.is");
    const source = "mod 库; fn entry():i32 { 库::next(41) }\nentry()";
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
        assert.deepEqual(definition.position, [0, 4, 0, 32]);
        assert.ok(semantics.occurrences.every(item => item.range[1] <= Buffer.byteLength(source)));

        await fs.writeFile(lib, 'use text = "🙂"; pub use answer = missing;');
        const broken = await report(source, entry);
        assert.equal(path.normalize(broken.diagnostics[0].file), lib);
        assert.deepEqual(broken.diagnostics[0].position, [0, 34, 0, 41]);
    } finally {
        await fs.rm(dir, { recursive: true, force: true });
    }
});

test("keeps a form definition before application and resolves retained names", async () => {
    const source = "use Keep = form<T:type>:type => T; use Build = @const { 42 }; use R = (@Build)!;";
    const { diagnostics, semantics } = await report(source);
    assert.deepEqual(diagnostics, []);
    const bindings = new Map(semantics.bindings.map(binding => [binding.name, binding.target]));
    assert.equal(semantics.entities[bindings.get("Keep")].definition.text, "form<T:type>:type => T");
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
