"use strict";

const vscode = require("vscode");
const { documentOffsets } = require("./positions");

function range(document, state, span) {
    const [start, end] = documentOffsets(state.offsets, span);
    return new vscode.Range(document.positionAt(start), document.positionAt(end));
}

function sourceLocation(document, state, item) {
    if (item.file && item.position) {
        return { uri: vscode.Uri.file(item.file), range: new vscode.Range(...item.position) };
    }
    return { uri: document.uri, range: range(document, state, item.range) };
}

function isName(occurrence) {
    return occurrence.role !== "expression" && occurrence.role !== "definition";
}

function occurrencesAt(document, position, state) {
    const offset = document.offsetAt(position);
    const result = [];
    for (const occurrence of state.report.semantics?.occurrences ?? []) {
        const [start, end] = documentOffsets(state.offsets, occurrence.range);
        if (start > offset) {
            break;
        }
        if (offset < end) {
            result.push({ ...occurrence, length: end - start });
        }
    }
    return result.sort((a, b) => a.length - b.length || Number(isName(b)) - Number(isName(a)));
}

function declaredAt(document, position, state) {
    for (const hint of state.declared.values()) {
        const location = range(document, state, hint.range);
        if (location.contains(position) && !location.end.isEqual(position)) {
            return hint;
        }
    }
    return undefined;
}

function appendDefinition(markdown, definition) {
    if (definition?.text) {
        markdown.appendCodeblock(definition.text + (definition.truncated ? "\n…" : ""), "islang");
    }
}

function appendType(markdown, label, type) {
    markdown.appendMarkdown("\n\n**" + label + "**\n");
    // The fence uses the installed islang grammar and the active editor theme.
    markdown.appendCodeblock(type, "islang");
}

function describe(entity, name, config, detailed) {
    const result = new vscode.MarkdownString();
    result.appendText(entity.kind);
    if (entity.product) {
        const { kind, order } = entity.product;
        result.appendText(" · " + kind + (order === 1 ? " form" : " " + order + "-form"));
    }
    if (["fn", "fnproto", "fntype", "form"].includes(entity.kind)) {
        result.appendCodeblock(entity.detail, "islang");
    } else if (entity.valueType) {
        const label = entity.kind === "expr" ? "Expression type" : "Value type";
        const type = entity.kind === "literal" ? entity.detail : entity.valueType;
        const display = name && detailed ? name + ": " + type : type;
        appendType(result, label, display);
    } else if (entity.detail) {
        result.appendText(" · " + entity.detail);
    }
    if (detailed && entity.ownerType && config.get("showOwnerType", true)) {
        const owner = entity.ownerType;
        appendType(result, "Enclosing type", /^(struct|union|enum) #/.test(owner) ?
            owner : "type " + owner);
    }
    if (detailed && config.get("showDefinition", true)) {
        appendDefinition(result, entity.definition);
    }
    return result;
}

function hover(document, position, state) {
    const matching = occurrencesAt(document, position, state);
    const first = matching[0];
    const hint = declaredAt(document, position, state);
    if ((!first || !isName(first)) && hint?.entity.parameter) {
        const location = range(document, state, hint.range);
        const markdown = new vscode.MarkdownString();
        markdown.appendText("Declared kind");
        markdown.appendCodeblock(document.getText(location) + ": " + hint.entity.kind, "islang");
        return new vscode.Hover(markdown, location);
    }
    if (!first) {
        return undefined;
    }

    const config = vscode.workspace.getConfiguration("islang.hover", document.uri);
    const detailed = config.get("detail", "detailed") === "detailed";
    const entities = state.report.semantics.entities;
    const targets = matching.filter(item =>
        item.length === first.length && isName(item) === isName(first));
    const ids = [...new Set(targets.map(item => item.target))];
    const location = range(document, state, first.range);
    const spelling = isName(first) ? document.getText(location) : "";
    const contents = ids.slice(0, detailed ? 6 : 1)
        .map(id => describe(entities[id], spelling, config, detailed));
    if (ids.length > contents.length) {
        const more = new vscode.MarkdownString();
        more.appendText((ids.length - contents.length) + " more entities at this source position.");
        contents.push(more);
    }
    if (detailed && isName(first) && config.get("showEnclosingExpression", true)) {
        const enclosing = matching.find(item => item.role === "expression" &&
            item.length > first.length && entities[item.target].kind === "expr");
        if (enclosing) {
            const expression = new vscode.MarkdownString();
            appendType(expression, "Enclosing expression type", entities[enclosing.target].valueType);
            contents.push(expression);
        }
    }
    return new vscode.Hover(contents, location);
}

function definitions(document, position, state) {
    const matching = occurrencesAt(document, position, state).filter(isName);
    const first = matching[0];
    const found = new Map();
    const add = (origin, location, selectStart) => {
        const selected = sourceLocation(document, state, location);
        const selection = selectStart ? new vscode.Range(selected.range.start, selected.range.start) :
            selected.range;
        const key = JSON.stringify([selected.uri.toString(), selection]);
        found.set(key, {
            originSelectionRange: range(document, state, origin),
            targetUri: selected.uri,
            targetRange: selected.range,
            targetSelectionRange: selection,
        });
    };
    const syntax = state.report.syntax;
    const isModuleDeclaration = first?.role === "binding" && syntax?.nodes.some(node =>
        node.kind === "module" && node.selection?.[0] === first.range[0]);
    for (const item of matching) {
        if (item.length !== first.length) {
            break;
        }
        if (item.role === "reference" && item.declaration) {
            add(item.range, item.declaration, false);
        } else if (item.role === "reference" || isModuleDeclaration) {
            const definition = state.report.semantics.entities[item.target].definition;
            if (definition) {
                add(item.range, definition, true);
            }
        }
    }
    if (!found.size) {
        const hint = declaredAt(document, position, state);
        if (hint?.role === "reference" && hint.entity.declaration) {
            add(hint.range, { range: hint.entity.declaration }, false);
        }
    }
    return [...found.values()];
}

module.exports = { range, sourceLocation, hover, definitions, appendDefinition, isName };
