"use strict";

const { spawn } = require("node:child_process");
const { once } = require("node:events");
const fs = require("node:fs/promises");
const os = require("node:os");
const path = require("node:path");
const { pathToFileURL } = require("node:url");
const assert = require("node:assert/strict");
const { test } = require("node:test");

const compiler = process.env.ISLANG_COMPILER ??
    path.resolve(__dirname, "../../build/gcc", process.platform === "win32" ? "isc.exe" : "isc");

function connect(child) {
    let buffer = Buffer.alloc(0);
    let id = 0;
    const responses = new Map();
    const received = [];
    const events = new (require("node:events").EventEmitter)();
    child.stdout.on("data", chunk => {
        buffer = Buffer.concat([buffer, chunk]);
        for (;;) {
            const boundary = buffer.indexOf("\r\n\r\n");
            if (boundary < 0) return;
            const header = buffer.toString("ascii", 0, boundary);
            const length = Number(/^Content-Length: (\d+)$/.exec(header)?.[1]);
            assert.ok(length > 0);
            if (buffer.length < boundary + 4 + length) return;
            const message = JSON.parse(buffer.toString("utf8", boundary + 4, boundary + 4 + length));
            buffer = buffer.subarray(boundary + 4 + length);
            if (message.id !== undefined) {
                responses.get(message.id)?.(message);
                responses.delete(message.id);
            } else {
                received.push(message);
                events.emit("message", message);
            }
        }
    });

    function send(message, split = false) {
        const body = Buffer.from(JSON.stringify({ jsonrpc: "2.0", ...message }));
        const header = `Content-Length: ${body.length}\r\n\r\n`;
        if (split) {
            child.stdin.write(header.slice(0, -1));
            child.stdin.write(header.slice(-1));
            child.stdin.write(body.subarray(0, 5));
            child.stdin.write(body.subarray(5));
        } else {
            child.stdin.write(Buffer.concat([Buffer.from(header), body]));
        }
    }

    return {
        send,
        received,
        request(method, params, split = false) {
            const message = { id: ++id, method, params };
            return new Promise(resolve => {
                responses.set(message.id, resolve);
                send(message, split);
            });
        },
        async notification(predicate) {
            const existing = received.find(predicate);
            if (existing) return existing;
            for (;;) {
                const [message] = await once(events, "message");
                if (predicate(message)) return message;
            }
        },
    };
}

test("standalone LSP handles compiler reports, UTF-16 edits and unsaved modules", { timeout: 15000 }, async t => {
    const directory = await fs.mkdtemp(path.join(os.tmpdir(), "islang-lsp-"));
    const entry = path.join(directory, "entry.iss");
    const dependency = path.join(directory, "dep.is");
    const uri = pathToFileURL(entry).href;
    const depUri = pathToFileURL(dependency).href;
    const dependencyCode = 'pub struct Offset { pub n:i32 }\n' +
        'pub fn combine(patt: _ as a: Offset + _ as b: Offset): i32 { defer {}; a.n + b.n }\n' +
        'pub fn defaulted(n: i32 = 42) => n;\n';
    await fs.writeFile(dependency, "pub use value = 20;\n" + dependencyCode);
    const child = spawn(process.execPath, [path.join(__dirname, "server.js"), "--compiler", compiler],
        { windowsHide: true, stdio: ["pipe", "pipe", "inherit"] });
    const closed = once(child, "close");
    t.after(async () => {
        child.kill();
        await closed;
        await fs.unlink(dependency);
        await fs.rmdir(directory);
    });
    const lsp = connect(child);
    const init = await lsp.request("initialize", { capabilities: {} }, true);
    assert.equal(init.result.capabilities.textDocumentSync.change, 2);
    assert.equal(init.result.capabilities.positionEncoding, "utf-16");
    lsp.send({ method: "initialized", params: {} });

    const text = 'use dep = mod "dep";\r\nlet 名 = "🙂"; assert(dep::value == 42);\r\n' +
        'use pick => fn(x: i32 = 42) => x;\r\nuse pick => fn(x: bool) => x;\r\nassert(pick() == 42);\r\n' +
        'struct Point { x:i32 }\r\n' +
        'use patt: (as: Point) + (as: Point) => form<> => fn(a: Point, b: Point) => Point{a.x + b.x};\r\n' +
        'let sum = Point{20} + Point{22};\r\n' +
        'use dep::*; assert(Offset{20} + Offset{22} == defaulted());\r\n' +
        'fn step<T?: type>(value: T) => value;\r\n' +
        'assert(step(42) == step<i32>(42));\r\n' +
        'form keep<x: i32> => x; assert(keep<42> == 42);\r\n' +
        '{ use patt: (as: i32) < (as: i32) => fn(a: i32, b: i32) => a > b;\r\n' +
        '  assert((const { if 1 < (2 + 0) { 42 } else { missing } }) == 42); };\r\n' +
        'use patt: (as: Point) * (as: Point) => fn point_mul(a: Point, b: Point) => Point{a.x * b.x};\r\n' +
        'use patt: (as: Point)((as: i32)) => fn apply_point(p: Point, n: i32) => p.x + n;\r\n' +
        'use patt: (as: Point)[(as: i32)] => fn read_point(p: Point, i: i32) => p.x + i;\r\n' +
        '{ defer assert(true); let p = Point{6} * Point{7}; assert(p(0) == p[0]); };\r\n';
    lsp.send({ method: "textDocument/didOpen", params: {
        textDocument: { uri, version: 1, languageId: "islang", text },
    } });
    const initial = await lsp.notification(message => message.method === "textDocument/publishDiagnostics" &&
        message.params.uri === uri && message.params.version === 1);
    assert.deepEqual(initial.params.diagnostics, []);
    const requestAt = (method, character) =>
        lsp.request(`textDocument/${method}`, { textDocument: { uri }, position: { line: 1, character } });
    const reference = text.split("\r\n")[1].indexOf("value");
    const hover = await requestAt("hover", reference + 1);
    assert.match(hover.result.contents.value, /value.*literal/s);
    assert.match(hover.result.contents.value, /20/);
    assert.equal(hover.result.range.start.character, reference);
    const selected = await lsp.request("textDocument/hover", { textDocument: { uri },
        position: { line: 4, character: 8 } });
    assert.match(selected.result.contents.value, /Selected: fn pick\(x: i32 = 42\): i32/);
    assert.match(selected.result.contents.value, /Candidate: fn pick\(x: bool\): bool/);
    const plus = text.split("\r\n")[7].indexOf("+");
    const operator = await lsp.request("textDocument/hover", { textDocument: { uri },
        position: { line: 7, character: plus } });
    assert.match(operator.result.contents.value, /Selected: form/);
    assert.match(operator.result.contents.value, /Instantiated: fn\(a: Point, b: Point\): Point/);
    assert.deepEqual(operator.result.range, { start: { line: 7, character: plus },
        end: { line: 7, character: plus + 1 } });
    const definition = await requestAt("definition", reference + 1);
    assert.equal(definition.result[0].uri, depUri);
    assert.deepEqual(definition.result[0].range.start, { line: 0, character: 8 });
    const tokens = await requestAt("semanticTokens/full", 0);
    assert.ok(tokens.result.data.length > 0);
    assert.equal(tokens.result.data.length % 5, 0);
    const legend = init.result.capabilities.semanticTokensProvider.legend.tokenTypes;
    let tokenLine = 0, tokenColumn = 0;
    const colored = new Map();
    for (let i = 0; i < tokens.result.data.length; i += 5) {
        const [deltaLine, deltaColumn, , type] = tokens.result.data.slice(i, i + 5);
        tokenLine += deltaLine;
        tokenColumn = deltaLine ? deltaColumn : tokenColumn + deltaColumn;
        colored.set(`${tokenLine}:${tokenColumn}`, legend[type]);
    }
    assert.equal(colored.get(`7:${plus}`), "function");
    assert.equal(colored.get(`6:${text.split("\r\n")[6].lastIndexOf("+")}`), "operator");
    assert.equal(colored.get("10:7"), "function");
    assert.equal(colored.get("10:19"), "function");
    assert.equal(colored.get(`11:${text.split("\r\n")[11].lastIndexOf("keep")}`), "macro");
    const sourceLines = text.split("\r\n");
    const addedLine = sourceLines.findIndex(line => line.includes("defer assert"));
    for (const [token, name, prototype] of [
        ["*", "point_mul", "a: Point, b: Point"],
        ["p(", "apply_point", "p: Point, n: i32"],
        ["p[", "read_point", "p: Point, i: i32"],
    ]) {
        const character = sourceLines[addedLine].indexOf(token) + token.length - 1;
        const selected = await lsp.request("textDocument/hover", { textDocument: { uri },
            position: { line: addedLine, character } });
        assert.ok(selected.result.contents.value.includes(`Selected: fn ${name}(${prototype})`));
        assert.equal(selected.result.range.end.character, character + 1);
        assert.equal(colored.get(`${addedLine}:${character}`), "function");
    }
    assert.equal(colored.get(`${addedLine}:${sourceLines[addedLine].indexOf("defer")}`), "keyword");
    const completions = await requestAt("completion", reference + 2);
    assert.ok(completions.result.some(item => item.label === "value"));
    const symbols = await requestAt("documentSymbol", 0);
    assert.ok(symbols.result.some(item => item.name === "名"));

    lsp.send({ method: "textDocument/didOpen", params: {
        textDocument: { uri: depUri, version: 1, languageId: "islang", text: "pub use value = 42;\n" + dependencyCode },
    } });
    const published = lsp.received.length;
    await onceUntil(() => lsp.received.slice(published).some(message =>
        message.method === "textDocument/publishDiagnostics" && message.params.uri === uri));
    const updated = await requestAt("hover", reference + 1);
    assert.match(updated.result.contents.value, /42/);

    for (let version = 2; version <= 30; ++version) {
        // Move the second line's identifier to an unresolved name. The emoji is
        // two UTF-16 code units and four UTF-8 bytes at the edited source range.
        lsp.send({ method: "textDocument/didChange", params: {
            textDocument: { uri, version }, contentChanges: [{
                range: { start: { line: 1, character: reference }, end: { line: 1, character: reference + 5 } },
                text: "error",
            }],
        } });
    }
    const latest = await lsp.notification(message => message.method === "textDocument/publishDiagnostics" &&
        message.params.uri === uri && message.params.version === 30);
    assert.ok(latest.params.diagnostics.some(item => item.range.start.character === reference));
    assert.equal(lsp.received.filter(message => message.params.uri === uri && message.params.version > 1).length, 1);
    const shutdown = await lsp.request("shutdown", null);
    assert.equal(shutdown.result, null);
    lsp.send({ method: "exit" });
    assert.deepEqual(await closed, [0, null]);
});

async function onceUntil(condition) {
    for (let i = 0; i < 200; ++i) {
        if (condition()) return;
        await new Promise(resolve => setTimeout(resolve, 15));
    }
    assert.fail("Timed out waiting for refreshed diagnostics");
}
