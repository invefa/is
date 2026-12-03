"use strict";

const { spawn } = require("node:child_process");

const maxReportSize = 24 * 1024 * 1024;
const timeoutMs = 5000;

function parseReport(json) {
    const report = JSON.parse(json);
    if (!report || report.version !== 4 || !Array.isArray(report.diagnostics) ||
        !(report.syntax === null || Array.isArray(report.syntax?.nodes)) ||
        !(report.semantics === null || (Array.isArray(report.semantics?.entities) &&
            Array.isArray(report.semantics.occurrences) && Array.isArray(report.semantics.bindings) &&
            report.semantics.bindingSources && typeof report.semantics.bindingSources === "object"))) {
        throw new Error("isc returned an incompatible analysis report. Rebuild isc or clear islang.compilerPath to use the bundled compiler.");
    }
    return report;
}

function analyze(executable, source, signal, sourcePath, overlays = []) {
    if (signal.aborted) {
        return Promise.resolve(null);
    }
    return new Promise((resolve, reject) => {
        const args = ["--analyze"];
        if (sourcePath) {
            args.push("--source-path", sourcePath);
        }
        if (sourcePath && overlays.length) {
            args.push("--overlay-stdin");
        }
        args.push("-");
        const child = spawn(executable, args, {
            shell: false,
            windowsHide: true,
            stdio: ["pipe", "pipe", "pipe"],
        });
        const chunks = [];
        let size = 0;
        let stderr = "";
        let complete = false;

        const timer = setTimeout(() => {
            finish(new Error("isc analysis timed out."));
            child.kill();
        }, timeoutMs);
        const cancel = () => {
            finish(null, null);
            child.kill();
        };
        signal.addEventListener("abort", cancel, { once: true });

        function finish(error, report) {
            if (complete) {
                return;
            }
            complete = true;
            clearTimeout(timer);
            signal.removeEventListener("abort", cancel);
            if (error) {
                reject(error);
            } else {
                resolve(report);
            }
        }

        child.on("error", error => {
            finish(new Error(error.code === "ENOENT"
                ? "Could not find isc. Set islang.compilerPath or build isc in the workspace."
                : "Could not start isc: " + error.message));
        });
        child.stdout.on("data", chunk => {
            size += chunk.length;
            if (size > maxReportSize) {
                finish(new Error("isc analysis report exceeded 24 MiB."));
                child.kill();
                return;
            }
            chunks.push(chunk);
        });
        child.stderr.setEncoding("utf8");
        child.stderr.on("data", chunk => {
            stderr = (stderr + chunk).slice(0, 2048);
        });
        child.stdin.on("error", () => {
            // Process exit reports the reason if isc closed stdin early.
        });
        child.on("close", (code, exitSignal) => {
            if (complete) {
                return;
            }
            if (code !== 0) {
                const reason = exitSignal ? "signal " + exitSignal : "exit code " + code;
                finish(new Error("isc analysis failed (" + reason + "). " + stderr.trim()));
                return;
            }
            try {
                finish(null, parseReport(Buffer.concat(chunks).toString("utf8")));
            } catch (error) {
                finish(new Error("Could not read the isc analysis report: " + error.message));
            }
        });

        if (sourcePath && overlays.length) {
            const frames = overlays.flatMap(({ path, text }) => {
                const name = Buffer.from(path, "utf8");
                const contents = Buffer.from(text, "utf8");
                return [Buffer.from(`${name.length} ${contents.length}\n`), name, contents];
            });
            child.stdin.end(Buffer.concat([...frames, Buffer.from("\n"), Buffer.from(source, "utf8")]));
        } else {
            child.stdin.end(source, "utf8");
        }
    });
}

module.exports = { analyze };
