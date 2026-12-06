"use strict";

const { documentOffsets, utf8Offsets } = require("../vscode/src/positions");

class Text {
    constructor(value) {
        this.value = value;
        this.lines = [0];
        for (const match of value.matchAll(/\r\n|\r|\n/g))
            this.lines.push(match.index + match[0].length);
    }

    position(offset) {
        let first = 0;
        let last = this.lines.length;
        while (first + 1 < last) {
            const middle = (first + last) >>> 1;
            if (this.lines[middle] <= offset) first = middle;
            else last = middle;
        }
        return { line: first, character: offset - this.lines[first] };
    }

    offset({ line, character }) {
        if (!Number.isInteger(line) || !Number.isInteger(character) || line < 0 || character < 0)
            throw new Error("Invalid text position");
        if (line >= this.lines.length) return this.value.length;
        const start = this.lines[line];
        let end = this.lines[line + 1] ?? this.value.length;
        while (end > start && /[\r\n]/.test(this.value[end - 1])) --end;
        return Math.min(start + character, end);
    }

    offsets(span) {
        this.bytes ??= utf8Offsets(this.value);
        return documentOffsets(this.bytes, span);
    }

    range(span) {
        const [start, end] = this.offsets(span);
        return { start: this.position(start), end: this.position(end) };
    }

    change(changes) {
        let document = this;
        for (const change of changes) {
            if (typeof change.text !== "string") throw new Error("Invalid text change");
            if (!change.range) {
                document = new Text(change.text);
                continue;
            }
            const start = document.offset(change.range.start);
            const end = document.offset(change.range.end);
            if (start > end) throw new Error("Invalid change range");
            document = new Text(document.value.slice(0, start) + change.text + document.value.slice(end));
        }
        return document;
    }
}

module.exports = { Text };
