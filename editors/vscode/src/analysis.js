"use strict";

const vscode = require("vscode");
const fs = require("node:fs/promises");
const path = require("node:path");
const { CompilerSession } = require("./compiler_session");
const { AnalysisQueue } = require("./analysis_queue");
const { utf8Offsets } = require("./positions");
const { mergeTokens, translateTokens } = require("./coloring");
const { collectTokens } = require("./providers");

const maxSourceSize = 1024 * 1024;
const backgroundReports = 3;
const debounceMs = 100;
const retryMs = 500;
const islang = "islang";

async function compilerPath(context, document) {
    const folder = vscode.workspace.getWorkspaceFolder(document.uri);
    const configured = vscode.workspace.getConfiguration(islang, document.uri)
        .get("compilerPath", "").trim();
    if (configured) {
        if (path.isAbsolute(configured)) {
            return configured;
        }
        if (!folder) {
            throw new Error("For a file outside a workspace, configure an absolute isc path.");
        }
        return path.resolve(folder.uri.fsPath, configured);
    }

    const executable = process.platform === "win32" ? "isc.exe" : "isc";
    // The packaged compiler implements this extension's analysis protocol.
    const locations = [context.asAbsolutePath(path.join("bin", executable))];
    if (folder) {
        const workspace = folder.uri.fsPath;
        const relative = path.relative(workspace, path.dirname(document.uri.fsPath));
        if (!path.isAbsolute(relative) && !relative.split(path.sep).includes("..")) {
            let root = workspace;
            const roots = [root];
            for (const part of relative.split(path.sep).filter(Boolean)) {
                root = path.join(root, part);
                roots.unshift(root);
            }
            for (const root of roots) {
                locations.push(path.join(root, "build", "gcc", executable));
                locations.push(path.join(root, "build", "gcc-release", executable));
            }
        }
    }
    for (const candidate of locations) {
        try {
            if ((await fs.stat(candidate)).isFile()) {
                return candidate;
            }
        } catch (error) {
            if (error.code !== "ENOENT" && error.code !== "ENOTDIR") {
                throw error;
            }
        }
    }
    return executable;
}

function fileKey(file) {
    const normalized = path.normalize(file);
    return process.platform === "win32" ? normalized.toLowerCase() : normalized;
}

function moduleKey(uri) {
    return uri.scheme === "file" && path.extname(uri.fsPath).toLowerCase() === ".is"
        ? fileKey(uri.fsPath) : undefined;
}

class Analysis {
    constructor(context) {
        this.context = context;
        this.jobs = new Map();
        this.coloring = new Map();
        this.dependencies = new Map();
        this.dirtyModules = new Set();
        this.queue = new AnalysisQueue();
        this.compiler = new CompilerSession();
        this.changed = new vscode.EventEmitter();
        this.onDidChange = this.changed.event;
    }

    overlays(document) {
        return vscode.workspace.textDocuments
            .filter(other => other !== document && other.isDirty && other.languageId === islang &&
                moduleKey(other.uri))
            .map(other => ({ path: other.uri.fsPath, text: other.getText() }));
    }

    invalidateDependents(uri, created = false) {
        const updated = moduleKey(uri);
        if (updated === undefined) return;
        for (const document of vscode.workspace.textDocuments) {
            const key = document.uri.toString();
            const job = this.jobs.get(key);
            const snapshot = this.dependencies.get(key);
            if ((!job && !snapshot) || moduleKey(document.uri) === updated) continue;
            if (job?.moduleChanges) {
                job.moduleChanges.set(updated, created || job.moduleChanges.get(updated));
                continue;
            }
            if (job?.state.status === "pending") continue;
            if (!snapshot?.files.has(updated) && !(created && snapshot?.missing)) continue;
            this.forget(document);
            this.schedule(document);
        }
    }

    saved(document) {
        const key = moduleKey(document.uri);
        if (key === undefined) return;
        this.dirtyModules.delete(key);
        this.invalidateDependents(document.uri);
    }

    peek(document) {
        const job = this.jobs.get(document.uri.toString());
        return job?.version === document.version ? job.state : undefined;
    }

    async compile(document, source, signal, detail = false) {
        const executable = await compilerPath(this.context, document);
        if (signal.aborted) return null;
        const sourcePath = document.uri.scheme === "file" ? document.uri.fsPath : undefined;
        return this.compiler.read(executable, source, signal, sourcePath, this.overlays(document), detail);
    }

    async analyzeDocument(document, job) {
        if (!vscode.workspace.isTrusted) {
            throw new Error("Workspace trust is required for compiler analysis.");
        }
        const source = document.getText();
        if (Buffer.byteLength(source, "utf8") > maxSourceSize) {
            throw new Error("isc analysis is limited to source files of 1 MiB.");
        }
        const key = document.uri.toString();
        const changes = new Map();
        job.moduleChanges = changes;
        const report = await this.compile(document, source, job.controller.signal)
            .finally(() => { job.moduleChanges = undefined; });
        if (!report || this.jobs.get(key) !== job || document.version !== job.version) return;

        const files = new Set((report.dependencies ?? []).map(fileKey));
        const missing = report.diagnostics.some(item => item.stage === "module");
        if ([...changes].some(([file, created]) => files.has(file) || (created && missing))) {
            // A module changed while this report was reading its dependency graph.
            this.forget(document);
            this.schedule(document);
            return;
        }
        const state = { status: "ready", version: job.version, report, offsets: utf8Offsets(source) };
        const tokens = collectTokens(document, state);
        const partial = report.diagnostics.some(item => item.stage !== "project" && (item.severity === undefined || item.severity === "error"));
        this.coloring.set(key, {
            version: job.version, source,
            tokens: partial ? mergeTokens(tokens, this.tokens(document)) : tokens,
        });
        this.dependencies.set(key, { files, missing });
        job.state = state;
    }

    request(document, { interactive = true, delay = interactive ? 0 : debounceMs, retry = false } = {}) {
        if (document.languageId !== islang) {
            return Promise.resolve(null);
        }
        const key = document.uri.toString();
        const previous = this.jobs.get(key);
        if (previous?.version === document.version &&
            !(previous.state.status === "error" && (retry || Date.now() >= previous.retryAfter))) {
            previous.interactive ||= interactive;
            this.jobs.delete(key);
            this.jobs.set(key, previous);
            if (!delay && previous.timer !== undefined) {
                clearTimeout(previous.timer);
                previous.start();
            }
            return previous.promise;
        }

        this.forget(document);
        const job = {
            version: document.version,
            state: { status: "pending", version: document.version },
            controller: new AbortController(),
            interactive,
        };
        job.promise = new Promise(resolve => { job.resolve = resolve; });
        this.jobs.set(key, job);

        job.start = async () => {
            job.timer = undefined;
            try {
                await this.queue.run(job.controller.signal,
                    () => job.interactive || vscode.window.activeTextEditor?.document === document,
                    () => this.analyzeDocument(document, job));
            } catch (error) {
                if (this.jobs.get(key) !== job) {
                    return;
                }
                job.state = { status: "error", version: job.version, message: error.message };
                const retryable = vscode.workspace.isTrusted &&
                    !/limited to|timed out|exceeded 24 MiB|incompatible analysis report/.test(error.message);
                job.retryAfter = retryable ? Date.now() + retryMs : Infinity;
                if (!retry && retryable) {
                    job.retryTimer = setTimeout(() => {
                        if (this.jobs.get(key) === job && document.version === job.version) {
                            void this.request(document, { retry: true, interactive });
                        }
                    }, retryMs);
                }
            }
            if (this.jobs.get(key) !== job) return;
            job.resolve(job.state);
            this.trimCache(document);
            this.changed.fire(document);
        };

        if (delay) {
            job.timer = setTimeout(job.start, delay);
        } else {
            void job.start();
        }
        this.changed.fire(document);
        return job.promise;
    }

    async probe(document, source, token) {
        if (!vscode.workspace.isTrusted || token.isCancellationRequested ||
            Buffer.byteLength(source, "utf8") > maxSourceSize) return undefined;
        const controller = new AbortController();
        const cleanup = token.onCancellationRequested(() => controller.abort());
        try {
            return await this.queue.run(controller.signal, () => true, async () => {
                const report = await this.compile(document, source, controller.signal, true);
                return report ? { report, offsets: utf8Offsets(source) } : undefined;
            });
        } catch (error) {
            // A completion probe is speculative. Keep the existing analysis if it fails.
            return undefined;
        } finally {
            cleanup.dispose();
        }
    }

    details(document, state) {
        if (!state.report.editor || !state.report.syntax) return Promise.resolve(state);
        const job = this.jobs.get(document.uri.toString());
        if (job?.state !== state) return Promise.resolve(undefined);
        job.details ??= this.queue.run(job.controller.signal, () => true, async () => {
            const source = document.getText();
            const report = await this.compile(document, source, job.controller.signal, state.report);
            if (!report || this.peek(document) !== state) return undefined;
            const full = { ...state, report };
            collectTokens(document, full);
            return full;
        }).catch(() => {
            job.details = undefined;
            return undefined;
        });
        return job.details;
    }

    schedule(document, delay = debounceMs) {
        void this.request(document, { delay, interactive: false });
    }

    trimCache(current) {
        const visible = new Set(vscode.window.visibleTextEditors.map(editor => editor.document.uri.toString()));
        const keep = current?.uri.toString();
        const hidden = [...this.jobs].filter(([key, job]) =>
            !visible.has(key) && job.state.status !== "pending");
        let excess = hidden.length - backgroundReports;
        for (const [key, job] of hidden) {
            if (excess <= 0) break;
            if (key === keep || job.state.status === "error" && job.retryTimer !== undefined) continue;
            this.jobs.delete(key);
            this.coloring.delete(key);
            excess--;
        }
    }

    tokens(document) {
        const cache = this.coloring.get(document.uri.toString());
        return cache?.version === document.version ? cache.tokens : [];
    }

    edit({ document, contentChanges }) {
        const key = document.uri.toString();
        const cache = this.coloring.get(key);
        if (cache?.version === document.version - 1) {
            const source = document.getText();
            this.coloring.set(key, {
                version: document.version, source,
                tokens: translateTokens(cache.tokens, contentChanges, cache.source, source),
            });
        }
        if (this.jobs.has(key) || this.dependencies.has(key) ||
            vscode.window.visibleTextEditors.some(editor => editor.document === document)) {
            this.schedule(document);
        }
        const module = moduleKey(document.uri);
        if (module !== undefined && document.isDirty) this.dirtyModules.add(module);
        this.invalidateDependents(document.uri);
    }

    close(document) {
        this.forget(document);
        const key = document.uri.toString();
        this.coloring.delete(key);
        this.dependencies.delete(key);
        const module = moduleKey(document.uri);
        if (module !== undefined && (this.dirtyModules.delete(module) || document.isDirty))
            this.invalidateDependents(document.uri);
    }

    forget(document) {
        const key = document.uri.toString();
        const job = this.jobs.get(key);
        if (!job) {
            return;
        }
        this.jobs.delete(key);
        clearTimeout(job.timer);
        clearTimeout(job.retryTimer);
        job.controller.abort();
        job.resolve(null);
    }

    reset() {
        for (const job of this.jobs.values()) {
            clearTimeout(job.timer);
            clearTimeout(job.retryTimer);
            job.controller.abort();
            job.resolve(null);
        }
        this.jobs.clear();
        this.coloring.clear();
        this.dependencies.clear();
        void this.compiler.reset();
    }

    dispose() {
        this.reset();
        this.dirtyModules.clear();
        this.changed.dispose();
    }
}

module.exports = { Analysis, islang };
