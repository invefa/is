"use strict";

const vscode = require("vscode");
const { documentOffsets } = require("./positions");
const { declaredKinds } = require("./declared_kinds");

const tokenTypes = [
    "type", "struct", "enum", "enumMember", "function", "namespace", "property",
    "variable", "parameter", "typeParameter", "macro", "keyword",
];
const tokenModifiers = ["declaration", "readonly"];
const legend = new vscode.SemanticTokensLegend(tokenTypes, tokenModifiers);

function range(document, state, span) {
    const [start, end] = documentOffsets(state.offsets, span);
    return new vscode.Range(document.positionAt(start), document.positionAt(end));
}

function tokenType(entity, role) {
    if (entity.parameter) {
        return entity.parameter;
    }
    if (role === "parameter") {
        return "parameter";
    }
    switch (entity.kind) {
        case "basetype":
        case "type":
        case "array":
        case "tuple":
        case "union":
        case "fntype":
        case "fnproto":
        case "unit": return "type";
        case "struct": return "struct";
        case "enum": return "enum";
        case "enum variant": return "enumMember";
        case "fn": return "function";
        case "form": return "macro";
        case "kind": return "keyword";
        case "space":
        case "constscope": return "namespace";
        case "field position": return "property";
        case "region": return /^(static|inherited) /.test(entity.detail) ? "property" : "variable";
        default: return "variable";
    }
}

function symbolKind(type) {
    switch (type) {
        case "type":
        case "typeParameter": return vscode.SymbolKind.TypeParameter;
        case "struct": return vscode.SymbolKind.Struct;
        case "enum": return vscode.SymbolKind.Enum;
        case "enumMember": return vscode.SymbolKind.EnumMember;
        case "function":
        case "macro": return vscode.SymbolKind.Function;
        case "namespace": return vscode.SymbolKind.Namespace;
        case "property": return vscode.SymbolKind.Field;
        default: return vscode.SymbolKind.Variable;
    }
}

function hover(document, position, state) {
    const cursor = document.offsetAt(position);
    let best;
    const matching = [];
    const semantics = state.report.semantics;
    for (const occurrence of semantics?.occurrences ?? []) {
        const [begin, end] = documentOffsets(state.offsets, occurrence.range);
        if (begin > cursor) {
            break;
        }
        if (cursor >= end) {
            continue;
        }
        const length = end - begin;
        const priority = isName(occurrence) ? 0 : 1;
        if (!best || length < best.length || (length === best.length && priority < best.priority)) {
            best = { length, priority, span: occurrence.range };
            matching.length = 0;
        }
        if (length === best.length && priority === best.priority) {
            matching.push(occurrence.target);
        }
    }
    if (!best || best.priority !== 0) {
        for (const hint of state.declared.values()) {
            const [start, end] = documentOffsets(state.offsets, hint.range);
            if (start <= cursor && cursor < end && hint.entity.parameter) {
                return new vscode.Hover("Declared form kind: `" + hint.entity.kind + "`",
                    range(document, state, hint.range));
            }
        }
    }
    if (!best) {
        return undefined;
    }

    const ids = [...new Set(matching)];
    const contents = ids.slice(0, 6).map(id => {
        const entity = semantics.entities[id];
        const result = new vscode.MarkdownString();
        result.appendText(entity.kind + " #" + id + (entity.detail ? " · " + entity.detail : ""));
        appendDefinition(result, entity.definition);
        return result;
    });
    if (ids.length > contents.length) {
        const more = new vscode.MarkdownString();
        more.appendText((ids.length - contents.length) + " more entities at this source position.");
        contents.push(more);
    }
    return new vscode.Hover(contents, range(document, state, best.span));
}

function appendDefinition(markdown, definition) {
    if (definition?.text) {
        markdown.appendCodeblock(definition.text + (definition.truncated ? "\n…" : ""), "islang");
    }
}

function isName(occurrence) {
    return occurrence.role !== "expression" && occurrence.role !== "definition";
}

function collectTokens(document, state) {
    const { semantics, syntax } = state.report;
    const names = new Map();
    const resolved = new Map();
    const parameters = new Set();
    for (const entity of semantics?.entities ?? []) {
        if (entity.kind === "fn") {
            for (const link of entity.links.filter(link => link.name.startsWith("parameter "))) {
                parameters.add(link.target);
            }
        }
    }
    for (const item of semantics?.occurrences ?? []) {
        if (!isName(item)) {
            continue;
        }
        const key = item.range.join(":");
        let entity = semantics.entities[item.target];
        if (parameters.has(item.target)) {
            entity = { ...entity, parameter: "parameter" };
        }
        if (!names.has(key)) {
            names.set(key, []);
        }
        names.get(key).push({ ...item, entity });
    }
    for (const [key, group] of names) {
        if (group.every(item => item.entity.kind === group[0].entity.kind)) {
            resolved.set(key, group[0].entity);
        }
    }
    state.declared = declaredKinds(syntax, resolved);
    for (const [key, hint] of state.declared) {
        if (!names.has(key) || hint.entity.parameter === "typeParameter") {
            names.set(key, [hint]);
        }
    }

    const result = [];
    let lastEnd = 0;
    const byRange = [...names.values()].sort(([a], [b]) => a.range[0] - b.range[0]);
    for (const group of byRange) {
        const [begin, end] = group[0].range;
        const classify = item => tokenType(item.entity, item.role);
        const type = classify(group[0]);
        if (begin < lastEnd || begin === end || group.some(item => classify(item) !== type)) {
            continue;
        }
        const modifiers = group.some(item => item.role !== "reference") ? ["declaration"] : [];
        if (group.every(item => item.entity.kind === "literal")) {
            modifiers.push("readonly");
        }
        const [startOffset, endOffset] = documentOffsets(state.offsets, [begin, end]);
        const location = new vscode.Range(document.positionAt(startOffset), document.positionAt(endOffset));
        if (location.isSingleLine && !location.isEmpty) {
            result.push({ start: startOffset, end: endOffset, type, modifiers });
            lastEnd = end;
        }
    }
    return result;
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

function sourceLocation(document, state, item) {
    if (item.file && item.position) {
        return { uri: vscode.Uri.file(item.file), range: new vscode.Range(...item.position) };
    }
    return { uri: document.uri, range: range(document, state, item.range) };
}

module.exports = {
    legend, range, hover, symbols, collectTokens, semanticTokens, sourceLocation, appendDefinition,
};
