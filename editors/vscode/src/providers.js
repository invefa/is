"use strict";

const vscode = require("vscode");
const { documentOffsets } = require("./positions");
const { declaredKinds } = require("./declared_kinds");
const { mergeTokens } = require("./coloring");
const inspection = require("./inspection");
const { range, isName } = inspection;

const tokenTypes = [
    "type", "struct", "enum", "enumMember", "function", "namespace", "property",
    "variable", "parameter", "typeParameter", "macro", "keyword",
    "islangBuiltinOperator", "islangConst", "islangConcept", "islangPattern", "number", "islangConstscope",
    "islangLexicalMarker", "islangLexicalToken",
    "islangLexicalKeyword",
];
const tokenModifiers = ["declaration", "readonly"];
const legend = new vscode.SemanticTokensLegend(tokenTypes, tokenModifiers);
const lexicalHighlights = new Map([
    ["keyword", "islangLexicalKeyword"],
    ["type", "type"],
    ["function", "function"],
    ["variant", "enumMember"],
    ["operator", "islangBuiltinOperator"],
]);

const builtinSpellings = new Set([
    "+", "-", "*", "/", "%", "++", "--", "==", "!=",
    "&&", "||", "&", "|", "xor", "~", "!",
    "=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "xor=",
    "@", "@:", "->", "^",
]);
const angleOperators = new Set(["<", "<=", ">", ">=", "<<", ">>", "<<=", ">>="]);

function constantName(entity) {
    return entity.constexpr || entity.kind === "literal" || entity.kind === "constexpr";
}

function tokenType(entity, role) {
    if (!entity.formParameter || !entity.kind) {
        if (entity.parameter || role === "parameter") return entity.parameter ?? "parameter";
    }
    if (entity.projection === "length") return "property";
    if (constantName(entity)) {
        return "islangConst";
    }
    switch (entity.product?.kind ?? entity.kind) {
        case "base":
        case "basetype":
        case "type":
        case "array":
        case "tuple":
        case "union":
        case "sum":
        case "sumtype":
        case "slice":
        case "pointer":
        case "fntype":
        case "fnproto":
        case "unit": return "type";
        case "struct": return "struct";
        case "enum": return "enum";
        case "enum variant": return "enumMember";
        case "fn": return "function";
        case "concept": return "islangConcept";
        case "pattern": return "islangPattern";
        case "pack": return "islangConst";
        case "form": return "macro";
        case "kind": return "keyword";
        case "space": return "namespace";
        case "constscope": return "islangConstscope";
        case "field position":
        case "lexical capture":
        case "guaranteed member": return "property";
        case "region": return /^(static|inherited) /.test(entity.detail) ? "property" : "variable";
        default: return "variable";
    }
}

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
    inspection.indexOperators(state);
    const { semantics, syntax } = state.report;
    const names = new Map();
    const resolved = new Map();
    const parameters = new Set();
    for (const entity of semantics?.entities ?? []) {
        if (entity?.kind === "fn") {
            for (const link of entity.links.filter(link => link.name.startsWith("parameter "))) {
                parameters.add(link.target);
            }
        }
    }
    for (const item of state.sourceOccurrences) {
        if (!isName(item) || item.colorable === false) {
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
        if (!group[0].instantiated && group.every(item => item.entity.kind === group[0].entity.kind)) {
            resolved.set(key, group[0].entity);
        }
    }
    state.declared = declaredKinds(syntax, resolved, semantics?.entities);
    const missing = new Set((semantics?.probes ?? []).filter(probe =>
        probe.flags & (inspection.probeFlags.missingMember | inspection.probeFlags.missingField))
        .map(probe => probe.range.join(":")));
    for (const [key, hint] of state.declared) {
        if (!names.has(key) && missing.has(key)) continue;
        if (hint.entity.kind === "kind" && !hint.entity.formParameter) {
            names.set(key, [hint]);
            continue;
        }
        if (["Field selector", "Tuple selector", "Parameter selector"].includes(hint.entity.patternRole) &&
            names.has(key)) {
            for (const item of names.get(key)) {
                item.entity = { ...item.entity, kind: "field position", constexpr: false,
                    parameter: hint.entity.parameter };
            }
        }
        const group = names.get(key);
        const formParameter = hint.entity.formParameter;
        if (formParameter && group?.[0].instantiated && hint.role === "reference") {
            for (const item of group) {
                if (item.entity.parameter) item.entity = { ...item.entity, formParameter: true };
            }
        }
        const ambiguous = group && group[0].instantiated &&
            group.some(item => tokenType(item.entity, item.role) !== tokenType(group[0].entity, group[0].role));
        const preferHint = formParameter ? hint.role === "parameter" || !group?.[0].instantiated :
            hint.entity.parameter;
        if (!group || preferHint || ambiguous) {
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
        if (group.every(item => constantName(item.entity))) {
            modifiers.push("readonly");
        }
        const [startOffset, endOffset] = documentOffsets(state.offsets, [begin, end]);
        const location = new vscode.Range(document.positionAt(startOffset), document.positionAt(endOffset));
        if (location.isSingleLine && !location.isEmpty) {
            result.push({ start: startOffset, end: endOffset, type, modifiers });
            lastEnd = end;
        }
    }
    const source = document.getText();
    const operators = [];
    for (const { start, end, span, node } of state.syntaxOperators) {
        const spelling = source.slice(start, end);
        const expressionPattern = node.kind === "pattern" &&
            node.label?.startsWith("Expression pattern");
        const angleOperator = angleOperators.has(spelling) &&
            (node.kind === "binary" || node.kind === "assignment" || expressionPattern);
        const patternKeyword = (node.kind === "pattern" || node.kind === "pattern application") &&
            (spelling === "patt" || spelling === "pattern");
        const addressKeyword = node.kind === "mutable address" && spelling === "mut";
        const style = node.kind === "highlight category" || span[0] !== node.range[0]
            ? lexicalHighlights.get(node.highlight) : undefined;
        const marker = spelling === "$" && (node.kind === "lexical input" ||
            node.kind === "lexical token" || node.label === "Lexical pattern");
        const type = style ?? (marker ? "islangLexicalMarker" : node.kind === "lexical token" ? "islangLexicalToken" :
            patternKeyword || addressKeyword || (expressionPattern && spelling === "expr") ? "keyword" :
                builtinSpellings.has(spelling) || angleOperator ? "islangBuiltinOperator" : undefined);
        if (type && start >= (operators.at(-1)?.end ?? 0)) {
            operators.push({ start, end, type, modifiers: [] });
        }
    }
    const numbers = [];
    for (const node of syntax?.nodes ?? []) {
        if (node.kind !== "literal") {
            continue;
        }
        const [start, end] = documentOffsets(state.offsets, node.range);
        // Leave the sign to the operator scope. The syntax tree also includes bool literals.
        const spelling = /^(?<sign>-\s*)?[0-9]/u.exec(source.slice(start, end));
        if (spelling) {
            numbers.push({
                start: start + (spelling.groups.sign?.length ?? 0), end,
                type: "number", modifiers: [],
            });
        }
    }
    numbers.sort((a, b) => a.start - b.start);
    const highlights = semantics?.contextualHighlights ??
        semantics?.contextualKeywords?.map(range => ({ range, category: "keyword" })) ?? [];
    const contextual = [];
    for (const { range, category } of highlights) {
        const type = lexicalHighlights.get(category);
        if (!type) continue;
        const [start, end] = documentOffsets(state.offsets, range);
        contextual.push({ start, end, type, modifiers: [] });
    }
    return mergeTokens(contextual, mergeTokens(numbers, mergeTokens(result, operators)));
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
