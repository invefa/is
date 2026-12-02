"use strict";

// Offsets in the cache are UTF-16 offsets in the current document version.
// VS Code describes all edits in an event in the previous document's coordinates.
function translateTokens(tokens, changes, before, after) {
    const affected = [];
    if (before !== undefined) {
        let shift = 0;
        for (const { rangeOffset, rangeLength, text } of [...changes]
            .sort((a, b) => a.rangeOffset - b.rangeOffset)) {
            const start = rangeOffset + shift;
            const begin = start === 0 ? 0 : after.lastIndexOf("\n", start - 1) + 1;
            const lineEnd = after.indexOf("\n", start + text.length);
            const end = lineEnd < 0 ? after.length : lineEnd;
            const oldStart = rangeOffset === 0 ? 0 : before.lastIndexOf("\n", rangeOffset - 1) + 1;
            const oldLineEnd = before.indexOf("\n", rangeOffset + rangeLength);
            const oldLines = before.slice(oldStart, oldLineEnd < 0 ? before.length : oldLineEnd);
            const newLines = after.slice(begin, end);
            const blockDelimiter = /\/\*|\*\//;
            const changesComment = blockDelimiter.test(oldLines) || blockDelimiter.test(newLines);
            affected.push([begin, changesComment ? after.length : end]);
            shift += text.length - rangeLength;
        }
    }
    let result = tokens;
    for (const { rangeOffset, rangeLength, text } of [...changes]
        .sort((a, b) => b.rangeOffset - a.rangeOffset)) {
        const end = rangeOffset + rangeLength;
        const delta = text.length - rangeLength;
        const insertion = rangeLength === 0;
        result = result.flatMap(token => {
            if (token.end < rangeOffset || (!insertion && token.end === rangeOffset)) {
                return [token];
            }
            if (token.start > end || (!insertion && token.start === end)) {
                return [{ ...token, start: token.start + delta, end: token.end + delta }];
            }
            return [];
        });
    }
    return result.filter(token => !affected.some(([begin, end]) =>
        token.start < end && token.end > begin));
}

function mergeTokens(current, previous) {
    let index = 0;
    const retained = previous.filter(token => {
        while (index < current.length && current[index].end <= token.start) {
            index++;
        }
        return index === current.length || token.end <= current[index].start;
    });
    return [...current, ...retained].sort((a, b) => a.start - b.start);
}

module.exports = { mergeTokens, translateTokens };
