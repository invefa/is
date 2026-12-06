"use strict";

const maxHeaderBytes = 8192;
const maxMessageBytes = 8 * 1024 * 1024;

function serve(input, output, receive, fail) {
    let header = Buffer.alloc(0);
    let body;
    let filled = 0;
    input.on("data", chunk => {
        try {
            while (chunk.length !== 0) {
                if (!body) {
                    // Only coalesce the bounded header. The body may arrive in many chunks.
                    const size = Math.min(chunk.length, maxHeaderBytes - header.length);
                    const joined = Buffer.concat([header, chunk.subarray(0, size)]);
                    const boundary = joined.indexOf("\r\n\r\n");
                    if (boundary === -1) {
                        if (joined.length === maxHeaderBytes) throw new Error("LSP header is too large");
                        header = joined;
                        return;
                    }
                    const fields = joined.toString("ascii", 0, boundary).split("\r\n");
                    const lengths = fields.map(field => /^Content-Length:\s*([0-9]+)\s*$/i.exec(field))
                        .filter(Boolean);
                    const length = lengths.length === 1 ? Number(lengths[0][1]) : 0;
                    if (!Number.isSafeInteger(length) || length < 1 || length > maxMessageBytes)
                        throw new Error("Invalid LSP Content-Length");
                    chunk = chunk.subarray(boundary + 4 - header.length);
                    header = Buffer.alloc(0);
                    body = Buffer.allocUnsafe(length);
                    filled = 0;
                }
                const size = Math.min(body.length - filled, chunk.length);
                chunk.copy(body, filled, 0, size);
                chunk = chunk.subarray(size);
                filled += size;
                if (filled === body.length) {
                    let message;
                    try {
                        message = JSON.parse(body.toString("utf8"));
                    } catch {
                        send({ id: null, error: { code: -32700, message: "Invalid JSON" } });
                    }
                    body = undefined;
                    if (message !== undefined) receive(message);
                }
            }
        } catch (error) {
            input.pause();
            fail(error);
        }
    });

    function send(message) {
        const body = Buffer.from(JSON.stringify({ jsonrpc: "2.0", ...message }), "utf8");
        output.write(`Content-Length: ${body.length}\r\n\r\n`);
        output.write(body);
    }
    return send;
}

module.exports = { serve };
