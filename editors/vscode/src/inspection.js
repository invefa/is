"use strict";

const vscode = require("vscode");
const { documentOffsets } = require("./positions");
const { signatureInfo, signatureText } = require("./signature");
const { isName, indexOperators, probeFlags, overloadAtOffset, overloadName, overloadLines, occurrencesAtOffset } = require("./report_index");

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
    ["boundary expansion", "Expand one level of components"],
    ["never type", "Type with no normal result"],
    ["dot", "Member or position selection"], ["path", "Path lookup"],
    ["call", "Function call"], ["form application", "Form application"],
    ["subscript", "Array subscript"], ["slice", "Array slice"],
    ["slice type", "Slice type"], ["pointer type", "Pointer type"],
    ["address", "Take a read-only address"], ["mutable address", "Take a mutable address"],
    ["dereference", "Pointer dereference"], ["array initializer", "Array construction"],
    ["initializer", "Instance construction"],
    ["const", "Compile-time evaluation"], ["constscope", "Compile-time scope"],
    ["group", "Expression grouping"], ["unit", "Unit"], ["tuple", "Tuple construction"], ["pack", "Pack construction"],
    ["type", "Nominal type construction"], ["sum", "Sum type construction"], ["assignment", "Assignment"],
    ["unary", "Unary operation"], ["update", "Region update"],
    ["scoped binding", "Single-statement scope"],
    ["if", "Conditional expression"], ["match", "Pattern match"], ["while", "Conditional loop"], ["loop", "Loop"],
    ["return", "Return from a function"], ["done", "Finish the enclosing scope"],
    ["defer", "Run an expression on exit from the current scope"],
    ["break", "Exit the loop"], ["continue", "Continue the loop"],
    ["fn", "Function body"], ["form", "Form body"], ["form body", "Form body"],
    ["scope", "Scope"], ["redirect scope", "Expand captured scope"],
    ["lexical input", "Lexical argument"], ["lexical token", "Literal lexical token"],
    ["highlight category", "Highlight category"],
    ["binding", "Name binding"], ["computed binding", "Computed name binding"],
    ["export", "Exported binding"], ["region", "Region initialization"],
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

function occurrencesAt(document, position, state) {
    return occurrencesAtOffset(state, document.offsetAt(position));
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

function section(markdown, label) {
    markdown.appendMarkdown("\n\n**");
    markdown.appendText(label);
    markdown.appendMarkdown("**");
}

function sourceCode(markdown, code, dedent = true) {
    if (!code?.trim()) return;
    const lines = code.trimEnd().split(/\r?\n/);
    const shown = lines.slice(0, 12);
    const indent = shown.slice(1).reduce((width, line) =>
        line.trim() ? Math.min(width, line.match(/^\s*/)[0].length) : width, Infinity);
    const relative = dedent ? shown.map((line, index) => index && Number.isFinite(indent)
        ? line.slice(indent) : line.trimStart()) : shown;
    if (lines.length > shown.length) relative.push("…");
    markdown.appendCodeblock(relative.join("\n"), "islang");
}

function appendDefinition(markdown, definition, primary) {
    const text = definition?.preview ?? definition?.text;
    if (!text || text.trim() === primary?.trim()) return;
    section(markdown, "Source");
    sourceCode(markdown, text + (!definition.preview && definition.truncated ? "\n…" : ""));
}

function displaySignature(signature, spelling) {
    const single = signatureText(signature, spelling);
    if (single.length <= 88 || signature.parameters.length === 0) return single;
    const head = signature.keyword + (spelling ? " " + spelling : "") + signature.open;
    const lines = signature.parameters.map((parameter, i, all) =>
        "    " + parameter.text + (all[i + 1]?.separator ?? ""));
    return [head, ...lines, signature.close + (signature.result ? ": " + signature.result : "")].join("\n");
}

function annotated(source, type, whole = false) {
    const text = source?.trim();
    if (!text || !type) return text || type;
    return (whole ? "(" + text + ")" : text) + ": " + type;
}

function appendConstant(markdown, entity) {
    if (entity.constant === undefined) return;
    const materialized = entity.constexpr || entity.kind === "literal";
    section(markdown, materialized ? "Value" : "Comptime evaluation");
    sourceCode(markdown, (materialized ? "const " : "") + entity.constant);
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
    sourceCode(markdown, type ? annotated(text, type, true) : text, false);

    if (preview.references.length) {
        const links = preview.references.map(reference => {
            const { uri, range: selection } = sourceLocation(document, state, reference);
            const position = point => (point.line + 1) + "," + (point.character + 1);
            const fragment = "L" + position(selection.start) + "-L" + position(selection.end);
            const args = encodeURIComponent(JSON.stringify([uri.with({ fragment })]));
            return "[" + reference.name + "](command:vscode.open?" + args + ")";
        });
        markdown.isTrusted = { enabledCommands: ["vscode.open"] };
        section(markdown, "Region references");
        markdown.appendMarkdown("\n\n" + links.join(", "));
    }
    return true;
}

function describe(entity, id, spelling, definition, context, definitionHere, expression) {
    const { document, state, config, detailed, instantiated } = context;
    const result = new vscode.MarkdownString();
    const typeLabels = {
        base: "base type", basetype: "base type", unit: "unit type", type: "nominal type", struct: "struct type",
        enum: "enum type", union: "union type", sum: "sum type", sumtype: "sum type", tuple: "tuple type",
        array: "array type", slice: "slice type", pointer: "pointer type", fntype: "fn type",
    };
    let label = entity.projection === "length" ? "Length member" : typeLabels[entity.kind] ?? entity.kind;
    if (entity.kind === "type") {
        let underlying = entity;
        const visited = new Set();
        while (underlying?.kind === "type") {
            const next = underlying.links?.find(link => link.name === "underlying")?.target;
            if (next === undefined || visited.has(next)) break;
            visited.add(next);
            underlying = state.report.semantics?.entities?.[next];
        }
        const base = typeLabels[underlying?.kind];
        if (underlying?.kind !== "type" && base) label = "nominal " + base;
    }
    if (entity.kind === "form" && entity.nonHygienic) label = "Non-hygienic form";
    section(result, detailed && !instantiated ? label + " #" + id : label);
    if (entity.product) {
        const { kind, order } = entity.product;
        result.appendText(" · " + kind + (order === 1 ? " form" : " " + order + "-form"));
    }
    const showDefinition = detailed && config.get("showDefinition", true);
    const preview = showDefinition ? definition ?? entity.definition : undefined;
    const signature = signatureInfo(entity, preview?.preview ? preview : entity.definition);
    if (signature) {
        sourceCode(result, displaySignature(signature, spelling), false);
        if (!signature.result && entity.kind === "form")
            result.appendText("Result kind determined at application.");
    } else {
        const type = entity.valueType ?? (entity.kind === "enum variant" ? entity.detail : undefined);
        const composite = ["struct", "enum", "union", "space"].includes(entity.kind) && spelling &&
            /^\d+\s/.test(entity.detail ?? "");
        if (composite) result.appendText(" · " + entity.detail);
        const captures = entity.kind === "pattern" && entity.detail?.startsWith("Captures ")
            ? entity.detail.slice("Captures ".length) : undefined;
        const primary = composite ? entity.kind + " " + spelling :
            type ? annotated(spelling, type, expression) : (captures ? spelling : entity.detail || spelling);
        const namedPreview = !expression && spelling && showDefinition && entity.expressionPreview;
        if (namedPreview) {
            sourceCode(result, primary);
            section(result, "Bound expression");
        }
        const shown = showDefinition && appendExpressionPreview(result, entity, document, state,
            namedPreview ? undefined : type);
        if (!shown && !namedPreview) sourceCode(result, primary);
        if (captures) {
            section(result, "Captures");
            sourceCode(result, captures);
        }
        if (!expression || spelling.trim() !== entity.constant)
            appendConstant(result, entity);
        if (!shown && (!definitionHere || entity.kind === "pattern"))
            appendDefinition(result, preview, primary);
    }
    if (detailed && entity.ownerType && config.get("showOwnerType", true)) {
        section(result, "Owner");
        const owner = entity.ownerType;
        sourceCode(result, /^(struct|union|enum) #/.test(owner) ? owner : "type " + owner);
    }
    return result;
}

function referenceSpelling(document, state, occurrence) {
    const [start, end] = occurrence.range;
    const qualified = (state.report.syntax?.nodes ?? []).find(node =>
        node.kind === "path" && node.range[0] < start && node.range[1] === end);
    return document.getText(range(document, state, qualified?.range ?? occurrence.range));
}

function appendPrimitive(markdown, state, span, original) {
    const item = (state.report.semantics?.primitives ?? []).find(candidate =>
        candidate.range[0] === span[0] && candidate.range[1] === span[1]);
    if (item && item.text.trim() !== original?.trim()) {
        section(markdown, "isprim");
        sourceCode(markdown, item.text);
    }
}

function formCalls(state, span) {
    return state.formCallsByRange.get(span.join(":")) ?? [];
}

function formCallsAt(document, position, state) {
    const offset = document.offsetAt(position);
    const candidates = (state.report.semantics?.formApplications ?? []).filter(call => {
        const [start, end] = documentOffsets(state.offsets, call.callee);
        return start <= offset && offset < end;
    });
    const closest = candidates.reduce((best, call) =>
        !best || call.range[1] - call.range[0] < best.range[1] - best.range[0] ? call : best, undefined);
    return closest ? formCalls(state, closest.range) : [];
}

function describeFormCalls(calls, context) {
    const entities = context.state.report.semantics.entities;
    const distinct = new Map();
    for (const call of calls) {
        const result = entities[call.result];
        const key = JSON.stringify([result && entityShape(result), result?.detail, result?.constant,
            call.nonHygienic, call.transfersControl, call.published, call.statements]);
        distinct.set(key, call);
    }
    const contents = [];
    for (const call of [...distinct.values()].slice(0, context.detailed ? 6 : 1)) {
        const markdown = new vscode.MarkdownString();
        section(markdown, call.nonHygienic ? "Non-hygienic form application" : "Form application");
        if (call.published.length) {
            markdown.appendMarkdown("\n\n");
            markdown.appendText("Introduces " + call.published.join(", ") + ".");
        }
        if (call.statements) {
            markdown.appendMarkdown("\n\n");
            markdown.appendText("Injects " + call.statements +
                (call.statements === 1 ? " statement." : " statements."));
        }
        if (call.transfersControl) {
            markdown.appendMarkdown("\n\n");
            markdown.appendText("Transfers control to the caller.");
        }
        contents.push(markdown);
        const entity = entities[call.result];
        if (entity) {
            section(markdown, "Result");
            const result = describe(entity, call.result, "", undefined,
                { ...context, instantiated: true }, false, true);
            contents.push(result);
        }
    }
    return contents;
}

function hoverOperator(document, state, entry, matching, config, detailed) {
    const location = range(document, state, entry.span);
    const spelling = document.getText(location);
    const { node } = entry;
    const result = new vscode.MarkdownString();
    const reversed = node.kind === "form application" ? "Reversed form application" :
        "Reversed " + (operatorKinds.get(node.kind) ?? "operator").toLowerCase();
    const colon = node.kind === "assignment" ? "Field initialization" : "Constraint";
    const operation = spelling === "->" ? "Wrapper call" : spelling === "^" ? reversed :
        spelling === ":" ? colon :
        node.kind === "concept" && spelling === "=>" ? "Fit requirement" :
        node.kind === "concept" && spelling === "<=>" ? "Exact requirement" :
        node.kind === "pattern" &&
            ["Sum type pattern", "Pattern category", "Constructor pattern",
                "Place pattern", "Writable place pattern"].includes(node.label) ? node.label :
        node.kind === "binary" ? binaryOperators.get(node.label) : operatorKinds.get(node.kind);
    section(result, node.kind === "form" && spelling === "!" ? "Non-hygienic form" : operation ?? "Operator");
    const applications = formCalls(state, node.range);
    if (applications.length) {
        const source = document.getText(range(document, state, node.range));
        sourceCode(result, source);
        if (detailed) appendPrimitive(result, state, node.range, source);
        return new vscode.Hover([result, ...describeFormCalls(applications, { document, state, config, detailed })],
            location);
    }
    const targetRange = ["binding", "export"].includes(node.kind) ? node.selection : node.range;
    const targets = (node.selection ? state.sourceOccurrences : matching).filter(item =>
        item.range[0] === targetRange[0] && item.range[1] === targetRange[1] &&
        (!node.selection || item.role === "binding"));
    const entities = state.report.semantics?.entities;
    const shapes = new Set(targets.map(({ target }) => entityShape(entities[target])));
    const occurrence = shapes.size === 1 ? targets[0] : undefined;
    const entity = occurrence && entities[occurrence.target];
    const type = entity?.valueType ?? (node.kind === "binary" && comparisons.has(node.label) ?
        "bool" : undefined);
    if (["scope", "constscope", "form body", "lexical input"].includes(node.kind) && "{}$".includes(spelling)) {
        const braces = node.kind === "lexical input" ? "${ … }" :
            node.kind === "constscope" ? "const { … }" : "{ … }";
        sourceCode(result, annotated(braces, type));
        return new vscode.Hover(result, location);
    }
    const source = document.getText(range(document, state, node.range));
    if (node.kind === "highlight category") {
        sourceCode(result, "#[highlight(" + spelling + ")]");
        result.appendText("Uses this theme category for the matched token.");
        return new vscode.Hover(result, location);
    }
    if (node.kind === "lexical token") {
        sourceCode(result, source);
        result.appendText(node.label ? "Matches this token in the lexical argument." :
            "Passes this token without using it as a delimiter.");
        return new vscode.Hover(result, location);
    }
    if (entity && !occurrence.instantiated) {
        if (detailed) result.appendText((type ? " · Expression" : " · " + entity.kind) + " #" + occurrence.target);
    }
    if (type) {
        const shown = detailed && config.get("showDefinition", true) &&
            appendExpressionPreview(result, entity, document, state, type);
        if (!shown)
            sourceCode(result, annotated(source, type, true));
    } else if (entity && ["array", "tuple", "slice", "pointer", "type", "basetype", "sum", "sumtype", "fn", "fnproto", "fntype", "form"]
        .includes(entity.kind)) {
        sourceCode(result, entity.detail);
    } else if (!entity && detailed && source.length <= 160 && source !== spelling) {
        sourceCode(result, source);
    }
    if (detailed && entity?.constant !== undefined) {
        appendConstant(result, entity);
    } else if (detailed && shapes.size > 1) {
        result.appendText("Resolved differently across form applications.");
    } else if (detailed && !entity &&
        state.formRanges.some(([begin, end]) => begin <= node.range[0] && node.range[1] <= end)) {
        result.appendText("Evaluation depends on the form application.");
    }
    if (detailed && entity && !type && config.get("showDefinition", true)) {
        appendDefinition(result, entity.definition, entity.detail || source);
    }
    if (detailed) appendPrimitive(result, state, node.range, source);
    return new vscode.Hover(result, location);
}

function hoverDeclared(document, state, hint, config, detailed) {
    const location = range(document, state, hint.range);
    const entity = hint.entity;
    const markdown = new vscode.MarkdownString();
    if (entity.kind === "kind") {
        section(markdown, "Category constraint");
        sourceCode(markdown, document.getText(location));
        markdown.appendText("Checks the " + entity.category + " category.");
    } else if (entity.parameter) {
        section(markdown, entity.captures ? "Lexical pattern parameter" : "Parameter");
        const declaration = entity.definition && document.getText(range(document, state, entity.definition));
        sourceCode(markdown, declaration || document.getText(location));
        if (entity.captures) markdown.appendText("Binds the captured entities in a space.");
    } else {
        section(markdown, entity.kind === "constexpr" ? "Compile-time expression binding" :
            entity.kind === "binding" ? "Binding in form definition" : entity.kind);
        if (detailed && entity.definition && config.get("showDefinition", true))
            sourceCode(markdown, document.getText(range(document, state, entity.definition)));
    }
    return new vscode.Hover(markdown, location);
}

function hoverRequirement(document, state, hint) {
    const location = range(document, state, hint.range);
    const info = hint.entity;
    const markdown = new vscode.MarkdownString();
    if (info.guarantee) {
        section(markdown, "Guaranteed by concept");
        const constraint = info.guarantee.constraint;
        const signature = info.kind === "fn" && /^fn\s*\(/.test(constraint);
        const relation = signature ? ":" : info.guarantee.exact ? " <=>" : " =>";
        markdown.appendCodeblock(info.path + relation + " " + constraint, "islang");
    } else {
        section(markdown, "Concept requirement");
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

function hoverPattern(document, state, node, hint, occurrence, probe) {
    const { entities = [] } = state.report.semantics ?? {};
    const info = hint?.entity;
    const selection = hint?.range ?? node.range;
    const markdown = new vscode.MarkdownString();
    const entity = occurrence && entities[occurrence.target];
    if (info?.patternRole) {
        section(markdown, info.patternRole + (entity ? " · " + entity.kind : ""));
        const name = document.getText(range(document, state, selection));
        const subpattern = document.getText(range(document, state, info.subpattern)).trim();
        let text;
        const capture = info.patternRole === "Capture" || info.patternRole === "Index capture";
        if (capture) {
            text = (subpattern || "_") + " as " + name;
        } else if (info.patternRole === "Member binding") {
            const constraint = info.constraint && document.getText(range(document, state, info.constraint));
            text = "use " + name + (constraint ? ": " + constraint : "") + " = " + subpattern + ";";
        } else {
            text = name + ": " + subpattern;
        }
        sourceCode(markdown, text);
        if (entity?.valueType && !text.includes(": " + entity.valueType)) {
            const typeLabel = info.patternRole === "Index capture" ? "Index type"
                : capture ? "Captured value" : info.patternRole === "Member binding" ? "Member type"
                    : info.patternRole === "Tuple selector" ? "Index type" : "Field type";
            section(markdown, typeLabel);
            sourceCode(markdown, annotated(name, entity.valueType));
        }
    } else {
        section(markdown, node.label ?? "Pattern");
        sourceCode(markdown, document.getText(range(document, state, node.range)));
    }
    if (probe?.flags & (probeFlags.missingField | probeFlags.missingMember)) {
        section(markdown, "Check result");
        markdown.appendMarkdown("\n\n");
        markdown.appendText(probe.flags & probeFlags.missingMember
            ? "Binding unavailable in a checked subject." : "Field unavailable in a checked subject.");
    }
    return new vscode.Hover(markdown, range(document, state, selection));
}

function entityShape(entity) {
    return JSON.stringify([entity.kind, entity.detail, entity.valueType, entity.ownerType,
        entity.constant, entity.projection]);
}

function hover(document, position, state) {
    const config = vscode.workspace.getConfiguration("islang.hover", document.uri);
    const detailed = config.get("detail", "detailed") === "detailed";
    const entities = state.report.semantics?.entities ?? [];
    const site = overloadAtOffset(state, document.offsetAt(position));
    const describeOverloads = (span, symbols, selected, implementations = []) => {
        const location = range(document, state, span);
        const spelling = document.getText(location);
        const markdown = new vscode.MarkdownString();
        section(markdown, spelling + " · symbol");
        const describeSignature = entity => {
            const signature = signatureInfo(entity);
            return signature ? signatureText(signature, overloadName(entity, spelling)) : entity?.detail ?? "";
        };
        const lines = overloadLines(entities, symbols, selected, describeSignature);
        for (const implementation of new Set(implementations.filter(id => id !== undefined)))
            lines.push("Instantiated: " + describeSignature(entities[implementation]));
        markdown.appendCodeblock(lines.join("\n"), "islang");
        return new vscode.Hover(markdown, location);
    };
    if (site)
        return describeOverloads(site.range, site.choices.map(choice => choice.symbol),
            site.choices.map(choice => choice.selected), site.choices.map(choice => choice.implementation));
    const matching = occurrencesAt(document, position, state);
    const operator = operatorAt(document, position, state);
    if (operator && operator.node.kind !== "pattern") {
        return hoverOperator(document, state, operator, matching, config, detailed);
    }
    const first = matching[0];
    const symbol = matching.find(item => item.length === first?.length && entities[item.target]?.kind === "symbol");
    if (symbol)
        return describeOverloads(symbol.range, [symbol.target], []);
    const hint = declaredAt(document, position, state);
    const context = { document, state, config, detailed };
    const applications = formCallsAt(document, position, state);
    if (hint?.entity.guarantee || hint?.entity.requirement) {
        return hoverRequirement(document, state, hint);
    }
    if (hint?.entity.kind === "kind")
        return hoverDeclared(document, state, hint, config, detailed);
    if (hint?.entity.captures || (first?.instantiated &&
        (hint?.role === "parameter" || hint?.entity.kind === "constexpr")))
        return hoverDeclared(document, state, hint, config, detailed);
    const probe = (!first || !isName(first)) && probeAt(document, position, state);
    if (hint?.entity.patternRole)
        return hoverPattern(document, state, undefined, hint, first && isName(first) ? first : undefined,
            probe);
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
            return hoverPattern(document, state, pattern, undefined, first, undefined);
    }
    if (!first) {
        return applications.length
            ? new vscode.Hover(describeFormCalls(applications, context), range(document, state, applications[0].callee))
            : undefined;
    }
    if (!isName(first) && /[\r\n]/u.test(document.getText(range(document, state, first.range))))
        return undefined;

    const { bindingSources } = state.report.semantics;
    const targets = matching.filter(item =>
        item.length === first.length && isName(item) === isName(first));
    const instantiated = targets.every(item => item.instantiated);
    const distinct = new Map(targets.map(item => [instantiated ? entityShape(entities[item.target]) : item.target, item]));
    const location = range(document, state, first.range);
    const spelling = isName(first) ? referenceSpelling(document, state, first) : document.getText(location);
    const contents = [...distinct.values()].slice(0, detailed ? 6 : 1)
        .map(({ target, bindingSource }) => describe(entities[target], target, spelling, bindingSources[bindingSource],
            { ...context, instantiated }, first.role !== "reference", !isName(first)));
    if (detailed && instantiated)
        contents[0].appendText(distinct.size > 1 ? " Resolutions from form applications." :
            " Resolved at form application.");
    if (hint?.entity.kind === "lexical capture") {
        const declaration = hoverDeclared(document, state, hint, config, detailed);
        contents.unshift(...declaration.contents);
    }
    if (distinct.size > contents.length) {
        const more = new vscode.MarkdownString();
        more.appendText((distinct.size - contents.length) + " more entities at this source position.");
        contents.push(more);
    }
    if (detailed && isName(first) && config.get("showEnclosingExpression", true)) {
        const enclosing = matching.find(item => item.role === "expression" &&
            item.length > first.length && !targets.some(target => target.target === item.target) &&
            entities[item.target].kind === "expr");
        if (enclosing) {
            const expression = new vscode.MarkdownString();
            section(expression, "Enclosing expression");
            const source = document.getText(range(document, state, enclosing.range));
            const entity = entities[enclosing.target];
            const shown = config.get("showDefinition", true) &&
                appendExpressionPreview(expression, entity, document, state, entity.valueType);
            if (!shown) {
                sourceCode(expression, annotated(source, entity.valueType, true));
            }
            appendPrimitive(expression, state, enclosing.range, source);
            contents.push(expression);
        }
    }
    if (applications.length)
        contents.push(...describeFormCalls(applications, context));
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
