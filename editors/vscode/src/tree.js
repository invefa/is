"use strict";

const vscode = require("vscode");
const { range, sourceLocation, appendDefinition } = require("./providers");

const reveal = "islang.revealSource";

class AnalysisTree {
    constructor(analysis) {
        this.analysis = analysis;
        this.changed = new vscode.EventEmitter();
        this.onDidChangeTreeData = this.changed.event;
        this.subscription = analysis.onDidChange(document => {
            if (document === vscode.window.activeTextEditor?.document) {
                this.refresh();
            }
        });
    }

    refresh() {
        this.changed.fire(undefined);
    }

    getTreeItem(item) {
        return item.treeItem;
    }

    getChildren(item) {
        if (item) {
            return item.children?.() ?? [];
        }
        const document = vscode.window.activeTextEditor?.document;
        if (document?.languageId !== "islang") {
            return [this.item("Open an islang file")];
        }
        const state = this.analysis.peek(document);
        if (!state || state.status === "pending") {
            return [this.item("Analyzing…")];
        }
        if (state.status === "error") {
            const entry = this.item("Analysis unavailable", state.message, "warning");
            entry.treeItem.tooltip = state.message;
            return [entry];
        }

        const result = [];
        const { syntax, semantics, diagnostics } = state.report;
        if (syntax) {
            result.push(this.item("Syntax tree", "", "list-tree",
                () => syntax.nodes[syntax.root].children.map(id => this.syntaxNode(document, state, id)),
            ));
        }
        if (semantics) {
            const rootBindings = new Map();
            for (const id of syntax.nodes[syntax.root].children) {
                const declaration = syntax.nodes[id];
                if (["binding", "export", "module"].includes(declaration.kind) && declaration.selection) {
                    rootBindings.set(declaration.label, declaration.selection);
                }
            }
            result.push(this.item("Entities", semantics.bindings.length + " top-level bindings",
                "symbol-namespace", async () => {
                    const full = await this.analysis.details(document, state);
                    if (!full?.report.semantics) return [];
                    const { entryType, bindings } = full.report.semantics;
                    return [
                        this.entityNode(document, full, "Entry result", entryType, []),
                        ...bindings.map(link => this.entityNode(
                            document, full, link.name, link.target, [], rootBindings.get(link.name),
                        )),
                    ];
                },
            ));
        }
        if (diagnostics.length) {
            result.push(this.item("Diagnostics", String(diagnostics.length), "warning",
                () => diagnostics.map(diagnostic => {
                    const row = this.item(diagnostic.message, diagnostic.stage,
                        diagnostic.severity === "warning" ? "warning" : diagnostic.severity === "note" ? "info" : "error");
                    const location = sourceLocation(document, state, diagnostic);
                    row.treeItem.command = {
                        command: reveal,
                        title: "Reveal Source",
                        arguments: [location.uri, diagnostic.file ? undefined : state.version, location.range],
                    };
                    return row;
                }),
            ));
        }
        return result;
    }

    item(label, description, icon, children) {
        const treeItem = new vscode.TreeItem(label, children
            ? vscode.TreeItemCollapsibleState.Collapsed
            : vscode.TreeItemCollapsibleState.None);
        treeItem.description = description;
        if (icon) {
            treeItem.iconPath = new vscode.ThemeIcon(icon);
        }
        return { treeItem, children };
    }

    syntaxNode(document, state, id) {
        const node = state.report.syntax.nodes[id];
        const label = node.label ?? node.kind;
        const description = node.label ? node.kind : "";
        const item = this.item(label, description, "symbol-misc", node.children.length
            ? () => node.children.map(child => this.syntaxNode(document, state, child))
            : undefined);
        this.attachSource(item, document, state, node.selection ?? node.range);
        return item;
    }

    entityNode(document, state, name, id, ancestors, span) {
        const { entities } = state.report.semantics;
        const entity = entities[id];
        const cycle = ancestors.includes(id);
        const description = entity.kind + " #" + id + (entity.detail ? " · " + entity.detail : "");
        const expand = !cycle && (entity.links.length || entity.definition) ? () => {
            const links = entity.links.map(link => this.entityNode(
                document, state, link.name, link.target, [...ancestors, id],
            ));
            if (entity.definition) {
                const definition = this.item("Definition", "", "go-to-file");
                const source = sourceLocation(document, state, entity.definition);
                definition.treeItem.command = {
                    command: reveal,
                    title: "Reveal Definition",
                    arguments: [source.uri, entity.definition.file ? undefined : state.version, source.range],
                };
                links.unshift(definition);
            }
            return links;
        } : undefined;
        const item = this.item(name, description, "symbol-class", expand);
        if (entity.definition) {
            const tooltip = new vscode.MarkdownString();
            tooltip.appendText(description);
            appendDefinition(tooltip, entity.definition);
            item.treeItem.tooltip = tooltip;
        }
        if (span) {
            this.attachSource(item, document, state, span);
        }
        return item;
    }

    attachSource(item, document, state, span) {
        item.treeItem.command = {
            command: reveal,
            title: "Reveal Source",
            arguments: [document.uri, state.version, range(document, state, span)],
        };
    }

    dispose() {
        this.subscription.dispose();
        this.changed.dispose();
    }
}

module.exports = { AnalysisTree, reveal };
