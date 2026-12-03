"use strict";

const vscode = require("vscode");
const fs = require("node:fs/promises");
const path = require("node:path");
const { analyze } = require("./compiler");
const { utf8Offsets } = require("./positions");
const { mergeTokens, translateTokens } = require("./coloring");
const { collectTokens } = require("./providers");

const maxSourceSize = 1024 * 1024;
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

class Analysis {
    constructor(context) {
        this.context = context;
        this.jobs = new Map();
        this.coloring = new Map();
        this.changed = new vscode.EventEmitter();
        this.onDidChange = this.changed.event;
    }

    overlays(document) {
        return vscode.workspace.textDocuments
            .filter(other => other !== document && other.isDirty && other.languageId === islang &&
                other.uri.scheme === "file" && path.extname(other.uri.fsPath) === ".is")
            .map(other => ({ path: other.uri.fsPath, text: other.getText() }));
    }

    invalidateDependents(document) {
        if (document.uri.scheme !== "file" || path.extname(document.uri.fsPath) !== ".is") return;
        const updated = fileKey(document.uri.fsPath);
        for (const other of vscode.workspace.textDocuments) {
            if (other === document) continue;
            const job = this.jobs.get(other.uri.toString());
            if (!job) continue;
            const dependencies = job.state.report?.dependencies;
            if (job.state.status === "ready" && dependencies &&
                !dependencies.some(file => fileKey(file) === updated)) continue;
            this.forget(other);
            this.schedule(other);
        }
    }

    peek(document) {
        const job = this.jobs.get(document.uri.toString());
        return job?.version === document.version ? job.state : undefined;
    }

    request(document, delay = 0, retry = false) {
        if (document.languageId !== islang) {
            return Promise.resolve(null);
        }
        const key = document.uri.toString();
        const previous = this.jobs.get(key);
        if (previous?.version === document.version &&
            !(previous.state.status === "error" && (retry || Date.now() >= previous.retryAfter))) {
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
        };
        job.promise = new Promise(resolve => { job.resolve = resolve; });
        this.jobs.set(key, job);

        job.start = async () => {
            job.timer = undefined;
            try {
                if (!vscode.workspace.isTrusted) {
                    throw new Error("Workspace trust is required for compiler analysis.");
                }
                const source = document.getText();
                if (Buffer.byteLength(source, "utf8") > maxSourceSize) {
                    throw new Error("isc analysis is limited to source files of 1 MiB.");
                }
                const executable = await compilerPath(this.context, document);
                const sourcePath = document.uri.scheme === "file" ? document.uri.fsPath : undefined;
                const report = await analyze(executable, source, job.controller.signal, sourcePath, this.overlays(document));
                if (!report || this.jobs.get(key) !== job || document.version !== job.version) {
                    return;
                }
                job.state = {
                    status: "ready", version: job.version, report, offsets: utf8Offsets(source),
                };
                const tokens = collectTokens(document, job.state);
                const partial = report.diagnostics.some(item =>
                    item.stage !== "project" && item.severity !== "warning");
                this.coloring.set(key, {
                    version: job.version, source,
                    tokens: partial ? mergeTokens(tokens, this.tokens(document)) : tokens,
                });
            } catch (error) {
                if (this.jobs.get(key) !== job) {
                    return;
                }
                job.state = { status: "error", version: job.version, message: error.message };
                job.retryAfter = Date.now() + retryMs;
                if (!retry && vscode.workspace.isTrusted && !error.message.includes("limited to")) {
                    job.retryTimer = setTimeout(() => {
                        if (this.jobs.get(key) === job && document.version === job.version) {
                            void this.request(document, 0, true);
                        }
                    }, retryMs);
                }
            }
            job.resolve(job.state);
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
            const executable = await compilerPath(this.context, document);
            const sourcePath = document.uri.scheme === "file" ? document.uri.fsPath : undefined;
            const report = await analyze(executable, source, controller.signal, sourcePath, this.overlays(document));
            return report ? { report, offsets: utf8Offsets(source) } : undefined;
        } catch (error) {
            // A completion probe is speculative. Keep the existing analysis if it fails.
            return undefined;
        } finally {
            cleanup.dispose();
        }
    }

    schedule(document, delay = debounceMs) {
        void this.request(document, delay);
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
        this.schedule(document);
        this.invalidateDependents(document);
    }

    close(document) {
        this.forget(document);
        this.coloring.delete(document.uri.toString());
        this.invalidateDependents(document);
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

    dispose() {
        for (const job of this.jobs.values()) {
            clearTimeout(job.timer);
            clearTimeout(job.retryTimer);
            job.controller.abort();
            job.resolve(null);
        }
        this.jobs.clear();
        this.coloring.clear();
        this.changed.dispose();
    }
}

module.exports = { Analysis, islang };
