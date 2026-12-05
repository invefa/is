"use strict";

const { spawn } = require("node:child_process");
const { analyze, inputFrame, parseReport, maxReportSize, timeoutMs } = require("./compiler");
const idleMs = 45_000;

class Worker {
    constructor(executable) {
        this.executable = executable;
        this.chunks = [];
        this.bytes = 0;
        this.child = spawn(executable, ["--analysis-server"], {
            windowsHide: true, stdio: ["pipe", "pipe", "pipe"],
        });
        this.closed = new Promise(resolve => this.child.once("close", () => {
            this.exited = true;
            const waiting = this.waiting;
            this.waiting = undefined;
            waiting?.reject(this.failure ?? new Error("isc analysis server exited."));
            resolve();
        }));
        this.child.on("error", error => this.stop(error));
        this.child.stdin.on("error", error => this.stop(error));
        this.child.stderr.resume();
        this.child.stdout.on("data", chunk => this.receive(chunk));
        this.hello = this.read().then(line => {
            if (line !== "islang-analysis 1") throw new Error("Unsupported isc analysis server.");
            this.supported = true;
        });
    }

    read() {
        if (this.exited)
            return Promise.reject(this.failure ?? new Error("isc analysis server exited."));
        return new Promise((resolve, reject) => {
            this.waiting = { resolve, reject };
        });
    }

    receive(chunk) {
        if (this.stopping) return;
        const newline = chunk.indexOf(10);
        const end = newline === -1 ? chunk.length : newline;
        this.bytes += end;
        if (this.bytes > maxReportSize) {
            this.stop(new Error("isc analysis report exceeded 24 MiB."));
            return;
        }
        this.chunks.push(chunk.subarray(0, end));
        if (newline === -1) return;
        if (!this.waiting || newline + 1 !== chunk.length) {
            this.stop(new Error("Invalid isc analysis response frame."));
            return;
        }
        const line = Buffer.concat(this.chunks, this.bytes).toString("utf8");
        this.chunks.length = 0;
        this.bytes = 0;
        const { resolve } = this.waiting;
        this.waiting = undefined;
        resolve(line);
    }

    stop(error) {
        if (this.stopping) return;
        this.stopping = true;
        this.failure = error;
        this.chunks.length = 0;
        this.child.kill();
    }

    async request(frame, signal) {
        const cancel = () => this.stop();
        signal.addEventListener("abort", cancel, { once: true });
        const timer = setTimeout(() => this.stop(new Error("isc analysis timed out.")), timeoutMs);
        try {
            if (signal.aborted) cancel();
            await this.hello;
            if (signal.aborted) {
                await this.closed;
                return null;
            }
            const pending = this.read();
            this.child.stdin.write(frame);
            const line = await pending;
            return line === "null" ? null : parseReport(line);
        } catch (error) {
            this.stop(error);
            await this.closed;
            if (!signal.aborted) throw error;
            return null;
        } finally {
            clearTimeout(timer);
            signal.removeEventListener("abort", cancel);
        }
    }
}

class CompilerSession {
    constructor() {
        this.snapshots = new WeakMap();
        this.legacy = new Set();
    }

    async read(executable, source, signal, sourcePath, overlays, detail = false) {
        if (signal.aborted) return null;
        clearTimeout(this.idle);
        if (this.legacy.has(executable)) return analyze(executable, source, signal, sourcePath, overlays);
        if (this.worker?.executable !== executable || this.worker.exited) {
            await this.dispose();
            if (signal.aborted) return null;
            this.worker = new Worker(executable);
        }
        const worker = this.worker;
        try {
            if (detail?.snapshot && this.snapshots.get(detail) === worker) {
                const report = await worker.request(Buffer.from(`inspect ${detail.snapshot}\n`), signal);
                if (report || signal.aborted) return report;
            }
            const path = Buffer.from(sourcePath ?? "", "utf8");
            const payload = inputFrame(source, sourcePath ? overlays : []);
            const command = detail ? "probe" : "edit";
            const frame = Buffer.concat([Buffer.from(`${command} ${path.length} ${payload.length}\n`), path, payload]);
            const report = await worker.request(frame, signal);
            if (report?.editor) this.snapshots.set(report, worker);
            return report;
        } catch (error) {
            if (worker.supported || error.message.includes("timed out")) throw error;
            this.legacy.add(executable);
            return analyze(executable, source, signal, sourcePath, overlays);
        } finally {
            if (worker.stopping && this.worker === worker) this.worker = undefined;
            if (this.worker === worker)
                this.idle = setTimeout(() => void this.dispose(), idleMs).unref();
        }
    }

    dispose() {
        clearTimeout(this.idle);
        const worker = this.worker;
        this.worker = undefined;
        if (worker) {
            worker.stop();
            this.closing = worker.closed;
        }
        return this.closing;
    }

    reset() {
        this.legacy.clear();
        return this.dispose();
    }
}

module.exports = { CompilerSession };
