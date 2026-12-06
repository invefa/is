"use strict";

const vscode = require("vscode");
const { Analysis, islang } = require("./analysis");
const { AnalysisTree, reveal } = require("./tree");
const { Problems } = require("./problems");
const providers = require("./providers");
const { completions, signatureHelp, probeSource } = require("./completion");
const { moduleCompletions } = require("./modules");

function activate(context) {
    const analysis = new Analysis(context);
    const problems = new Problems();
    const tree = new AnalysisTree(analysis);
    const selector = { language: islang };
    const repaint = new vscode.EventEmitter();
    const sources = vscode.workspace.createFileSystemWatcher("**/*.is");

    const ready = async (document, token, interactive = true) => {
        const version = document.version;
        while (!token.isCancellationRequested && version === document.version &&
               document.languageId === islang) {
            const state = await analysis.request(document, { interactive });
            if (state) {
                return !token.isCancellationRequested && state.status === "ready" &&
                    state.version === document.version ? state : undefined;
            }
            // A dependency refresh may replace the request without editing this document.
        }
        return undefined;
    };

    const detailed = async (document, token) => {
        const state = await ready(document, token);
        const result = state && await analysis.details(document, state);
        return token.isCancellationRequested ? undefined : result;
    };

    function scheduleVisible(editors = vscode.window.visibleTextEditors) {
        const active = vscode.window.activeTextEditor;
        if (active) analysis.schedule(active.document, 0);
        for (const editor of editors) {
            if (editor !== active) analysis.schedule(editor.document, 0);
        }
        analysis.trimCache();
    }

    function refresh() {
        analysis.reset();
        problems.clear();
        scheduleVisible();
    }

    context.subscriptions.push(
        analysis, problems, tree, repaint, sources,
        sources.onDidCreate(uri => analysis.invalidateDependents(uri, true)),
        sources.onDidChange(uri => analysis.invalidateDependents(uri)),
        sources.onDidDelete(uri => analysis.invalidateDependents(uri)),
        vscode.workspace.onDidSaveTextDocument(document => analysis.saved(document)),
        vscode.window.createTreeView("islang.analysis", { treeDataProvider: tree }),
        analysis.onDidChange(document => {
            const state = analysis.peek(document);
            if (!state || state.status === "pending") return;
            problems.update(document, state);
            // VS Code requests new tokens on edits. For a compiler/configuration change
            // an already analyzed document may also need repainting.
            if (state.status === "ready" &&
                vscode.window.visibleTextEditors.some(editor => editor.document === document)) {
                repaint.fire(undefined);
            }
        }),
        vscode.window.onDidChangeVisibleTextEditors(scheduleVisible),
        vscode.workspace.onDidChangeTextDocument(event => {
            if (event.document.languageId === islang && event.contentChanges.length) {
                analysis.edit(event);
            }
        }),
        vscode.workspace.onDidCloseTextDocument(document => {
            if (document.languageId === islang) {
                analysis.close(document);
                problems.update(document);
            }
        }),
        vscode.workspace.onDidChangeConfiguration(event => {
            if (event.affectsConfiguration("islang.compilerPath")) {
                refresh();
            }
        }),
        vscode.workspace.onDidGrantWorkspaceTrust(refresh),
        vscode.window.onDidChangeActiveTextEditor(() => {
            tree.refresh();
            scheduleVisible();
        }),
        vscode.languages.registerHoverProvider(selector, {
            async provideHover(document, position, token) {
                const state = await detailed(document, token);
                return state && providers.hover(document, position, state);
            },
        }),
        vscode.languages.registerCompletionItemProvider(selector, {
            async provideCompletionItems(document, position, token) {
                const state = await detailed(document, token);
                if (!state) return [];
                const items = completions(document, position, state);
                if (token.isCancellationRequested) return items;
                const source = probeSource(document, position);
                if (!source) {
                    const version = document.version;
                    const modules = await moduleCompletions(document, position, state, analysis, token);
                    return version === document.version && !token.isCancellationRequested ?
                        [...items, ...modules] : [];
                }
                if (items.length) return items;
                const version = document.version;
                const probed = await analysis.probe(document, source, token);
                return probed && version === document.version && !token.isCancellationRequested
                    ? completions(document, position, probed) : items;
            },
        }, ".", ":"),
        vscode.languages.registerSignatureHelpProvider(selector, {
            async provideSignatureHelp(document, position, token) {
                const state = await detailed(document, token);
                return state && signatureHelp(document, position, state);
            },
        }, "(", "<", ",", ";"),
        vscode.languages.registerDefinitionProvider(selector, {
            async provideDefinition(document, position, token) {
                const state = await ready(document, token);
                if (!state) return undefined;
                const locations = providers.definitions(document, position, state);
                if (locations.length || !state.report.editor) return locations;
                const detail = await analysis.details(document, state);
                return detail && !token.isCancellationRequested
                    ? providers.definitions(document, position, detail) : undefined;
            },
        }),
        vscode.languages.registerDocumentSymbolProvider(selector, {
            async provideDocumentSymbols(document, token) {
                const state = await ready(document, token, false);
                return state ? providers.symbols(document, state) : [];
            },
        }),
        vscode.languages.registerDocumentSemanticTokensProvider(selector, {
            onDidChangeSemanticTokens: repaint.event,
            async provideDocumentSemanticTokens(document, token) {
                if (!analysis.tokens(document).length) {
                    await ready(document, token, false);
                }
                if (!token.isCancellationRequested) {
                    return providers.semanticTokens(document, analysis.tokens(document));
                }
            },
        }, providers.legend),
        vscode.commands.registerCommand("islang.showAnalysis", async () => {
            const document = vscode.window.activeTextEditor?.document;
            if (document?.languageId !== islang) {
                await vscode.window.showInformationMessage("Open an islang file to view its analysis.");
                return;
            }
            void analysis.request(document);
            await vscode.commands.executeCommand("islang.analysis.focus");
        }),
        vscode.commands.registerCommand("islang.refreshAnalysis", refresh),
        vscode.commands.registerCommand(reveal, async (uri, version, range) => {
            const document = await vscode.workspace.openTextDocument(uri);
            if (version !== undefined && document.version !== version) {
                return;
            }
            const editor = await vscode.window.showTextDocument(document);
            editor.selection = new vscode.Selection(range.start, range.end);
            editor.revealRange(range, vscode.TextEditorRevealType.InCenterIfOutsideViewport);
        }),
    );

    scheduleVisible();
}

module.exports = { activate };
