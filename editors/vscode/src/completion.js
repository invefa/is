"use strict";

const vscode = require("vscode");
const { range, tokenType } = require("./providers");
const { documentOffsets } = require("./positions");
const { declaredFormGroup, signatureInfo, signatureText } = require("./signature");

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
    "use", "let", "const", "space", "fn", "form", "struct", "union", "enum", "type", "mod",
    "if", "else", "while", "loop", "match", "patt", "concept",
    "return", "done", "break", "continue", "true", "false",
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

    const redirected = new Map((semantics?.redirectedBindings ?? [])
        .map(scope => [scope.range.join(":"), scope.names]));

    function visit(node, forward) {
        const generated = redirected.get(node.range.join(":"));
        for (const binding of generated ?? []) names.set(binding.name, { target: binding.target });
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

function referenceEnding(state, end) {
    const { semantics } = state.report;
    let best;
    for (const item of semantics?.occurrences ?? []) {
        if (item.instantiated) continue;
        const [start, finish] = documentOffsets(state.offsets, item.range);
        if (finish === end && start < end && (!best || start < best.start))
            best = { start, target: item.target };
    }
    return best?.target;
}

function selectorReceiver(state, operatorOffset) {
    const { syntax, semantics } = state.report;
    const selector = syntax?.nodes.find(node => node.kind === "dot" &&
        (node.operators ?? []).some(span => documentOffsets(state.offsets, span)[0] === operatorOffset));
    if (!selector) return referenceEnding(state, operatorOffset);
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
        const operator = document.offsetAt(position) - prefix.length - separator.length;
        const source = document.getText();
        let end = operator;
        while (end > 0 && /\s/.test(source[end - 1])) end--;
        target = (separator === "." ? selectorReceiver(state, operator) :
            referenceEnding(state, end)) ?? target;
        proposals = membersOf(entities, target, separator === ".");
    } else {
        proposals = [...names].map(([name, entry]) => ({ name, ...entry }));
        for (const name of basetypes) {
            if (!names.has(name)) proposals.push({ name, hint: { kind: "basetype" } });
        }
        for (const [name, kind] of [["assert", "fn"], ["assert_const", "form"], ["Kinds", "space"]]) {
            if (!names.has(name)) proposals.push({ name, hint: { kind } });
        }
        for (const name of keywords) {
            if (!names.has(name)) proposals.push({ name, keyword: true });
        }
    }
    const start = position.translate(0, -prefix.length);
    const after = document.lineAt(position.line).text.slice(position.character);
    const trailing = after.match(/^[_\p{XID_Continue}]*/u)[0];
    const replace = {
        inserting: new vscode.Range(start, position),
        replacing: new vscode.Range(start, position.translate(0, trailing.length)),
    };
    const annotation = /[^:]:\s*$/.test(before);
    const reference = /^\s*(?:pub\s+)?use\b/.test(before) || annotation;
    const call = activeCall(document, position, state);
    const parameter = call?.signature.parameters[call.active]?.text;
    const expected = parameter?.match(/(?<!:):(?!:)\s*(.*)$/)?.[1] ?? parameter;
    return proposals.filter(item => matches(item.name, prefix)).map(item => {
        const entity = entities[item.target] ?? item.hint;
        const kind = item.keyword ? vscode.CompletionItemKind.Keyword :
            entity ? completionKind(entity) : vscode.CompletionItemKind.Variable;
        const result = new vscode.CompletionItem(item.name, kind);
        result.range = replace;
        const bound = entity?.valueTypeRef !== undefined ? entities[entity.valueTypeRef] : undefined;
        const signature = signatureInfo(entity) ?? signatureInfo(bound);
        result.detail = signature ? signatureText(signature, item.name) : entity?.valueType ?? entity?.detail;
        const kindMatch = annotation && ["kind", "type", "basetype", "sumtype", "fntype", "fnproto", "struct", "enum",
            "union", "tuple", "array", "slice", "pointer"].includes(entity?.kind);
        const expectedMatch = expected && (entity?.valueType === expected || entity?.kind === expected);
        const relevance = kindMatch || expectedMatch ? "0" : item.keyword ? "4" :
            item.name.startsWith(prefix) ? "1" : "2";
        result.sortText = relevance + item.name;
        if (signature && !reference && entity?.kind !== "fntype" && entity?.kind !== "fnproto" &&
            !/^\s*[<(]/.test(after.slice(trailing.length))) {
            const snippet = new vscode.SnippetString().appendText(item.name + signature.open);
            signature.parameters.forEach((parameter, index) => {
                if (parameter.separator) snippet.appendText(parameter.separator + " ");
                snippet.appendPlaceholder(parameter.name ?? "arg" + (index + 1));
            });
            result.insertText = snippet.appendText(signature.close);
        }
        return result;
    });
}

function matches(name, prefix) {
    const needle = prefix.toLowerCase();
    let index = 0;
    for (const character of name.toLowerCase()) {
        if (index < needle.length && character === needle[index]) index++;
    }
    return index === needle.length;
}

function activeCall(document, position, state) {
    const source = document.getText().slice(0, document.offsetAt(position));
    const stack = [];
    const opening = new Map([["(", ")"], ["<", ">"], ["[", "]"], ["{", "}"]]);
    let quote = false;
    for (let i = 0; i < source.length; i++) {
        const c = source[i];
        const next = source[i + 1];
        if (quote) {
            if (c === "\\") i++;
            else if (c === '"') quote = false;
            continue;
        }
        if (c === '"') {
            quote = true;
        } else if (c === "/" && (next === "/" || next === "*")) {
            const end = source.indexOf(next === "/" ? "\n" : "*/", i + 2);
            i = end < 0 ? source.length : end + (next === "*" ? 1 : 0);
        } else if (opening.has(c)) {
            const lineStart = source.lastIndexOf("\n", i - 1) + 1;
            const before = source.slice(lineStart, i).trimEnd();
            const name = expressionEnd.exec(before)?.[0];
            const dynamic = c === "(" ? /[)\]]$/.test(before) : c === "<" && before.endsWith(">");
            if (c === "<" && ((!name && !dynamic) || before.length + lineStart !== i ||
                next === "=" || next === "<")) continue;
            stack.push({ close: opening.get(c), name: c === "(" || c === "<" ? name : undefined,
                dynamic, end: lineStart + before.length, open: i, group: 0, active: 0 });
        } else if (stack.at(-1)?.close === c) {
            stack.pop();
        } else if (c === "," && stack.length) {
            stack.at(-1).active++;
        } else if (c === ";" && (stack.at(-1)?.name || stack.at(-1)?.dynamic)) {
            const frame = stack.at(-1);
            frame.open = i;
            frame.group++;
            frame.active = 0;
        }
    }
    const frame = [...stack].reverse().find(item => item.name || item.dynamic);
    if (!frame) return undefined;
    const entities = state.report.semantics?.entities ?? [];
    const definitions = namesAt(document, position, state);
    const parts = frame.name?.split(/(::|\.)/) ?? [];
    let target = definitions.get(parts.shift())?.target;
    while (parts.length) {
        const [operator, name] = parts.splice(0, 2);
        target = membersOf(entities, target, operator === ".").find(member => member.name === name)?.target;
    }
    const syntax = state.report.syntax;
    const site = syntax?.nodes.find(node => {
        if (node.kind !== "call" && node.kind !== "form application") return false;
        const opener = node.operators?.at(-2);
        return opener && documentOffsets(state.offsets, opener)[0] === frame.open;
    });
    const callee = site && syntax.nodes[site.children[0]];
    const at = callee && (state.report.semantics?.occurrences ?? []).find(item =>
        !item.instantiated && item.range.join(":") === callee.range.join(":"));
    const initial = entities[referenceEnding(state, frame.end) ?? target];
    let entity = entities[at?.target] ?? initial;
    if (!at && frame.group && entity?.kind !== "form") {
        for (let step = 0; step < frame.group; ++step) {
            let body = entities[entity?.links?.find(link => link.name === "body")?.target];
            while (body?.kind === "scope") {
                body = entities[body.links.find(link => link.name === "tail")?.target];
            }
            const type = entity?.kind === "fntype" ? entity :
                entities[entity?.valueTypeRef ?? entity?.links?.find(link => link.name === "signature")?.target];
            entity = body?.kind === "fn" ? body :
                entities[type?.links?.find(link => link.name === "result")?.target];
        }
    }
    const signature = !at && frame.group && initial?.kind === "form"
        ? declaredFormGroup(initial, frame.group)
        : signatureInfo(entity) ?? signatureInfo(entities[entity?.valueTypeRef]);
    if (!signature || signature.close !== frame.close) return undefined;
    return { ...frame, signature };
}

function signatureHelp(document, position, state) {
    const call = activeCall(document, position, state);
    if (!call) return undefined;
    const help = new vscode.SignatureHelp();
    const info = new vscode.SignatureInformation(signatureText(call.signature, call.name ?? ""));
    info.parameters = call.signature.parameters.map(parameter => new vscode.ParameterInformation(parameter.text));
    help.signatures = [info];
    help.activeSignature = 0;
    help.activeParameter = Math.min(call.active, Math.max(0, info.parameters.length - 1));
    return help;
}

function probeSource(document, position) {
    const offset = document.offsetAt(position);
    const source = document.getText();
    const identifier = source.slice(0, offset).match(suffix)[0];
    const member = offset - identifier.length;
    if (!source.slice(0, member).endsWith(".") && !source.slice(0, member).endsWith("::"))
        return undefined;
    const rest = source.slice(offset);
    const replace = rest.match(/^[_\p{XID_Continue}]*/u)[0].length;
    const remaining = rest.slice(replace);
    const terminator = /^\s*(?:\n|$)/.test(remaining) ? ";" : "";
    return source.slice(0, member) + "__islang_completion" + terminator + remaining;
}

module.exports = { completions, signatureHelp, probeSource, namesAt, keywords };
