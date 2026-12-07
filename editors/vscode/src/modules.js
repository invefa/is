"use strict";

const path = require("node:path");
const vscode = require("vscode");
const { namesAt, keywords } = require("./completion");

const identifier = /^[\p{XID_Start}_][\p{XID_Continue}]*$/u;
const trailingName = /[_\p{XID_Continue}]+$/u;
const reserved = new Set([...keywords, "mut", "static", "pub", "as", "in", "xor"]);

async function moduleFiles(document, token) {
    const folder = vscode.workspace.getWorkspaceFolder(document.uri);
    if (!folder || document.uri.scheme !== "file") return [];
    const files = await vscode.workspace.findFiles(new vscode.RelativePattern(folder, "**/*.is"),
        "**/{build,.ignore,.work,node_modules,.git}/**", 96, token);
    return files.filter(file => file.fsPath !== document.uri.fsPath)
        .map(file => ({
            file,
            name: path.basename(file.fsPath, ".is"),
            relative: path.relative(path.dirname(document.uri.fsPath), file.fsPath)
                .split(path.sep).join("/"),
        })).sort((a, b) => a.relative.localeCompare(b.relative));
}

async function moduleCompletions(document, position, state, analysis, token) {
    const left = document.lineAt(position.line).text.slice(0, position.character);
    const modulePath = /\bmod\s+("?)([\p{XID_Continue}./-]*)$/u.exec(left);
    const prefix = left.match(trailingName)?.[0] ?? "";
    const before = left.slice(0, left.length - prefix.length);
    if (!modulePath && (prefix.length < 2 || /(?:\.|:|\buse\s+)$/.test(before))) return [];
    const modules = await moduleFiles(document, token);
    if (token.isCancellationRequested) return [];
    if (modulePath) {
        const query = modulePath[2].toLowerCase();
        const right = document.lineAt(position.line).text.slice(position.character);
        return modules.filter(module => module.relative.toLowerCase().includes(query))
            .map(module => {
                const item = new vscode.CompletionItem(module.relative, vscode.CompletionItemKind.File);
                item.range = new vscode.Range(position.translate(0, -modulePath[2].length), position);
                item.insertText = modulePath[1]
                    ? JSON.stringify(module.relative).slice(1, right.startsWith('"') ? -1 : undefined)
                    : JSON.stringify(module.relative);
                return item;
            });
    }

    const wanted = prefix.toLowerCase();
    const open = new Map(vscode.workspace.textDocuments.map(doc => [doc.uri.fsPath, doc]));
    const seen = new Set();
    const existing = namesAt(document, position, state);
    const relevant = [];
    for (const module of modules) {
        if (token.isCancellationRequested) return [];
        try {
            const text = open.get(module.file.fsPath)?.getText() ??
                Buffer.from(await vscode.workspace.fs.readFile(module.file)).toString("utf8");
            if (text.toLowerCase().includes(wanted)) relevant.push(module);
        } catch (error) {
            // A workspace file can disappear between enumeration and lookup.
        }
        if (relevant.length === 24) break;
    }
    if (!relevant.length) return [];
    const probe = relevant.map((module, index) =>
        "use __completion_module" + index + " = mod " + JSON.stringify(module.relative) + ";"
    ).join("\n");
    const parsed = await analysis.probe(document, probe, token);
    const semantics = parsed?.report.semantics;
    if (!semantics || token.isCancellationRequested) return [];
    const imported = new Map(semantics.bindings.map(item => [item.name, item.target]));
    const start = position.translate(0, -prefix.length);
    const result = [];
    relevant.forEach((module, index) => {
        const exports = semantics.entities[imported.get("__completion_module" + index)]?.links ?? [];
        const base = identifier.test(module.name) && !reserved.has(module.name) ? module.name : "module";
        let alias = base;
        for (let suffix = 2; existing.has(alias); suffix++) alias = base + "_" + suffix;
        for (const member of exports) {
            if (result.length >= 64 || !identifier.test(member.name) ||
                !member.name.toLowerCase().startsWith(wanted)) continue;
            const qualified = alias + "::" + member.name;
            if (seen.has(module.relative + "::" + member.name)) continue;
            seen.add(module.relative + "::" + member.name);
            const entity = semantics.entities[member.target];
            const kind = entity?.kind === "fn" || entity?.kind === "form" ?
                vscode.CompletionItemKind.Function : vscode.CompletionItemKind.Reference;
            const item = new vscode.CompletionItem({ label: member.name, description: module.relative }, kind);
            item.sortText = "5" + member.name + module.relative;
            item.detail = entity?.detail ?? qualified;
            item.range = new vscode.Range(start, position);
            const binding = "use " + alias + " = mod " + JSON.stringify(module.relative) + ";\n";
            if (document.offsetAt(start) === 0) {
                item.insertText = binding + qualified;
            } else {
                item.insertText = qualified;
                item.additionalTextEdits = [vscode.TextEdit.insert(new vscode.Position(0, 0), binding)];
            }
            result.push(item);
        }
    });
    return result;
}

module.exports = { moduleCompletions };

