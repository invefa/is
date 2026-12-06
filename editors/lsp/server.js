#!/usr/bin/env node
"use strict";

const path = require("node:path");
const { existsSync } = require("node:fs");
const { fileURLToPath } = require("node:url");
const { CompilerSession } = require("../vscode/src/compiler_session");
const { AnalysisQueue } = require("../vscode/src/analysis_queue");
const { serve } = require("./transport");
const { Text } = require("./document");
const features = require("./features");

const sourceLimit = 1024 * 1024;
const overlayLimit = 24 * 1024 * 1024;
const debounceMs = 120;
const maxCachedReports = 4;
const methods = new Map([
    ["textDocument/hover", features.hover],
    ["textDocument/definition", features.definitions],
    ["textDocument/documentSymbol", features.symbols],
    ["textDocument/completion", features.completion],
    ["textDocument/semanticTokens/full", features.semanticTokens],
]);

function localPath(uri) {
    try {
        return fileURLToPath(uri);
    } catch {
        return undefined;
    }
}

function fileKey(file) {
    const normalized = path.normalize(file);
    return process.platform === "win32" ? normalized.toLowerCase() : normalized;
}

function modulePath(file) {
    return file && path.extname(file).toLowerCase() === ".is";
}

function compilerPath(args) {
    if (args.length) {
        if (args.length === 2 && args[0] === "--compiler" && args[1])
            return args[1];
        throw new Error("Usage: node editors/lsp/server.js [--compiler PATH]");
    }
    const executable = process.platform === "win32" ? "isc.exe" : "isc";
    for (const build of ["gcc-release", "gcc"]) {
        const candidate = path.resolve(__dirname, "../../build", build, executable);
        if (existsSync(candidate)) return candidate;
    }
    return executable;
}

class Documents {
    constructor(executable, send) {
        this.executable = executable;
        this.send = send;
        this.open = new Map();
        this.reports = new Map();
        this.compiler = new CompilerSession();
        this.queue = new AnalysisQueue();
    }

    publish(document, diagnostics) {
        this.send({ method: "textDocument/publishDiagnostics",
            params: { uri: document.uri, version: document.version, diagnostics } });
    }

    drop(document) {
        const job = document.job;
        if (job) {
            clearTimeout(job.timer);
            job.controller.abort();
            job.resolve(null);
            document.job = undefined;
        }
        this.reports.delete(document.uri);
    }

    changedModule(file) {
        if (!modulePath(file)) return;
        const key = fileKey(file);
        for (const document of this.open.values()) {
            if (document.path && fileKey(document.path) === key) continue;
            if (document.dependencies.has(key) || document.missingModule) {
                this.drop(document);
                this.schedule(document);
            } else {
                document.job?.moduleChanges.add(key);
            }
        }
    }

    put(data) {
        if (typeof data?.uri !== "string" || typeof data.text !== "string") return;
        const previous = this.open.get(data.uri);
        if (previous) this.drop(previous);
        const document = {
            uri: data.uri, version: data.version, path: localPath(data.uri),
            text: new Text(data.text), dirty: true, dependencies: new Set(),
        };
        this.open.set(document.uri, document);
        this.changedModule(document.path);
        this.schedule(document);
    }

    change(params) {
        const document = this.open.get(params.textDocument.uri);
        if (!document || params.textDocument.version <= document.version) return;
        const text = document.text.change(params.contentChanges);
        this.drop(document);
        Object.assign(document, { text, version: params.textDocument.version, dirty: true });
        this.changedModule(document.path);
        this.schedule(document);
    }

    save(uri) {
        const document = this.open.get(uri);
        if (document) document.dirty = false;
        this.changedModule(document?.path ?? localPath(uri));
    }

    close(uri) {
        const document = this.open.get(uri);
        if (!document) return;
        this.drop(document);
        this.open.delete(uri);
        this.publish(document, []);
        this.changedModule(document.path);
    }

    overlays(document) {
        const overlays = [];
        let bytes = 0;
        if (!document.path) return overlays;
        for (const dependency of this.open.values()) {
            if (dependency === document || !dependency.dirty || !modulePath(dependency.path)) continue;
            bytes += Buffer.byteLength(dependency.path) + Buffer.byteLength(dependency.text.value) + 32;
            if (bytes > overlayLimit) throw new Error("Unsaved module overlays exceed 24 MiB");
            overlays.push({ path: dependency.path, text: dependency.text.value });
        }
        return overlays;
    }

    remember(document, job) {
        this.reports.delete(document.uri);
        this.reports.set(document.uri, job);
        while (this.reports.size > maxCachedReports) {
            const oldest = this.reports.keys().next().value;
            const evicted = this.open.get(oldest);
            if (evicted) this.drop(evicted);
            else this.reports.delete(oldest);
        }
    }

    schedule(document, urgent = false) {
        let job = document.job;
        if (job) {
            if (job.report) this.remember(document, job);
            job.urgent ||= urgent;
            if (urgent && job.timer) {
                clearTimeout(job.timer);
                job.start();
            }
            return job.promise;
        }

        job = {
            controller: new AbortController(),
            moduleChanges: new Set(),
            urgent,
        };
        job.promise = new Promise(resolve => { job.resolve = resolve; });
        document.job = job;
        job.start = async () => {
            job.timer = undefined;
            try {
                const report = await this.queue.run(job.controller.signal, () => job.urgent, () => {
                    if (Buffer.byteLength(document.text.value) > sourceLimit)
                        throw new Error("isc analysis is limited to source files of 1 MiB");
                    return this.compiler.read(this.executable, document.text.value, job.controller.signal,
                        document.path, this.overlays(document));
                });
                if (!report || document.job !== job) return;
                document.dependencies = new Set(report.dependencies.map(fileKey));
                document.missingModule = report.diagnostics.some(item => item.stage === "module");
                if ([...job.moduleChanges].some(file => document.dependencies.has(file) || document.missingModule)) {
                    this.drop(document);
                    this.schedule(document);
                    return;
                }
                job.report = report;
                this.publish(document, features.diagnostics(document, report));
                this.remember(document, job);
                job.resolve(job);
            } catch (error) {
                if (document.job === job) {
                    document.job = undefined;
                    this.publish(document, [{
                        range: document.text.range([0, 0]), severity: 2, source: "islang-lsp",
                        message: error.message,
                    }]);
                }
            } finally {
                job.resolve(null);
            }
        };
        if (urgent) job.start();
        else job.timer = setTimeout(job.start, debounceMs);
        return job.promise;
    }

    async request(method, params) {
        const document = this.open.get(params?.textDocument?.uri);
        if (!document) return null;
        const job = await this.schedule(document, true);
        if (!job || document.job !== job) return null;
        return methods.get(method)(document, job, params.position);
    }

    dispose() {
        for (const document of this.open.values()) this.drop(document);
        this.open.clear();
        return this.compiler.dispose();
    }
}

function start(executable) {
    let state = "initial";
    const pending = new Map();
    const send = serve(process.stdin, process.stdout, message => void receive(message), error => {
        process.stderr.write(error.message + "\n");
        void stop(1);
    });
    const documents = new Documents(executable, send);

    async function stop(code) {
        await documents.dispose();
        process.exit(code);
    }

    function error(id, code, message) {
        send({ id, error: { code, message } });
    }

    async function receive(message) {
        const { id, method, params } = message ?? {};
        if (message?.jsonrpc !== "2.0" || typeof method !== "string") {
            error(id ?? null, -32600, "Invalid request");
            return;
        }
        if (method === "exit" && id === undefined) {
            await stop(state === "shutdown" ? 0 : 1);
            return;
        }
        if (method === "$/cancelRequest") {
            if (pending.delete(params?.id)) error(params.id, -32800, "Request cancelled");
            return;
        }
        if (method === "initialize" && id !== undefined && state === "initial") {
            state = "ready";
            send({ id, result: {
                serverInfo: { name: "islang-lsp" },
                capabilities: {
                    positionEncoding: "utf-16",
                    textDocumentSync: { openClose: true, change: 2, save: true },
                    hoverProvider: true,
                    definitionProvider: true,
                    documentSymbolProvider: true,
                    completionProvider: { triggerCharacters: [".", ":"] },
                    semanticTokensProvider: {
                        full: true, legend: { tokenTypes: features.tokenTypes, tokenModifiers: features.tokenModifiers },
                    },
                },
            } });
            return;
        }
        if (state !== "ready") {
            if (id !== undefined)
                error(id, state === "initial" ? -32002 : -32600, "Language server is unavailable");
            return;
        }
        if (method === "shutdown" && id !== undefined) {
            state = "shutdown";
            await documents.dispose();
            send({ id, result: null });
            return;
        }
        if (id === undefined) {
            try {
                switch (method) {
                    case "textDocument/didOpen": documents.put(params.textDocument); break;
                    case "textDocument/didChange": documents.change(params); break;
                    case "textDocument/didSave": documents.save(params.textDocument.uri); break;
                    case "textDocument/didClose": documents.close(params.textDocument.uri); break;
                    case "workspace/didChangeWatchedFiles":
                        for (const change of params.changes) documents.changedModule(localPath(change.uri));
                        break;
                    default: break;
                }
            } catch (failure) {
                send({ method: "window/logMessage", params: { type: 2, message: failure.message } });
            }
            return;
        }
        if (!methods.has(method)) {
            error(id, -32601, "Method not found");
            return;
        }
        const ticket = {};
        pending.set(id, ticket);
        try {
            const result = await documents.request(method, params);
            if (pending.get(id) === ticket) send({ id, result });
        } catch (failure) {
            if (pending.get(id) === ticket) error(id, -32603, failure.message);
        } finally {
            if (pending.get(id) === ticket) pending.delete(id);
        }
    }

    process.stdin.on("end", () => void stop(state === "shutdown" ? 0 : 1));
    process.stdout.on("error", () => void stop(1));
}

try {
    start(compilerPath(process.argv.slice(2)));
} catch (error) {
    process.stderr.write(error.message + "\n");
    process.exitCode = 2;
}
