"use strict";

const vscode = require("vscode");
const { documentOffsets } = require("./positions");

const tokenTypes = [
    "type", "struct", "enum", "enumMember", "function", "namespace", "property",
    "variable", "parameter",
];
const tokenModifiers = ["declaration", "readonly"];
const legend = new vscode.SemanticTokensLegend(tokenTypes, tokenModifiers);

function range(document, state, span) {
    const [start, end] = documentOffsets(state.offsets, span);
    return new vscode.Range(document.positionAt(start), document.positionAt(end));
}

function tokenType(entity, role) {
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
        case "fn":
        case "form": return "function";
        case "space": return "namespace";
        case "field position": return "property";
        case "region": return /^(static|inherited) /.test(entity.detail) ? "property" : "variable";
        default: return "variable";
    }
}

function symbolKind(type) {
    switch (type) {
        case "type": return vscode.SymbolKind.TypeParameter;
        case "struct": return vscode.SymbolKind.Struct;
        case "enum": return vscode.SymbolKind.Enum;
        case "enumMember": return vscode.SymbolKind.EnumMember;
        case "function": return vscode.SymbolKind.Function;
        case "namespace": return vscode.SymbolKind.Namespace;
        case "property": return vscode.SymbolKind.Field;
        default: return vscode.SymbolKind.Variable;
    }
}

function hover(document, position, state) {
    const semantics = state.report.semantics;
    if (!semantics) {
        return undefined;
    }
    const cursor = document.offsetAt(position);
    let best;
    const matching = [];
    for (const occurrence of semantics.occurrences) {
        const [begin, end] = documentOffsets(state.offsets, occurrence.range);
        if (begin > cursor) {
            break;
        }
        if (cursor >= end) {
            continue;
        }
        const length = end - begin;
        const priority = occurrence.role === "expression" ? 1 : 0;
        if (!best || length < best.length || (length === best.length && priority < best.priority)) {
            best = { length, priority, span: occurrence.range };
            matching.length = 0;
        }
        if (length === best.length && priority === best.priority) {
            matching.push(occurrence.target);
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
        return result;
    });
    if (ids.length > contents.length) {
        const more = new vscode.MarkdownString();
        more.appendText((ids.length - contents.length) + " more entities at this source position.");
        contents.push(more);
    }
    return new vscode.Hover(contents, range(document, state, best.span));
}

function semanticTokens(document, state) {
    const builder = new vscode.SemanticTokensBuilder(legend);
    const semantics = state.report.semantics;
    if (!semantics) {
        return builder.build();
    }

    // A generic body can contribute multiple occurrences at the same source position.
    // Color the spelling only when the elaborated occurrences agree on its category.
    const entries = semantics.occurrences;
    let lastEnd = 0;
    for (let i = 0; i < entries.length;) {
        const start = i;
        const [begin, end] = entries[i].range;
        while (i < entries.length && entries[i].range[0] === begin && entries[i].range[1] === end) {
            i++;
        }
        if (begin < lastEnd || begin === end) {
            continue;
        }
        const group = entries.slice(start, i).filter(item => item.role !== "expression");
        if (!group.length) {
            continue;
        }
        const classify = item => tokenType(semantics.entities[item.target], item.role);
        const type = classify(group[0]);
        if (group.some(item => classify(item) !== type)) {
            continue;
        }
        const modifiers = group.some(item => item.role !== "reference") ? ["declaration"] : [];
        if (group.every(item => semantics.entities[item.target].kind === "literal")) {
            modifiers.push("readonly");
        }
        const location = range(document, state, [begin, end]);
        if (location.isSingleLine && !location.isEmpty) {
            builder.push(location, type, modifiers);
            lastEnd = end;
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

    const declarations = new Set(["binding", "export", "parameter", "variant", "component"]);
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
                enum: "enum", variant: "enumMember", component: "property",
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

function diagnostics(document, state) {
    if (state?.status !== "ready") {
        return [];
    }
    return state.report.diagnostics.map(item => {
        const diagnostic = new vscode.Diagnostic(
            range(document, state, item.range), item.message, vscode.DiagnosticSeverity.Error,
        );
        diagnostic.source = "isc";
        diagnostic.code = item.stage;
        return diagnostic;
    });
}

module.exports = { legend, range, hover, symbols, semanticTokens, diagnostics };
