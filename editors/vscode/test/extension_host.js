"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs/promises");
const vscode = require("vscode");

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
    console.log("islang extension host: hover, outline, semantic tokens, view and live diagnostics passed.");
    if (process.env.ISLANG_TEST_RESULT) {
        await fs.writeFile(process.env.ISLANG_TEST_RESULT, "passed\n");
    }
}

module.exports = { run };
