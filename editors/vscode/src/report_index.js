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
    let latestEnd = 0;
    state.occurrenceRanges = state.sourceOccurrences.map(occurrence => {
        const [start, end] = documentOffsets(state.offsets, occurrence.range);
        latestEnd = Math.max(latestEnd, end);
        return { occurrence, start, end, latestEnd };
    });
    state.overloads = new Map((state.report.semantics?.overloadCalls ?? [])
        .map(site => [site.range.join(":"), site.choices]));
    state.fnFormCalls = new Set((state.report.semantics?.fnFormCalls ?? []).map(span => span.join(":")));
    state.formCallsByCallee = new Map();
    state.formCallsByRange = new Map();
    for (const call of state.report.semantics?.formApplications ?? []) {
        for (const [index, span] of [[state.formCallsByCallee, call.callee], [state.formCallsByRange, call.range]]) {
            const key = span.join(":");
            if (!index.has(key)) index.set(key, []);
            index.get(key).push(call);
        }
    }
    state.overloadRanges = (state.report.semantics?.overloadCalls ?? []).map(site => {
        const [start, end] = documentOffsets(state.offsets, site.range);
        return { ...site, start, end };
    });
}

function overloadAt(state, span) {
    return state.overloads.get(span.join(":"));
}

function overloadAtOffset(state, offset) {
    let left = 0;
    let right = state.overloadRanges.length;
    while (left < right) {
        const middle = (left + right) >>> 1;
        if (state.overloadRanges[middle].start <= offset) left = middle + 1;
        else right = middle;
    }
    const site = state.overloadRanges[left - 1];
    return site && offset < site.end ? site : undefined;
}

function occurrencesAtOffset(state, offset) {
    const ranges = state.occurrenceRanges;
    let left = 0;
    let right = ranges.length;
    while (left < right) {
        const middle = (left + right) >>> 1;
        if (ranges[middle].latestEnd <= offset) left = middle + 1;
        else right = middle;
    }
    const matches = [];
    for (let i = left; i < ranges.length && ranges[i].start <= offset; ++i) {
        const { occurrence, start, end } = ranges[i];
        if (offset < end) matches.push({ ...occurrence, length: end - start });
    }
    return matches.sort((a, b) => a.length - b.length || Number(isName(b)) - Number(isName(a)));
}

function overloadName(entity, spelling) {
    return entity?.bindingName ?? (/^[\p{XID_Start}_][\p{XID_Continue}_]*$/u.test(spelling) ? spelling : "");
}

function overloadLines(entities, symbolIds, selectedIds, signature) {
    const selected = new Set(selectedIds);
    const candidates = new Set(symbolIds.flatMap(id => (entities[id]?.links ?? [])
        .filter(link => link.name === "candidate").map(link => link.target)));
    return [...selected, ...[...candidates].filter(id => !selected.has(id))]
        .map(id => (selected.has(id) ? "Selected: " : "Candidate: ") + signature(entities[id]));
}

module.exports = { isName, indexOperators, probeFlags, overloadAt, overloadAtOffset, overloadName, overloadLines, occurrencesAtOffset };
