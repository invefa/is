"use strict";

const { documentOffsets } = require("./positions");
const probeFlags = { checked: 1, skipped: 2, missingMember: 4, missingField: 8 };

function isName(occurrence) {
    return occurrence.role !== "expression" && occurrence.role !== "definition";
}

function sourceOccurrences(occurrences) {
    // Source-level resolutions take precedence over observations at a form application.
    const key = item => item.range.join(":") + ":" + isName(item);
    const direct = new Set(occurrences.filter(item => !item.instantiated).map(key));
    return occurrences.filter(item => !item.instantiated || !direct.has(key(item)));
}

function indexOperators(state) {
    if (state.syntaxOperators) return;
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
    state.sourceOccurrences = sourceOccurrences(state.report.semantics?.occurrences ?? []);
}

module.exports = { isName, indexOperators, probeFlags };
