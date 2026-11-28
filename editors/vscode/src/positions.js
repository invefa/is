"use strict";

// isc uses UTF-8 byte offsets. VS Code indexes its document in UTF-16.
function utf8Offsets(text) {
    const offsets = new Uint32Array(Buffer.byteLength(text, "utf8") + 1);
    let byte = 0;
    let index = 0;
    for (const character of text) {
        const width = Buffer.byteLength(character, "utf8");
        offsets.fill(index, byte, byte + width);
        byte += width;
        index += character.length;
    }
    offsets[byte] = text.length;
    return offsets;
}

function documentOffsets(offsets, [begin, end]) {
    const last = offsets.length - 1;
    return [offsets[Math.min(begin, last)], offsets[Math.min(end, last)]];
}

module.exports = { utf8Offsets, documentOffsets };
