"use strict";

const vscode = require("vscode");
const tokens = require("./semantic_tokens");
const inspection = require("./inspection");
const { range } = inspection;
const { tokenType, tokenTypes, tokenModifiers } = tokens;
const legend = new vscode.SemanticTokensLegend(tokenTypes, tokenModifiers);

function symbolKind(type) {
    switch (type) {
        case "type":
        case "islangConcept":
        case "typeParameter": return vscode.SymbolKind.TypeParameter;
        case "struct": return vscode.SymbolKind.Struct;
        case "enum": return vscode.SymbolKind.Enum;
        case "enumMember": return vscode.SymbolKind.EnumMember;
        case "islangPattern": return vscode.SymbolKind.Constant;
        case "function":
        case "macro": return vscode.SymbolKind.Function;
        case "namespace": return vscode.SymbolKind.Namespace;
        case "islangConstscope": return vscode.SymbolKind.Object;
        case "property": return vscode.SymbolKind.Field;
        default: return vscode.SymbolKind.Variable;
    }
}

function collectTokens(document, state) {
    return tokens.collectTokens(document.getText(), state,
        (start, end) => document.positionAt(start).line === document.positionAt(end).line);
}

function semanticTokens(document, tokens) {
    const builder = new vscode.SemanticTokensBuilder(legend);
    for (const { start, end, type, modifiers } of tokens) {
        const location = new vscode.Range(document.positionAt(start), document.positionAt(end));
        if (location.isSingleLine && !location.isEmpty) {
            builder.push(location, type, modifiers);
        }
    }
    return builder.build();
}

function symbols(document, state) {
    const syntax = state.report.syntax;
    if (!syntax) {
        return [];
    }
    const semantics = state.report.semantics;
    const bindings = new Map();
    for (const occurrence of semantics?.occurrences ?? []) {
        if (["binding", "parameter", "member"].includes(occurrence.role)) {
            bindings.set(occurrence.range.join(":"), occurrence);
        }
    }

    const declarations = new Set(["binding", "export", "module", "parameter", "variant", "component"]);
    const result = [];
    const frames = [{ ids: syntax.nodes[syntax.root].children, index: 0, destination: result }];
    while (frames.length) {
        const frame = frames.at(-1);
        if (frame.index === frame.ids.length) {
            frames.pop();
            continue;
        }

        const node = syntax.nodes[frame.ids[frame.index++]];
        let destination = frame.destination;
        if (node.selection && declarations.has(node.kind)) {
            const occurrence = bindings.get(node.selection.join(":"));
            const entity = occurrence && semantics.entities[occurrence.target];
            const declarationKind = syntax.nodes[node.children[0]]?.kind;
            const fallback = {
                fn: "function", form: "function", space: "namespace", struct: "struct",
                enum: "enum", variant: "enumMember", component: "property", module: "namespace",
            };
            const type = entity ? tokenType(entity, occurrence.role) :
                fallback[node.kind] ?? fallback[declarationKind];
            const symbol = new vscode.DocumentSymbol(
                node.label, entity?.detail ?? declarationKind ?? "",
                symbolKind(type), range(document, state, node.range),
                range(document, state, node.selection),
            );
            destination.push(symbol);
            destination = symbol.children;
        }
        if (node.children.length) {
            frames.push({ ids: node.children, index: 0, destination });
        }
    }
    return result;
}

module.exports = { legend, symbols, collectTokens, semanticTokens, tokenType, ...inspection };
