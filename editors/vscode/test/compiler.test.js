"use strict";

const test = require("node:test");
const assert = require("node:assert/strict");
const path = require("node:path");
const { analyze } = require("../src/compiler");
const { documentOffsets, utf8Offsets } = require("../src/positions");

const executable = process.env.ISLANG_TEST_ISC || path.resolve(
    __dirname, "../../../build/gcc", process.platform === "win32" ? "isc.exe" : "isc",
);

function report(source) {
    return analyze(executable, source, new AbortController().signal);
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
        ["let n = ;", "parse", false, false],
        ["let n = missing;", "elab", true, false],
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

test("a superseded analysis can be canceled", async () => {
    const cancel = new AbortController();
    const running = analyze(executable, "42", cancel.signal);
    cancel.abort();
    assert.equal(await running, null);
});
