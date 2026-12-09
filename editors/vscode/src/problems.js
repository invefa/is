"use strict";

const vscode = require("vscode");
const { sourceLocation } = require("./providers");

class Problems {
    constructor() {
        this.collection = vscode.languages.createDiagnosticCollection("islang");
        this.byDocument = new Map();
        this.published = new Map();
    }

    update(document, state) {
        const reports = (state?.report?.diagnostics ?? []).map(item => {
            const { uri, range } = sourceLocation(document, state, item);
            const severity = item.severity === "warning" ? vscode.DiagnosticSeverity.Warning :
                item.severity === "note" ? vscode.DiagnosticSeverity.Information : vscode.DiagnosticSeverity.Error;
            const diagnostic = new vscode.Diagnostic(range, item.message, severity);
            diagnostic.source = "isc";
            diagnostic.code = item.stage;
            if (item.notes?.length) {
                diagnostic.relatedInformation = item.notes.map(note => {
                    const { uri, range } = sourceLocation(document, state, note);
                    return new vscode.DiagnosticRelatedInformation(
                        new vscode.Location(uri, range), note.message,
                    );
                });
            }
            return { uri, diagnostic };
        });
        const key = document.uri.toString();
        if (reports.length) {
            this.byDocument.set(key, reports);
        } else {
            this.byDocument.delete(key);
        }

        const dirty = new Set(vscode.workspace.textDocuments
            .filter(document => document.isDirty).map(document => document.uri.toString()));
        const current = new Map();
        for (const [owner, entries] of this.byDocument) {
            for (const { uri, diagnostic } of entries) {
                const target = uri.toString();
                // Diagnostics from a dependency refer to its saved contents.
                if (target !== owner && dirty.has(target)) {
                    continue;
                }
                if (!current.has(target)) {
                    current.set(target, { uri, items: new Map() });
                }
                const id = JSON.stringify([diagnostic.range, diagnostic.code, diagnostic.message]);
                current.get(target).items.set(id, diagnostic);
            }
        }

        const changes = [...current.values()].map(({ uri, items }) => [uri, [...items.values()]]);
        for (const [key, { uri }] of this.published) {
            if (!current.has(key)) {
                changes.push([uri, undefined]);
            }
        }
        if (changes.length) {
            this.collection.set(changes);
        }
        this.published = current;
    }

    clear() {
        this.collection.clear();
        this.byDocument.clear();
        this.published.clear();
    }

    dispose() {
        this.collection.dispose();
    }
}

module.exports = { Problems };
