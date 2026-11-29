"use strict";

const vscode = require("vscode");
const { range, tokenType } = require("./providers");
const { documentOffsets } = require("./positions");

const declarationKinds = new Set(["binding", "export", "module", "parameter"]);
const memberKinds = new Set(["space", "struct", "tuple", "union", "enum"]);
const identifier = /^(?:_|\p{XID_Start})\p{XID_Continue}*$/u;
const suffix = /[_\p{XID_Continue}]*$/u;
const expressionEnd = /(?:_|\p{XID_Start})\p{XID_Continue}*(?:(?:::|\.)(?:_|\p{XID_Start})\p{XID_Continue}*)*$/u;
const basetypes = [
    "bool", "str", "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64",
    "isize", "usize", "f32", "f64",
];
const keywords = [
    "use", "let", "const", "scope", "space", "fn", "form", "struct", "union", "enum", "type", "mod",
    "if", "else", "while", "loop", "match", "return", "done", "break", "continue", "true", "false",
];

function namesAt(document, position, state) {
    const names = new Map();
    const { syntax, semantics } = state.report;
    if (!syntax) return names;

    const offset = document.offsetAt(position);
    const targetAt = new Map((semantics?.occurrences ?? [])
        .filter(item => !item.instantiated)
        .map(item => [item.range.join(":"), item.target]));
    const root = syntax.nodes[syntax.root];
    const declaredAtRoot = new Set(root.children.map(id => syntax.nodes[id])
        .filter(node => declarationKinds.has(node.kind)).map(node => node.label));

    // Bulk imports are not individual declarations in the syntax tree.
    for (const binding of semantics?.bindings ?? []) {
        if (!declaredAtRoot.has(binding.name)) names.set(binding.name, { target: binding.target });
    }

    function visit(node, forward) {
        const children = node.children.map(id => syntax.nodes[id]);
        const ahead = node.kind === "space" || (node === root && document.uri.path.endsWith(".is"));
        for (const child of children) {
            if (!child.selection || !declarationKinds.has(child.kind)) continue;
            const [, end] = documentOffsets(state.offsets, child.range);
            if (ahead || (child.kind === "parameter" ? forward : end <= offset)) {
                names.set(child.label, {
                    target: targetAt.get(child.selection.join(":")),
                    hint: state.declared?.get(child.selection.join(":"))?.entity,
                });
            }
        }
        for (const child of children) {
            const [start, end] = documentOffsets(state.offsets, child.range);
            if (start <= offset && offset <= end)
                visit(child, true);
        }
    }

    visit(root, false);
    return names;
}

function membersOf(entities, target, viaValue) {
    let entity = entities[target];
    if (viaValue && entity?.valueTypeRef !== undefined) entity = entities[entity.valueTypeRef];
    if (viaValue && entity?.kind === "pointer")
        entity = entities[entity.links.find(link => link.name === "target")?.target];
    if (viaValue && ["array", "slice"].includes(entity?.kind))
        return [{ name: "len", hint: { kind: "field position", valueType: "usize" } }];
    if (!memberKinds.has(entity?.kind)) return [];
    return entity.links.filter(link => identifier.test(link.name));
}

function selectorReceiver(state, operatorOffset) {
    const { syntax, semantics } = state.report;
    const selector = syntax?.nodes.find(node => node.kind === "dot" &&
        (node.operators ?? []).some(span => documentOffsets(state.offsets, span)[0] === operatorOffset));
    if (!selector) return undefined;
    const receiver = syntax.nodes[selector.children[0]];
    return semantics?.occurrences.find(item => !item.instantiated &&
        item.range[0] === receiver.range[0] && item.range[1] === receiver.range[1])?.target;
}

function constructionSubject(document, position, state, names) {
    const nodes = state.report.syntax?.nodes ?? [];
    const offset = document.offsetAt(position);
    const containing = nodes.filter(node => {
        if (node.kind !== "initializer") return false;
        const [start, end] = documentOffsets(state.offsets, node.range);
        return start < offset && offset <= end;
    }).sort((a, b) => b.range[0] - a.range[0]);
    const type = nodes[containing[0]?.children[0]];
    if (!type) return undefined;
    const occurrence = state.report.semantics?.occurrences.find(item =>
        !item.instantiated && item.range.join(":") === type.range.join(":"));
    return occurrence?.target ?? names.get(type.label)?.target;
}

function completionKind(entity) {
    switch (tokenType(entity, "reference")) {
        case "function":
        case "macro": return vscode.CompletionItemKind.Function;
        case "property": return vscode.CompletionItemKind.Field;
        case "namespace": return vscode.CompletionItemKind.Module;
        case "enum": return vscode.CompletionItemKind.Enum;
        case "enumMember": return vscode.CompletionItemKind.EnumMember;
        case "struct": return vscode.CompletionItemKind.Struct;
        case "islangConst": return vscode.CompletionItemKind.Constant;
        case "type":
        case "typeParameter": return vscode.CompletionItemKind.TypeParameter;
        default: return vscode.CompletionItemKind.Variable;
    }
}

function completions(document, position, state) {
    const line = document.lineAt(position.line).text.slice(0, position.character);
    const prefix = line.match(suffix)[0];
    const before = line.slice(0, line.length - prefix.length);
    const names = namesAt(document, position, state);
    const entities = state.report.semantics?.entities ?? [];
    const separator = before.endsWith("::") ? "::" : before.endsWith(".") ? "." : null;
    let proposals;
    if (separator) {
        const receiver = expressionEnd.exec(before.slice(0, -separator.length))?.[0];
        const parts = receiver?.split(/(::|\.)/) ?? [];
        const receiverName = parts.shift();
        let target = receiverName && receiverName !== "_" ? names.get(receiverName)?.target :
            constructionSubject(document, position, state, names);
        while (parts.length) {
            const [operator, name] = parts.splice(0, 2);
            target = membersOf(entities, target, operator === ".").find(member => member.name === name)?.target;
        }
        if (separator === ".") {
            const operator = document.offsetAt(position) - prefix.length - 1;
            target = selectorReceiver(state, operator) ?? target;
        }
        proposals = membersOf(entities, target, separator === ".");
    } else {
        proposals = [...names].map(([name, entry]) => ({ name, ...entry }));
        for (const name of basetypes) {
            if (!names.has(name)) proposals.push({ name, hint: { kind: "basetype" } });
        }
        for (const [name, kind] of [["assert", "fn"], ["assert_const", "form"]]) {
            if (!names.has(name)) proposals.push({ name, hint: { kind } });
        }
        for (const name of keywords) {
            if (!names.has(name)) proposals.push({ name, keyword: true });
        }
    }
    const replace = new vscode.Range(position.translate(0, -prefix.length), position);
    return proposals.filter(item => item.name.startsWith(prefix)).map(item => {
        const entity = entities[item.target] ?? item.hint;
        const kind = item.keyword ? vscode.CompletionItemKind.Keyword :
            entity ? completionKind(entity) : vscode.CompletionItemKind.Variable;
        const result = new vscode.CompletionItem(item.name, kind);
        result.range = replace;
        result.detail = entity?.valueType ?? entity?.detail;
        return result;
    });
}

module.exports = { completions };
