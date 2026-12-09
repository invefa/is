"use strict";

const { pathToFileURL } = require("node:url");
const { collectTokens, tokenType } = require("../vscode/src/semantic_tokens");
const { isName, indexOperators, overloadAtOffset, overloadName, overloadLines, occurrencesAtOffset } = require("../vscode/src/report_index");
const { candidates, matches } = require("../vscode/src/completion_core");
const { signatureInfo, signatureText } = require("../vscode/src/signature");

const tokenTypes = [
    "type", "struct", "enum", "enumMember", "function", "namespace", "property",
    "variable", "parameter", "typeParameter", "macro", "keyword", "operator", "number",
];
const tokenModifiers = ["declaration", "readonly"];
const tokenAliases = {
    islangBuiltinOperator: "operator", islangConst: "variable", islangConcept: "type",
    islangPattern: "macro", islangConstscope: "namespace", islangLexicalMarker: "operator",
    islangLexicalToken: "macro", islangLexicalKeyword: "keyword",
};
const completionKinds = {
    function: 3, macro: 3, namespace: 9, property: 5, enum: 13, enumMember: 20,
    struct: 22, type: 25, typeParameter: 25, islangConst: 21,
};
const symbolKinds = {
    function: 12, macro: 12, namespace: 3, property: 8, enum: 10, enumMember: 22,
    struct: 23, type: 26, typeParameter: 26, islangConst: 14,
};

function location(document, item) {
    if (item.file && item.position) {
        const [line, character, endLine, endCharacter] = item.position;
        return {
            uri: pathToFileURL(item.file).href,
            range: { start: { line, character }, end: { line: endLine, character: endCharacter } },
        };
    }
    return { uri: document.uri, range: document.text.range(item.range) };
}

function diagnostics(document, report) {
    return report.diagnostics.map(item => {
        const origin = location(document, item);
        const message = origin.uri === document.uri ? item.message :
            `${item.file}:${origin.range.start.line + 1}: ${item.message}`;
        const range = origin.uri === document.uri ? origin.range : document.text.range([0, 0]);
        const relatedInformation = (item.notes ?? []).map(note => ({
            location: location(document, note), message: note.message,
        }));
        if (origin.uri !== document.uri)
            relatedInformation.unshift({ location: origin, message: item.message });
        return {
            range, message, source: "isc", severity: item.severity === "warning" ? 2 : item.severity === "note" ? 3 : 1,
            ...(relatedInformation.length ? { relatedInformation } : {}),
        };
    });
}

function stateFor(document, job) {
    if (!job.state) {
        const text = document.text;
        text.offsets([0, 0]);
        job.state = { report: job.report, offsets: text.bytes };
        indexOperators(job.state);
    }
    return job.state;
}

function occurrencesAt(document, job, position) {
    const matches = occurrencesAtOffset(stateFor(document, job), document.text.offset(position)).filter(isName);
    return matches.filter(item => item.length === matches[0].length);
}

function describe(entity, name) {
    if (!entity) return "";
    const signature = signatureInfo(entity);
    const details = [signature ? signatureText(signature, name) : entity.detail ?? entity.valueType];
    if (entity.constant !== undefined) details.push(`= ${entity.constant}`);
    if (entity.kind === "form" && entity.nonHygienic) details.push("Non-hygienic form");
    return details.filter(Boolean).join("\n");
}

function hover(document, job, position) {
    const semantics = job.report.semantics;
    if (!semantics) return null;
    const state = stateFor(document, job);
    const site = overloadAtOffset(state, document.text.offset(position));
    const matches = occurrencesAt(document, job, position);
    const match = site ? { range: site.range, target: site.choices[0].symbol } :
        matches.find(item => semantics.entities[item.target]?.kind === "symbol") ?? matches[0];
    if (!match) {
        const offset = document.text.offset(position);
        const keyword = state.syntaxOperators.find(item => item.node.kind === "defer" &&
            item.start <= offset && offset < item.end);
        return keyword ? {
            contents: { kind: "plaintext", value: "defer · Run an expression on exit from the current scope" },
            range: document.text.range(keyword.span),
        } : null;
    }
    const [start, end] = document.text.offsets(match.range);
    const spelling = document.text.value.slice(start, end);
    const entity = semantics.entities[match.target];
    if (!entity) return null;
    const lines = [`${spelling} · ${entity.kind}`, describe(entity, spelling)];
    if (entity.kind === "symbol") {
        const choices = site?.choices ?? [];
        lines.push(...overloadLines(semantics.entities, site ? choices.map(choice => choice.symbol) : [match.target],
            choices.map(choice => choice.selected), candidate => describe(candidate, overloadName(candidate, spelling))));
        for (const id of new Set(choices.map(choice => choice.implementation).filter(id => id !== undefined)))
            lines.push("Instantiated: " + describe(semantics.entities[id], overloadName(semantics.entities[id], spelling)));
    }
    for (const call of state.formCallsByCallee.get(match.range.join(":")) ?? []) {
        const result = semantics.entities[call.result];
        const details = [call.nonHygienic ? "form! application" : "form application"];
        if (result) details.push(`Result: ${result.detail || result.kind}`);
        if (call.published.length) details.push(`Published: ${call.published.join(", ")}`);
        if (call.transfersControl) details.push("Transfers control");
        lines.push(details.join("\n"));
        break;
    }
    return {
        contents: { kind: "plaintext", value: lines.filter(Boolean).join("\n\n") },
        range: document.text.range(match.range),
    };
}

function definitions(document, job, position) {
    const result = new Map();
    for (const match of occurrencesAt(document, job, position)) {
        const entity = job.report.semantics.entities[match.target];
        const declaration = match.declaration ?? entity?.definition;
        if (!declaration) continue;
        const target = location(document, declaration);
        result.set(JSON.stringify(target), target);
    }
    return [...result.values()];
}

function symbols(document, job) {
    const { syntax, semantics } = job.report;
    if (!syntax) return [];
    const declarations = new Set(["binding", "export", "module", "parameter", "variant", "component"]);
    const bindings = new Map((semantics?.occurrences ?? []).filter(item =>
        ["binding", "parameter", "member"].includes(item.role)).map(item => [item.range.join(":"), item]));
    const fallback = {
        fn: "function", form: "macro", space: "namespace", struct: "struct",
        enum: "enum", variant: "enumMember", component: "property", module: "namespace",
    };
    const result = [];
    const frames = [{ ids: syntax.nodes[syntax.root].children, at: 0, output: result }];
    while (frames.length) {
        const frame = frames.at(-1);
        if (frame.at === frame.ids.length) {
            frames.pop();
            continue;
        }
        const node = syntax.nodes[frame.ids[frame.at++]];
        let output = frame.output;
        if (node.selection && node.label && declarations.has(node.kind)) {
            const occurrence = bindings.get(node.selection.join(":"));
            const entity = semantics?.entities[occurrence?.target];
            const description = syntax.nodes[node.children[0]]?.kind;
            const kind = entity ? tokenType(entity, occurrence.role) : fallback[node.kind] ?? fallback[description];
            const symbol = {
                name: node.label, detail: entity?.detail ?? description ?? "",
                kind: symbolKinds[kind] ?? 13,
                range: document.text.range(node.range), selectionRange: document.text.range(node.selection),
                children: [],
            };
            output.push(symbol);
            output = symbol.children;
        }
        if (node.children.length) frames.push({ ids: node.children, at: 0, output });
    }
    return result;
}

function completion(document, job, position) {
    const state = stateFor(document, job);
    const adapter = {
        uri: { path: document.path ?? "" },
        offsetAt: pos => document.text.offset(pos),
        getText: () => document.text.value,
        lineAt: line => ({
            text: document.text.value.slice(document.text.lines[line], document.text.lines[line + 1])
                .replace(/[\r\n]+$/, ""),
        }),
    };
    if (position.line >= document.text.lines.length) return [];
    const { prefix, proposals } = candidates(adapter, position, state);
    return proposals.filter(item => matches(item.name, prefix)).map(item => {
        const entity = job.report.semantics?.entities[item.target] ?? item.hint;
        return {
            label: item.name,
            kind: item.keyword ? 14 : entity ? completionKinds[tokenType(entity, "reference")] ?? 6 : 6,
            detail: describe(entity, item.name),
        };
    });
}

function semanticTokens(document, job) {
    if (job.tokens) return job.tokens;
    const state = stateFor(document, job);
    const text = document.text;
    const tokens = collectTokens(text.value, state,
        (begin, end) => text.position(begin).line === text.position(end).line);
    let line = 0;
    let character = 0;
    const data = [];
    for (const token of tokens) {
        const start = text.position(token.start);
        const end = text.position(token.end);
        if (start.line !== end.line || token.start === token.end) continue;
        const category = tokenTypes.indexOf(tokenAliases[token.type] ?? token.type);
        if (category < 0) continue;
        const flags = token.modifiers.reduce((mask, name) => mask | (1 << tokenModifiers.indexOf(name)), 0);
        data.push(start.line - line, start.character - (start.line === line ? character : 0),
            token.end - token.start, category, flags);
        line = start.line;
        character = start.character;
    }
    return job.tokens = { data };
}

module.exports = {
    diagnostics, hover, definitions, symbols, completion, semanticTokens, tokenTypes, tokenModifiers,
};
