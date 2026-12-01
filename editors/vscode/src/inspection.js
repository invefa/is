"use strict";

const vscode = require("vscode");
const { documentOffsets } = require("./positions");
const { signatureInfo, signatureText } = require("./signature");
const probeFlags = { checked: 1, skipped: 2, missingMember: 4, missingField: 8 };

const binaryOperators = new Map([
    ["==", "Equality comparison"], ["!=", "Inequality comparison"],
    ["<", "Less-than comparison"], ["<=", "Less-than-or-equal comparison"],
    [">", "Greater-than comparison"], [">=", "Greater-than-or-equal comparison"],
    ["+", "Addition"], ["-", "Subtraction"], ["*", "Multiplication"],
    ["/", "Division"], ["%", "Remainder"],
    ["&&", "Logical AND"], ["||", "Logical OR"],
    ["&", "AND"], ["|", "OR"], ["xor", "Exclusive OR"],
    ["<<", "Left shift"], [">>", "Right shift"],
]);
const comparisons = new Set(["==", "!=", "<", "<=", ">", ">="]);
const operatorKinds = new Map([
    ["logical not", "Logical negation"], ["retain", "Entity retention"],
    ["retain target", "Retention of the resolved target"], ["solve", "Entity interpretation"],
    ["dot", "Member or position selection"], ["path", "Path lookup"],
    ["call", "Function call"], ["form application", "Form application"],
    ["subscript", "Array subscript"], ["slice", "Array slice"],
    ["slice type", "Slice type"], ["pointer type", "Pointer type"],
    ["address", "Region address"], ["dereference", "Pointer dereference"], ["array initializer", "Array construction"],
    ["initializer", "Struct initialization"],
    ["const", "Compile-time evaluation"], ["constscope", "Compile-time scope"],
    ["group", "Expression grouping"], ["unit", "Unit"], ["tuple", "Tuple construction"],
    ["type", "Nominal type construction"], ["assignment", "Assignment"],
    ["unary", "Unary operation"], ["update", "Region update"],
    ["scoped binding", "Single-statement scope"],
    ["if", "Conditional expression"], ["match", "Enum match"], ["while", "Conditional loop"], ["loop", "Loop"],
    ["return", "Return from a function"], ["done", "Finish the enclosing scope"],
    ["break", "Exit the loop"], ["continue", "Continue the loop"],
    ["fn", "Function body"], ["form", "Form body"],
    ["binding", "Name binding"], ["export", "Exported binding"], ["region", "Region initialization"],
]);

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

function indexOperators(state) {
    const operators = [];
    const forms = [];
    for (const node of state.report.syntax?.nodes ?? []) {
        if (node.kind === "form") {
            forms.push(node.range);
        }
        for (const span of node.operators ?? []) {
            const [start, end] = documentOffsets(state.offsets, span);
            operators.push({ start, end, span, node });
        }
    }
    operators.sort((a, b) => a.start - b.start);
    state.syntaxOperators = operators;
    state.formRanges = forms;
}

function operatorAt(document, position, state) {
    const offset = document.offsetAt(position);
    const operators = state.syntaxOperators;
    let left = 0;
    let right = operators.length;
    while (left < right) {
        const middle = (left + right) >>> 1;
        if (operators[middle].start <= offset) {
            left = middle + 1;
        } else {
            right = middle;
        }
    }
    const operator = operators[left - 1];
    return operator && offset < operator.end ? operator : undefined;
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
    if (definition?.preview) {
        markdown.appendCodeblock(definition.preview, "islang");
    } else if (definition?.text) {
        markdown.appendCodeblock(definition.text + (definition.truncated ? "\n…" : ""), "islang");
    }
}

function annotated(source, type, whole = false) {
    const text = source?.trim();
    if (!text || !type) return text || type;
    return (whole ? "(" + text + ")" : text) + ": " + type;
}

function appendConstant(markdown, entity, type) {
    if (entity.constant === undefined) return;
    const materialized = entity.constexpr || entity.kind === "literal";
    if (!materialized) markdown.appendText("Compile-time evaluation");
    markdown.appendCodeblock(annotated((materialized ? "const " : "") + entity.constant, type), "islang");
}

function appendExpressionPreview(markdown, entity, document, state, type) {
    const preview = entity?.expressionPreview;
    if (!preview) return false;

    let text = preview.text;
    if (preview.local) {
        const { target, names: [name, ...aliases], mutable, initial } = preview.local;
        const localType = state.report.semantics.entities[target].valueType;
        const annotation = localType && !localType.includes("#") ? ": " + localType : "";
        if (!annotation && initial === undefined) return false;
        const binding = "let " + (mutable ? "mut " : "") + name + annotation +
            (initial === undefined ? "" : " = " + initial);
        text = binding + " in\n" +
            aliases.map(alias => "    use " + alias + " = " + name + " in\n").join("") +
            "    " + text;
    }
    markdown.appendCodeblock(type ? annotated(text, type, true) : text, "islang");

    if (preview.references.length) {
        const links = preview.references.map(reference => {
            const { uri, range: selection } = sourceLocation(document, state, reference);
            const position = point => (point.line + 1) + "," + (point.character + 1);
            const fragment = "L" + position(selection.start) + "-L" + position(selection.end);
            const args = encodeURIComponent(JSON.stringify([uri.with({ fragment })]));
            return "[" + reference.name + "](command:vscode.open?" + args + ")";
        });
        markdown.isTrusted = { enabledCommands: ["vscode.open"] };
        markdown.appendMarkdown("Region references · " + links.join(", "));
    }
    return true;
}

function describe(entity, id, spelling, definition, context, definitionHere) {
    const { document, state, config, detailed } = context;
    const result = new vscode.MarkdownString();
    result.appendText(entity.kind + " #" + id);
    if (entity.product) {
        const { kind, order } = entity.product;
        result.appendText(" · " + kind + (order === 1 ? " form" : " " + order + "-form"));
    }
    const showDefinition = detailed && config.get("showDefinition", true);
    const preview = showDefinition ? definition ?? entity.definition : undefined;
    const signature = signatureInfo(entity, preview?.preview ? preview : entity.definition);
    if (signature) {
        result.appendCodeblock(signatureText(signature, spelling), "islang");
        if (!signature.result && entity.kind === "form")
            result.appendText("Result kind determined at application.");
    } else {
        if (entity.valueType) {
            result.appendCodeblock(annotated(spelling, entity.valueType), "islang");
            appendConstant(result, entity, entity.valueType);
        } else if (entity.detail) {
            if (detailed) result.appendCodeblock(entity.detail, "islang");
            else result.appendText(" · " + entity.detail);
        }
        const shown = showDefinition && appendExpressionPreview(result, entity, document, state);
        if (!shown && (!definitionHere || entity.kind === "pattern")) appendDefinition(result, preview);
    }
    if (detailed && entity.ownerType && config.get("showOwnerType", true)) {
        const owner = entity.ownerType;
        result.appendCodeblock(/^(struct|union|enum) #/.test(owner) ? owner : "type " + owner, "islang");
    }
    return result;
}

function referenceSpelling(document, state, occurrence) {
    const [start, end] = occurrence.range;
    const qualified = (state.report.syntax?.nodes ?? []).find(node =>
        node.kind === "path" && node.range[0] < start && node.range[1] === end);
    return document.getText(range(document, state, qualified?.range ?? occurrence.range));
}

function appendPrimitive(markdown, state, span) {
    const item = (state.report.semantics?.primitives ?? []).find(candidate =>
        candidate.range[0] === span[0] && candidate.range[1] === span[1]);
    if (item) {
        markdown.appendText("isprim");
        markdown.appendCodeblock(item.text, "islang");
    }
}

function hoverOperator(document, state, entry, matching, config, detailed) {
    const location = range(document, state, entry.span);
    const spelling = document.getText(location);
    const { node } = entry;
    const result = new vscode.MarkdownString();
    const reversed = node.kind === "form application" ? "Reversed form application" :
        "Reversed " + (operatorKinds.get(node.kind) ?? "operator").toLowerCase();
    const colon = node.kind === "assignment" ? "Field initialization" : "Type annotation";
    const operation = spelling === "->" ? "Wrapper call" : spelling === "^" ? reversed :
        spelling === ":" ? colon :
        node.kind === "concept" && spelling === "=>" ? "Fit requirement" :
        node.kind === "concept" && spelling === "<=>" ? "Exact requirement" :
        node.kind === "binary" ? binaryOperators.get(node.label) : operatorKinds.get(node.kind);
    result.appendText(operation ?? "Operator");

    const targetRange = ["binding", "export"].includes(node.kind) ? node.selection : node.range;
    const occurrence = matching.find(item =>
        item.range[0] === targetRange[0] && item.range[1] === targetRange[1]) ??
        (node.selection && (state.report.semantics?.occurrences ?? []).find(item =>
            item.role === "binding" && !item.instantiated &&
            item.range[0] === targetRange[0] && item.range[1] === targetRange[1]));
    const entity = occurrence && state.report.semantics.entities[occurrence.target];
    const type = entity?.valueType ?? (node.kind === "binary" && comparisons.has(node.label) ?
        "bool" : undefined);
    if (entity) {
        result.appendText((type ? " Expression" : " Result " + entity.kind) + " #" + occurrence.target);
    }
    if (type) {
        const shown = detailed && config.get("showDefinition", true) &&
            appendExpressionPreview(result, entity, document, state, type);
        if (!shown)
            result.appendCodeblock(annotated(document.getText(range(document, state, node.range)), type, true), "islang");
    } else if (entity && ["array", "tuple", "slice", "pointer", "type", "basetype", "fn", "fnproto", "fntype", "form"]
        .includes(entity.kind)) {
        result.appendCodeblock(entity.detail, "islang");
    }
    if (detailed && entity?.constant !== undefined) {
        appendConstant(result, entity, type);
    } else if (detailed && !entity &&
        state.formRanges.some(([begin, end]) => begin <= node.range[0] && node.range[1] <= end)) {
        result.appendText(" In form definition. Evaluation depends on the application.");
    }
    if (detailed && entity && !type && config.get("showDefinition", true)) {
        appendDefinition(result, entity.definition);
    }
    if (detailed) appendPrimitive(result, state, node.range);
    return new vscode.Hover(result, location);
}

function hoverDeclared(document, state, hint, config, detailed) {
    const location = range(document, state, hint.range);
    const entity = hint.entity;
    const markdown = new vscode.MarkdownString();
    if (entity.parameter) {
        markdown.appendText("Declared kind");
        markdown.appendCodeblock(document.getText(location) + ": " + entity.kind, "islang");
    } else {
        markdown.appendText(entity.kind === "constexpr" ? "Compile-time expression binding" :
            entity.kind === "binding" ? "Binding in form definition" : entity.kind + " in form definition");
        if (detailed && entity.definition && config.get("showDefinition", true)) {
            markdown.appendCodeblock(document.getText(range(document, state, entity.definition)), "islang");
        }
    }
    return new vscode.Hover(markdown, location);
}

function hoverRequirement(document, state, hint) {
    const location = range(document, state, hint.range);
    const info = hint.entity;
    const markdown = new vscode.MarkdownString();
    if (info.guarantee) {
        markdown.appendText("Guaranteed by concept");
        const constraint = info.guarantee.constraint;
        const signature = info.kind === "fn" && /^fn\s*\(/.test(constraint);
        const relation = signature ? ":" : info.guarantee.exact ? " <=>" : " =>";
        markdown.appendCodeblock(info.path + relation + " " + constraint, "islang");
    } else {
        markdown.appendText("Concept requirement");
        markdown.appendCodeblock(document.getText(range(document, state, info.signatureRange)), "islang");
    }
    return new vscode.Hover(markdown, location);
}

function probeAt(document, position, state) {
    const offset = document.offsetAt(position);
    let result;
    for (const probe of state.report.semantics?.probes ?? []) {
        const [start, end] = documentOffsets(state.offsets, probe.range);
        if (start > offset || offset >= end) continue;
        if (probe.flags & (probeFlags.missingMember | probeFlags.missingField))
            return probe;
        if ((probe.flags & probeFlags.skipped) && !(probe.flags & probeFlags.checked))
            result = probe;
    }
    return result;
}

function patternAt(document, position, state) {
    const offset = document.offsetAt(position);
    let closest;
    for (const node of state.report.syntax?.nodes ?? []) {
        if (node.kind !== "pattern") continue;
        const [start, end] = documentOffsets(state.offsets, node.range);
        const size = end - start;
        if (start <= offset && offset < end && (!closest || size < closest.size))
            closest = { node, size };
    }
    return closest?.node;
}

function hoverPattern(document, state, node, hint, occurrence, probe, context) {
    const { entities = [], bindingSources = {} } = state.report.semantics ?? {};
    const info = hint?.entity;
    const selection = hint?.range ?? node.range;
    const markdown = new vscode.MarkdownString();
    const entity = occurrence && entities[occurrence.target];
    if (info?.patternRole) {
        markdown.appendText(info.patternRole);
        if (entity) markdown.appendText(" · " + entity.kind + " #" + occurrence.target);
        markdown.appendCodeblock(document.getText(range(document, state, info.subpattern)), "islang");
    } else {
        markdown.appendText(entity?.kind === "pattern" ? "pattern #" + occurrence.target :
            node.label ?? "Pattern");
        const text = document.getText(range(document, state, node.range));
        markdown.appendCodeblock(text.length > 240 ? text.slice(0, 240) + "…" : text, "islang");
    }
    if (probe?.flags & probeFlags.missingField)
        markdown.appendText("Field unavailable in a checked subject.");
    const contents = [markdown];
    if (entity && info?.patternRole) {
        const spelling = document.getText(range(document, state, selection));
        contents.push(describe(entity, occurrence.target, spelling,
            bindingSources[occurrence.bindingSource], context, false));
    }
    return new vscode.Hover(contents, range(document, state, selection));
}

function hover(document, position, state) {
    const config = vscode.workspace.getConfiguration("islang.hover", document.uri);
    const detailed = config.get("detail", "detailed") === "detailed";
    const matching = occurrencesAt(document, position, state).filter(item => !item.instantiated);
    const operator = operatorAt(document, position, state);
    if (operator && operator.node.kind !== "pattern") {
        return hoverOperator(document, state, operator, matching, config, detailed);
    }
    const first = matching[0];
    const hint = declaredAt(document, position, state);
    const context = { document, state, config, detailed };
    if (hint?.entity.guarantee || hint?.entity.requirement) {
        return hoverRequirement(document, state, hint);
    }
    const probe = (!first || !isName(first)) && probeAt(document, position, state);
    if (hint?.entity.patternRole)
        return hoverPattern(document, state, undefined, hint, first && isName(first) ? first : undefined,
            probe, context);
    if (probe) {
        const markdown = new vscode.MarkdownString();
        markdown.appendText(probe.flags & probeFlags.missingMember
            ? "Member unavailable. This concept requirement evaluated to false."
            : "This part of the concept was not checked because an earlier check failed.");
        return new vscode.Hover(markdown, range(document, state, probe.range));
    }
    if ((!first || !isName(first)) && hint?.entity.declaration) {
        return hoverDeclared(document, state, hint, config, detailed);
    }
    if (!first || !isName(first)) {
        const pattern = patternAt(document, position, state);
        if (pattern)
            return hoverPattern(document, state, pattern, undefined, first, undefined, context);
    }
    if (!first) {
        return undefined;
    }

    const { entities, bindingSources } = state.report.semantics;
    const targets = matching.filter(item =>
        item.length === first.length && isName(item) === isName(first));
    const ids = new Map(targets.map(item => [item.target, item.bindingSource]));
    const location = range(document, state, first.range);
    const spelling = isName(first) ? referenceSpelling(document, state, first) : "";
    const contents = [...ids].slice(0, detailed ? 6 : 1)
        .map(([id, binding]) => describe(entities[id], id, spelling, bindingSources[binding],
            context, first.role === "binding" || first.role === "definition"));
    if (ids.size > contents.length) {
        const more = new vscode.MarkdownString();
        more.appendText((ids.size - contents.length) + " more entities at this source position.");
        contents.push(more);
    }
    if (detailed && isName(first) && config.get("showEnclosingExpression", true)) {
        const enclosing = matching.find(item => item.role === "expression" &&
            item.length > first.length && !ids.has(item.target) && entities[item.target].kind === "expr");
        if (enclosing) {
            const expression = new vscode.MarkdownString();
            expression.appendText("expr #" + enclosing.target);
            const entity = entities[enclosing.target];
            const shown = config.get("showDefinition", true) &&
                appendExpressionPreview(expression, entity, document, state, entity.valueType);
            if (!shown) {
                const source = document.getText(range(document, state, enclosing.range));
                expression.appendCodeblock(annotated(source, entity.valueType, true), "islang");
            }
            appendPrimitive(expression, state, enclosing.range);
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
    const hint = declaredAt(document, position, state);
    if (hint?.entity.guarantee)
        add(hint.range, hint.entity.guarantee.declaration, false);
    if (hint?.role === "reference" && hint.entity.declaration) {
        add(hint.range, { range: hint.entity.declaration }, false);
        return [...found.values()];
    }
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
    return [...found.values()];
}

module.exports = { range, sourceLocation, hover, definitions, appendDefinition, isName, indexOperators, probeFlags };
