"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs/promises");
const os = require("node:os");
const path = require("node:path");
const vscode = require("vscode");
const { legend } = require("../src/providers");

async function waitFor(operation, timeout = 8000) {
    const deadline = Date.now() + timeout;
    do {
        const result = await operation();
        if (result) {
            return result;
        }
        await new Promise(resolve => setTimeout(resolve, 40));
    } while (Date.now() < deadline);
    throw new Error("Timed out waiting for the VS Code feature.");
}

async function checkModules() {
    const dir = await fs.mkdtemp(path.join(os.tmpdir(), "islang-vscode-mod-"));
    const library = path.join(dir, "math.is");
    const entry = path.join(dir, "main.is");
    try {
        await fs.writeFile(library, "pub fn step(n:i32):i32 { n + 1 }");
        await fs.writeFile(entry, "mod math;\nmath::step(41)");
        const document = await vscode.workspace.openTextDocument(vscode.Uri.file(entry));
        await vscode.window.showTextDocument(document);
        const hovers = await vscode.commands.executeCommand(
            "vscode.executeHoverProvider", document.uri, new vscode.Position(1, 7),
        );
        const signatures = hovers.flatMap(hover => hover.contents)
            .map(item => (typeof item === "string" ? item : item.value).replaceAll("\\", ""));
        assert.ok(signatures.some(text => text.includes("fn(i32)")), JSON.stringify(signatures));
        assert.ok(signatures.some(text => text.includes("fn step(n:i32):i32 { n + 1 }")));

        const libDoc = await vscode.workspace.openTextDocument(vscode.Uri.file(library));
        const editor = await vscode.window.showTextDocument(libDoc);
        assert.ok(await editor.edit(edit => edit.replace(
            new vscode.Range(0, 0, 0, libDoc.getText().length), "assert(false);",
        )));
        assert.ok(await libDoc.save());
        await waitFor(() => vscode.languages.getDiagnostics(libDoc.uri).some(
            item => item.message.includes("expected a declaration or import in a module")));
        assert.ok(!vscode.languages.getDiagnostics(document.uri).some(item => item.code === "module"));

        assert.ok(await editor.edit(edit => edit.replace(
            new vscode.Range(0, 0, 0, libDoc.getText().length), "pub fn step(n:i32):i32 { n + 1 }",
        )));
        assert.ok(await libDoc.save());
        await waitFor(() => !vscode.languages.getDiagnostics(libDoc.uri).length &&
            !vscode.languages.getDiagnostics(document.uri).length);
    } finally {
        await fs.rm(dir, { recursive: true, force: true });
    }
}

async function tokensByName(document) {
    const tokens = await vscode.commands.executeCommand(
        "vscode.provideDocumentSemanticTokens", document.uri,
    );
    const result = [];
    let line = 0;
    let column = 0;
    for (let i = 0; i < tokens.data.length; i += 5) {
        const [lines, columns, length, type] = tokens.data.slice(i, i + 4);
        line += lines;
        column = lines ? columns : column + columns;
        const name = document.getText(new vscode.Range(line, column, line, column + length));
        result.push([name, legend.tokenTypes[type]]);
    }
    return result;
}

async function checkExamples() {
    const repo = path.resolve(__dirname, "../../..");
    const open = file => vscode.workspace.openTextDocument(vscode.Uri.file(path.join(repo, file)));
    const batch = await open("examples/library/batch_plan.is");
    const batchTokens = await tokensByName(batch);
    assert.ok(batchTokens.some(([name, type]) => name === "Math" && type === "namespace"));
    assert.ok(batchTokens.some(([name, type]) => name === "gcd" && type === "function"));
    assert.deepEqual(vscode.languages.getDiagnostics(batch.uri), []);

    const types = await open("lib/types.is");
    const formTokens = await tokensByName(types);
    for (const [name, type, count] of [
        ["Pair", "macro", 1], ["A", "typeParameter", 2], ["B", "typeParameter", 2],
        ["first", "property", 1], ["second", "property", 1], ["T", "typeParameter", 2],
        ["N", "parameter", 2], ["literal", "keyword", 1],
    ]) {
        assert.equal(formTokens.filter(token => token[0] === name && token[1] === type).length,
            count, JSON.stringify(formTokens));
    }

    const retained = await open("examples/constscope.is");
    const retainedTokens = await tokensByName(retained);
    assert.equal(retainedTokens.filter(([name, type]) => name === "Build" && type === "namespace").length, 2);

    const alias = await vscode.workspace.openTextDocument({
        language: "islang", content: "fn Step(n:i32):i32 { n } use alias = Step; alias(42)",
    });
    const aliasTokens = await tokensByName(alias);
    assert.equal(aliasTokens.filter(([name, type]) => name === "alias" && type === "function").length, 2);
    assert.equal(aliasTokens.filter(([name, type]) => name === "n" && type === "parameter").length, 2);
}

async function run() {
    const extension = vscode.extensions.getExtension("invefa.islang");
    assert.ok(extension);
    await extension.activate();

    const source = 'struct S { value:i32 };\r\nlet 物 = S{42};\r\nlet text = "😀"; 物.value';
    const document = await vscode.workspace.openTextDocument({ language: "islang", content: source });
    const editor = await vscode.window.showTextDocument(document);
    const position = document.positionAt(document.getText().lastIndexOf("value") + 1);
    const hovers = await vscode.commands.executeCommand(
        "vscode.executeHoverProvider", document.uri, position,
    );
    const hoverText = hovers.flatMap(hover => hover.contents).map(item =>
        typeof item === "string" ? item : item.value);
    assert.ok(hoverText.some(text =>
        text.replaceAll("&nbsp;", " ").includes("field position") && text.includes("i32")),
        JSON.stringify(hoverText));

    const symbols = await vscode.commands.executeCommand(
        "vscode.executeDocumentSymbolProvider", document.uri,
    );
    const structure = symbols.find(symbol => symbol.name === "S");
    assert.ok(structure.children.some(symbol => symbol.name === "value"));
    assert.ok(symbols.some(symbol => symbol.name === "物"));

    const tokens = await vscode.commands.executeCommand(
        "vscode.provideDocumentSemanticTokens", document.uri,
    );
    assert.ok(tokens?.data.length >= 5);
    await vscode.commands.executeCommand("islang.showAnalysis");

    // Lexer recovery can only keep the prefix of an unterminated block comment.
    // Cached tokens keep the unedited declarations visible while typing.
    assert.ok(await editor.edit(edit => edit.insert(new vscode.Position(1, 0), "/*\r\n")));
    await waitFor(() => vscode.languages.getDiagnostics(document.uri)
        .some(item => item.message.includes("unterminated block comment")));
    const duringError = await vscode.commands.executeCommand(
        "vscode.provideDocumentSemanticTokens", document.uri,
    );
    assert.equal(duringError.data.length, tokens.data.length);
    assert.ok(await editor.edit(edit => edit.delete(new vscode.Range(1, 0, 2, 0))));
    await waitFor(() => !vscode.languages.getDiagnostics(document.uri).length);

    const sourceRange = new vscode.Range(0, 0, document.lineCount - 1,
        document.lineAt(document.lineCount - 1).text.length);
    const invalid = 'let text = "😀";\r\nlet n:i32; n';
    assert.ok(await editor.edit(edit => edit.replace(sourceRange, invalid)));
    const problems = await waitFor(() => {
        const diagnostics = vscode.languages.getDiagnostics(document.uri);
        return diagnostics.length && diagnostics;
    });
    assert.equal(problems[0].source, "isc");
    assert.equal(problems[0].code, "project");
    assert.equal(document.getText(problems[0].range), "n");

    assert.ok(await editor.edit(edit => edit.replace(
        new vscode.Range(1, 0, 1, document.lineAt(1).text.length), "42",
    )));
    await waitFor(() => !vscode.languages.getDiagnostics(document.uri).length);

    // Successful semantic tokens must describe the new snapshot after a failed edit.
    assert.ok((await vscode.commands.executeCommand(
        "vscode.provideDocumentSemanticTokens", document.uri,
    )).data.length >= 5);
    await checkModules();
    await checkExamples();
    console.log("islang extension host: hover, outline, semantic tokens, view and live diagnostics passed.");
    if (process.env.ISLANG_TEST_RESULT) {
        await fs.writeFile(process.env.ISLANG_TEST_RESULT, "passed\n");
    }
}

module.exports = { run };
