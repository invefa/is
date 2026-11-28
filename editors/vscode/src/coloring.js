"use strict";

// Offsets in the cache are UTF-16 offsets in the current document version.
// VS Code describes all edits in an event in the previous document's coordinates.
function translateTokens(tokens, changes) {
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
    return result;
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
