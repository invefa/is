"use strict";

const { spawn } = require("node:child_process");
const { constants, setPriority } = require("node:os");

const maxReportSize = 24 * 1024 * 1024;
const timeoutMs = 5000;

function spawnAnalysis(executable, args) {
    const child = spawn(executable, args, {
        shell: false, windowsHide: true, stdio: ["pipe", "pipe", "pipe"],
    });
    if (child.pid !== undefined) {
        try {
            setPriority(child.pid, constants.priority.PRIORITY_BELOW_NORMAL);
        } catch {
            // Analysis remains available if the OS refuses the change or the child exits.
        }
    }
    return child;
}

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

function inputFrame(source, overlays) {
    const frames = overlays.flatMap(({ path, text }) => {
        const name = Buffer.from(path, "utf8");
        const contents = Buffer.from(text, "utf8");
        return [Buffer.from(`${name.length} ${contents.length}\n`), name, contents];
    });
    return Buffer.concat([...frames, Buffer.from("\n"), Buffer.from(source, "utf8")]);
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
        const child = spawnAnalysis(executable, args);
        const chunks = [];
        let size = 0;
        let stderr = "";
        let stopped = false;
        let failure;

        const timer = setTimeout(() => stop(new Error("isc analysis timed out.")), timeoutMs);
        const cancel = () => stop();
        signal.addEventListener("abort", cancel, { once: true });

        function stop(error) {
            if (stopped) return;
            stopped = true;
            failure = error;
            chunks.length = 0;
            clearTimeout(timer);
            child.kill();
        }

        child.on("error", error => {
            stop(new Error(error.code === "ENOENT"
                ? "Could not find isc. Set islang.compilerPath or build isc in the workspace."
                : "Could not start isc: " + error.message));
        });
        child.stdout.on("data", chunk => {
            if (stopped) return;
            size += chunk.length;
            if (size > maxReportSize) {
                stop(new Error("isc analysis report exceeded 24 MiB."));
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
            clearTimeout(timer);
            signal.removeEventListener("abort", cancel);
            // Keep the analysis slot occupied until the child and its pipes close.
            if (stopped) {
                if (failure) reject(failure);
                else resolve(null);
                return;
            }
            if (code !== 0) {
                const reason = exitSignal ? "signal " + exitSignal : "exit code " + code;
                reject(new Error("isc analysis failed (" + reason + "). " + stderr.trim()));
                return;
            }
            try {
                resolve(parseReport(Buffer.concat(chunks).toString("utf8")));
            } catch (error) {
                reject(new Error("Could not read the isc analysis report: " + error.message));
            }
        });

        if (sourcePath && overlays.length) {
            child.stdin.end(inputFrame(source, overlays));
        } else {
            child.stdin.end(source, "utf8");
        }
    });
}

module.exports = { analyze, spawnAnalysis, inputFrame, parseReport, maxReportSize, timeoutMs };
